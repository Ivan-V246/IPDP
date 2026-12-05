"""
Cliente da ESP32 (firmware edger/inspect_objectos).

Faz os pedidos HTTP mantendo a conexão TCP aberta, descomprime as respostas
e devolve, para cada quadro, a imagem (E1) ou a máscara (E2) com os tempos:

    t_request_ms     ida e volta do pedido (inclui captura, processamento na placa e rede)
    t_capture_ms     captura + recorte da ROI na placa
    t_edge_ms        processamento na placa (compressão; na E2, também a segmentação)
    t_decompress_ms  descompressão no servidor
"""
import time
from dataclasses import dataclass, field
import cv2
import numpy as np
import requests
import src.server.config as config
import src.server.gi_decoder as gi_decoder
import src.server.image_process as ip

# classe para representar um frame da esp32
@dataclass
class Frame:
    strategy: str # tipo de estragegoa usado na aquisição
    img: np.ndarray = None # imagem em cinza ou em cor BGR (E1 e /raw)
    mask: np.ndarray = None # máscara 0/255 (E2)
    bytes_received: int = 0 # quantidade de bytes recebidos 
    raw_bytes: int = 0  # tamanho sem compressão (E1: 1 ou 3 bytes/pixel; E2: 1 bit/pixel)
    t_request_ms: float = 0.0 
    t_capture_ms: float = 0.0
    t_edge_ms: float = 0.0
    t_decompress_ms: float = 0.0
    threshold: int = None 
    bits: int = None
    headers: dict = field(default_factory=dict)

    # calcula a taxa de compressão 
    @property
    def compression_ratio(self):
        return self.raw_bytes / self.bytes_received if self.bytes_received else 0.0

# interface de comunicação com esp32
class ESP32:
    def __init__(self, url=config.ESP32_URL, timeout=config.TIMEOUT_S):
        self.url = url.rstrip("/")
        self.timeout = timeout
        self.session = requests.Session()  # conexão persistente: tira o custo de abrir TCP a cada quadro

    def _get(self, route, **params):
        t0 = time.perf_counter()
        r = self.session.get(self.url + route, params=params, timeout=self.timeout)
        r.raise_for_status()
        
        return r, (time.perf_counter() - t0) * 1000

    # constroi frame 
    @staticmethod
    def _frame(strategy, r, t_request):
        h = r.headers
        
        return Frame(
            strategy=strategy,
            bytes_received=len(r.content),
            raw_bytes=int(h.get("X-Raw-Bytes", len(r.content))),
            t_request_ms=t_request,
            t_capture_ms=int(h.get("X-Capture-Time-us", 0)) / 1000,
            t_edge_ms=int(h.get("X-Proc-Time-us", 0)) / 1000,
            threshold=int(h["X-Threshold"]) if "X-Threshold" in h else None,
            headers=dict(h),
        )

    # solicita com compressão GI
    @staticmethod
    def _require_gi(r, header, route):
        """Avisa com clareza quando a placa está com um firmware sem a compressão GI."""
        
        if r.headers.get(header) != "gi" or not r.content.startswith(b"GI"):
            raise RuntimeError(
                f"A rota {route} não devolveu um pacote GI ({header}={r.headers.get(header)!r}, "
                f"início {r.content[:4]!r}). A ESP32 provavelmente está com o firmware antigo: "
                "grave o edger/inspect_objectos com rle_huff.h/.cpp na pasta."
                )

    # retorna a configuração da camera
    def status(self):
        return self._get("/status")[0].json()

    # muda configuração da camera
    def set(self, var, val):
        return self._get("/set", var=var, val=val)[0].text

    # solicita o fundo da imagem
    def background(self):
        """Fundo guardado na placa (ou None)."""
        try:
            r, _ = self._get("/fundo")
            
        except requests.HTTPError:
            return None
        
        w, h = int(r.headers["X-Width"]), int(r.headers["X-Height"])
        
        return np.frombuffer(r.content, np.uint8).reshape(h, w)

    def capture_background(self):
        return self._get("/fundo", action="capturar")[0].text

    def clear_background(self):
        return self._get("/fundo", action="limpar")[0].text

    # cor do fundo e modo de segmentação
    def color(self):
        """{"seg_mode": "luma" | "color", "bg_color": [R, G, B], ...}"""
        return self._get("/cor")[0].json()

    def set_color(self, r, g, b):
        """Define a cor do fundo e liga o modo color."""
        return self._get("/cor", r=int(r), g=int(g), b=int(b))[0].json()

    def set_seg_mode(self, mode):
        """mode = "luma" ou "color"."""
        return self._get("/cor", mode=mode)[0].json()

    def set_roi(self, x, y, w, h):
        """Muda a região de interesse da placa (pixels do quadro inteiro). Apaga o fundo da placa."""
        r, _ = self._get("/roi", x=int(x), y=int(y), w=int(w), h=int(h))
        
        return r.json()

    def reset_roi(self):
        """Volta a ROI para o quadro inteiro."""
        r, _ = self._get("/roi", reset=1)
        return r.json()
    
    def seg_settings(self):
        """(fundo em cinza ou None, cor do fundo ou None) que o servidor deve usar para segmentar igual à placa."""
        bg_color = ip.bg_color_from_status(self.status())
        
        return self.background(), bg_color

    @staticmethod
    def _image(content, w, h, channels):
        """Bytes sem compressão -> imagem: cinza (h x w) ou planos R, G, B -> BGR (h x w x 3)."""
        
        d = np.frombuffer(content, np.uint8)
        
        if channels == 1:
            return d[:w * h].reshape(h, w)
        
        r, g, b = d[:3 * w * h].reshape(3, h, w)
        
        return np.dstack([b, g, r])

    #  solicita frames 
    def raw(self, fmt=None):
        """Imagem sem compressão. fmt="rgb565": em cor, o RGB565 da câmera (2/3 dos bytes)."""
        
        r, t = self._get("/raw", **({"fmt": fmt} if fmt else {}))
        f = self._frame("raw", r, t)
        w, h = int(r.headers["X-Width"]), int(r.headers["X-Height"])
        channels = int(r.headers.get("X-Channels", 1))
        
        if r.headers.get("X-Pixel-Format") == "rgb565":
            f.img = ip.rgb565_to_bgr(r.content, w, h)  # mesma expansão da placa
            
        else:
            f.img = self._image(r.content, w, h, channels)
            
        f.raw_bytes = channels * w * h
        
        return f

    def e1(self, bits=8):
        """E1: imagem inteira comprimida em GI com 'bits' bits por pixel (cinza ou R, G, B)."""
        
        r, t = self._get("/e1", bits=bits)
        color = int(r.headers.get("X-Channels", 1)) == 3

        if not color:
            self._require_gi(r, "X-Codec", "/e1")

        f = self._frame("E1", r, t)
        t0 = time.perf_counter()

        if color:  # contêiner GC: o tempo de compressão na placa vem no rodapé
            _, f.img, edge_us = gi_decoder.decode_color(r.content)
            f.t_edge_ms = edge_us / 1000
            
        else:
            f.img = gi_decoder.decode_image(r.content)

        f.t_decompress_ms = (time.perf_counter() - t0) * 1000
        f.bits = bits
        
        return f

    def e1_jpeg(self, quality=50):
        """E1 com JPEG (comparação)."""
        
        r, t = self._get("/e1", codec="jpeg", q=quality)
        f = self._frame("E1-JPEG", r, t)
        t0 = time.perf_counter()
        f.img = cv2.imdecode(np.frombuffer(r.content, np.uint8), cv2.IMREAD_UNCHANGED)  # cinza ou BGR
        f.t_decompress_ms = (time.perf_counter() - t0) * 1000
        f.bits = quality
        
        return f

    def e2(self, fmt="gi"):
        """E2: máscara segmentada na placa. fmt = 'gi' (comprimida), 'bits' ou 'bytes' (sem compressão)."""
        
        r, t = self._get("/e2", fmt=fmt)
        
        if fmt == "gi":
            self._require_gi(r, "X-Format", "/e2")
            
        f = self._frame("E2" if fmt == "gi" else f"E2-{fmt}", r, t)
        w, h = int(r.headers["X-Width"]), int(r.headers["X-Height"])
        t0 = time.perf_counter()
        
        if fmt == "gi":
            f.mask = gi_decoder.decode_mask(r.content)
            
        elif fmt == "bits":
            f.mask = np.unpackbits(np.frombuffer(r.content, np.uint8))[:w * h].reshape(h, w) * 255
            
        else:
            f.mask = np.frombuffer(r.content, np.uint8).reshape(h, w) * 255
            
        f.t_decompress_ms = (time.perf_counter() - t0) * 1000
        
        return f

    # verifica se o quadro da camera é o mesmo da esp32
    def parity(self):
        """Imagem (cinza ou BGR) e máscara da placa, do mesmo quadro."""
        
        r, _ = self._get("/paridade")
        w, h = int(r.headers["X-Width"]), int(r.headers["X-Height"])
        channels = int(r.headers.get("X-Channels", 1))
        n = w * h
        img = self._image(r.content[:channels * n], w, h, channels)
        mask = np.frombuffer(r.content, np.uint8)[channels * n:(channels + 1) * n].reshape(h, w)
        
        return img, mask, dict(r.headers)
