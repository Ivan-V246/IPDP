"""
Captura do dataset a partir da ESP32 (rota /raw do firmware inspect_objectos).

Mostra a imagem ao vivo com a segmentação por cima, para conferir se a peça
está sendo bem separada do fundo ANTES de salvar.

Teclas
    1..6     escolhe a classe (ordem de config.CLASSES)
    + / -    muda o número da peça física (parafuso 1, parafuso 2, ...)
    espaço   salva a foto
    b        salva uma foto do fundo (bandeja VAZIA); tire de 5 a 10 no início da sessão
    f        captura o fundo também na ESP32 (usado pela E2); bandeja VAZIA
             (em cor, a cor média da bandeja vazia vira a cor do fundo)
    clique   clique no FUNDO da imagem: a cor dali vira a cor do fundo e liga o modo color
    c        alterna o modo de segmentação: luma (fundo escuro) <-> color (cor do fundo)
    r        recorte (ROI): arraste um retângulo na janela que abre e aperte Enter (Esc cancela)
    x        volta o recorte para o quadro inteiro
    w        troca o balanço de branco: auto -> sol -> nublado -> escritório -> casa
    m        alterna modo: "individual" (1 peça por foto) ou "multi" (várias peças, para teste)
    a        liga/desliga exposição automática
    [ / ]    diminui/aumenta a exposição manual
    q        sai

Uso
    python capture_dataset.py
    python capture_dataset.py --session s01 --url http://192.168.0.50
    python capture_dataset.py --webcam 0      # testa o fluxo com a webcam do notebook
    python capture_dataset.py --preview raw   # pré-visualização sem compressão (mais lenta)

A pré-visualização ao vivo vem em JPEG (/e1?codec=jpeg), que é leve e rápido. Ao apertar
espaço, o script busca a imagem SEM compressão (/raw, em RGB565 quando a captura é em cor),
segmenta de novo e só salva se ela tiver exatamente uma peça válida.
"""

import argparse
import csv
import json
import time
from datetime import datetime
from pathlib import Path
import cv2
import numpy as np
import requests
import src.server.config as config
from src.server.esp32_client import ESP32
from src.server.image_process import load_background, process_image, draw, bg_color_from_status, pick_color

# campos de meta dados dos csv
METADATA_FIELDS = ["file", "label", "piece_id", "session", "mode", "timestamp", "width", "height", "n_pieces", "threshold"]

# Classe para comunicação com a esp32 
class ESP32Source:
    def __init__(self, url, preview="jpeg", quality=85):
        self.esp = ESP32(url)
        self.preview, self.quality = preview, quality

    # quadro para a pré-visualização: JPEG (rápido) ou sem compressão
    def read(self):
        if self.preview == "jpeg":
            return self.esp.e1_jpeg(self.quality).img
        
        return self.read_raw()

    # quadro sem compressão, o que vai para o dataset (RGB565 em cor: 2/3 dos bytes dos planos)
    def read_raw(self):
        return self.esp.raw(fmt="rgb565").img

    # ajusta parametro da camera
    def set(self, var, val):
        try:
            self.esp.set(var, val)
        except requests.RequestException as e:
            print("Falha ao ajustar", var, e)

    # verifica o set de configurações
    def status(self):
        try:
            return self.esp.status()
        
        except (requests.RequestException, ValueError):
            return {}

    # recupera o fundo da imagem
    def capture_background(self):
        try:
            print("ESP32:", self.esp.capture_background())
            
        except requests.RequestException as e:
            print("Falha ao capturar o fundo na ESP32:", e)

    # define a cor do fundo (liga o modo color)
    def set_color(self, rgb):
        try:
            print("ESP32:", self.esp.set_color(*rgb))
        except requests.RequestException as e:
            print("Falha ao definir a cor (o firmware captura em cor?):", e)

    # muda a região de interesse da placa (None = quadro inteiro)
    def set_roi(self, roi):
        try:
            print("ESP32:", self.esp.set_roi(*roi) if roi else self.esp.reset_roi())
        except requests.RequestException as e:
            print("Falha ao mudar o recorte:", e)

    # troca o modo de segmentação
    def set_seg_mode(self, mode):
        try:
            print("ESP32:", self.esp.set_seg_mode(mode))
        except requests.RequestException as e:
            print("Falha ao trocar o modo (o firmware captura em cor?):", e)

# Classe para trabalhar com a webcam
class WebcamSource:
    """Só para testar o fluxo sem a ESP32."""
    
    def __init__(self, index):
        self.cap = cv2.VideoCapture(index)

    def read(self):
        ok, frame = self.cap.read()
        if not ok:
            raise IOError("webcam sem imagem")
        
        return frame  # BGR: serve para os dois modos

    read_raw = read

    def set_roi(self, roi):
        print("Recorte só funciona com a ESP32.")

    def set(self, var, val):
        pass

    # sem a placa, o modo 
    _status = {"seg_mode": config.SEG_MODE, "bg_color": list(config.BG_COLOR)}

    def status(self):
        return dict(self._status)

    def capture_background(self):
        pass

    def set_color(self, rgb):
        self._status.update(seg_mode="color", bg_color=list(rgb))

    def set_seg_mode(self, mode):
        self._status["seg_mode"] = mode

# verifica a quantidade de fotos .png em uma pasta qualquer 
def next_index(folder: Path) -> int:
    return len(list(folder.glob("*.png"))) + 1

# escreve os dados usados na aquisição de frames no csv
def append_metadata(metadata_csv: Path, row: dict):
    new = not metadata_csv.exists()
    
    with open(metadata_csv, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=METADATA_FIELDS)
        
        if new:
            w.writeheader()
            
        w.writerow(row)

# execução principal
def main():
    ap = argparse.ArgumentParser()
    
    # argumentos de linha de comando nomeados
    ap.add_argument("--url", default=config.ESP32_URL)
    ap.add_argument("--webcam", type=int, default=None)
    ap.add_argument("--session", default=datetime.now().strftime("%Y%m%d"),help="identificador da sessão (mude se mexer na luz ou na altura da câmera)")
    ap.add_argument("--data", default=str(config.DATA_DIR))
    ap.add_argument("--preview", choices=["jpeg", "raw"], default="jpeg", help="pré-visualização ao vivo: jpeg (rápida) ou raw (sem compressão, lenta)")
    ap.add_argument("--quality", type=int, default=85, help="qualidade do JPEG da pré-visualização")
    
    args = ap.parse_args()
    paths = config.paths(args.data)
    
    # cria pastas 
    for k in ("raw", "background"):
        paths[k].mkdir(parents=True, exist_ok=True)

    # verifica qual camera sera usado
    source = WebcamSource(args.webcam) if args.webcam is not None else ESP32Source(args.url, args.preview, args.quality)

    # Guarda os ajustes do sensor e da segmentação desta sessão (o treino lê o modo e a cor daqui)
    session_json = paths["background"] / f"session_{args.session}.json"

    # salva sessao de captura
    def save_session():
        st = source.status()
        if st:
            with open(session_json, "w") as f:
                json.dump(st, f, indent=2)
        return st

    status = save_session()
    bg_color = bg_color_from_status(status)

    # clique do mouse: guarda o ponto para escolher a cor do fundo no laço principal
    click = {}
    cv2.namedWindow("Captura do dataset") # janela
    
    # escuta evento de click do mouse
    cv2.setMouseCallback("Captura do dataset", lambda ev, x, y, *_: click.update(xy=(x, y)) if ev == cv2.EVENT_LBUTTONDOWN else None) 

    # carrega fundo
    background = load_background(paths["background"], args.session)
    
    if background is None and bg_color is None:
        print("Sem fundo para esta sessão: esvazie a bandeja e aperte 'b' algumas vezes.")

    # dados da classe que tá sendo feito a aquisição
    class_idx, piece, mode = 0, 1, "individual"
    aec_auto, aec_value = bool(status.get("aec", 1)), int(status.get("aec_value", 300))
    fps_t, fps = time.time(), 0.0

    while True:
        try:
            img = source.read()
            
        except Exception as e:
            print("Erro na captura:", e)
            time.sleep(0.5)
            continue
        
        # fundo de outra ROI não serve (tamanho diferente)
        if background is not None and background.shape != img.shape[:2]:
            print("Fundo do dataset tem outro tamanho (a ROI mudou): aperte 'b' de novo ou use o modo cor.")
            background = None

        # faz o pré-processamento da imagem
        objects, mask, thres = process_image(img, background, ignore_border=False, bg_color=bg_color)
        valid = [o for o in objects if not o["touches_border"]]

        # dados da classe
        label = config.CLASSES[class_idx]
        now = time.time()
        fps = 0.9 * fps + 0.1 / max(now - fps_t, 1e-3)
        fps_t = now

        # desenha entorno da peça 
        vis = draw(img, objects, mask)
        
        n_saved = len(list((paths["raw"] / label).glob("*.png"))) if (paths["raw"] / label).exists() else 0
        
        # labels para frame
        seg_text = f"color {bg_color}" if bg_color else "luma"
        lines = [
            f"classe: {label} [{class_idx + 1}]   peca: {piece:02d}   modo: {mode}",
            f"salvas desta classe: {n_saved}   pecas validas na imagem: {len(valid)}",
            f"fundo: {'cor do pano' if bg_color else 'ok' if background is not None else 'FALTA (b)'}   "
            f"exposicao: {'auto' if aec_auto else aec_value}   {fps:.1f} fps",
            f"segmentacao: {seg_text}   (clique no fundo: escolhe a cor | c: troca o modo)",
        ]

        # mostra a cor do fundo num quadradinho
        if bg_color:
            cv2.rectangle(vis, (vis.shape[1] - 34, 8), (vis.shape[1] - 8, 34), bg_color[::-1], -1)
            cv2.rectangle(vis, (vis.shape[1] - 34, 8), (vis.shape[1] - 8, 34), (255, 255, 255), 1)
        
        # aplica labels
        for i, text in enumerate(lines):
            cv2.putText(vis, text, (8, 18 + 18 * i), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (255, 255, 0), 1)
        
        cv2.imshow("Captura do dataset", vis)

        key = cv2.waitKey(1) & 0xFF

        # clique: a cor do fundo naquele ponto (média 5x5) vira a cor do fundo
        if "xy" in click:
            x, y = click.pop("xy")
            if img.ndim == 3:
                rgb = pick_color(img, x, y)
                source.set_color(rgb)
                status = save_session()
                bg_color = bg_color_from_status(status)
                print("Cor do fundo:", rgb)
                
            else:
                print("A imagem está em cinza: grave o firmware com COLOR_CAPTURE = true para usar a cor.")
        
        # comandos da tela
        if key == ord("q"):
            break
        
        elif ord("1") <= key <= ord(str(len(config.CLASSES))):
            class_idx, piece = key - ord("1"), 1
            
        elif key in (ord("+"), ord("=")):
            piece += 1
            
        elif key == ord("-"):
            piece = max(1, piece - 1)
            
        elif key == ord("m"):
            mode = "multi" if mode == "individual" else "individual"
            
        elif key == ord("a"):
            aec_auto = not aec_auto
            source.set("aec", int(aec_auto))
            
            if not aec_auto:
                source.set("aec_value", aec_value)
                
        elif key in (ord("["), ord("]")) and not aec_auto:
            aec_value = int(np.clip(aec_value + (50 if key == ord("]") else -50), 0, 1200))
            source.set("aec_value", aec_value)
            
        elif key == ord("f"):
            source.capture_background()
            status = save_session()  # em cor, a placa atualiza a cor média do fundo
            bg_color = bg_color_from_status(status)

        elif key == ord("r"):
            x, y, w, h = cv2.selectROI("Recorte (ROI)", img, showCrosshair=True)
            cv2.destroyWindow("Recorte (ROI)")
            
            if w > 0 and h > 0:
                ox, oy = (status.get("roi") or [0, 0])[:2]  # a imagem mostrada já é a ROI atual
                roi = (ox + x, oy + y, w, h)
                source.set_roi(roi)
                status = save_session()
                
                print(f"Recorte {roi}. Para fixar ao ligar a placa, no inspect_objectos.ino: ROI_X {roi[0]}, ROI_Y {roi[1]}, ROI_W {roi[2]}, ROI_H {roi[3]}")

        # reseta o recorte
        elif key == ord("x"):
            source.set_roi(None)
            status = save_session()

        elif key == ord("w"):
            wb = (int(status.get("wb_mode", 0)) + 1) % 5
            source.set("wb_mode", wb)
            if wb == 0:
                source.set("awb", 1)
                
            status = save_session()
            print("Balanço de branco:", ["auto", "sol", "nublado", "escritorio", "casa"][wb], "(recapture a cor do fundo: clique no pano)")

        elif key == ord("c"):
            source.set_seg_mode("luma" if bg_color else "color")
            status = save_session()
            bg_color = bg_color_from_status(status)
            
            print("Segmentação:", f"color {bg_color}" if bg_color else "luma")
            
        elif key == ord("b"):
            dest = paths["background"] / f"background_{args.session}_{next_index(paths['background']):03d}.png"
            cv2.imwrite(str(dest), source.read_raw())  # fundo do dataset: sempre sem compressão
            background = load_background(paths["background"], args.session)
            
            print("Fundo salvo:", dest.name)
            
        elif key == ord(" "):
            # o dataset recebe a imagem SEM compressão, segmentada de novo
            try:
                img = source.read_raw()
            except Exception as e:
                print("NÃO salvo: falha ao buscar a imagem sem compressão:", e)
                continue
            
            objects, mask, thres = process_image(img, background, ignore_border=False, bg_color=bg_color)
            valid = [o for o in objects if not o["touches_border"]]

            if mode == "individual" and len(valid) != 1:
                print(f"NÃO salvo: modo individual exige 1 peça válida, há {len(valid)}.")
                continue
            
            folder = paths["raw"] / (label if mode == "individual" else "multi")
            folder.mkdir(parents=True, exist_ok=True)
            name = (f"{label}_p{piece:02d}_{args.session}_{next_index(folder):04d}.png" if mode == "individual" else f"multi_{args.session}_{next_index(folder):04d}.png")
            
            cv2.imwrite(str(folder / name), img)  # PNG: sem perdas, imagem original
            
            append_metadata(paths["metadata"], {
                "file": str((folder / name).relative_to(paths["raw"])),
                "label": label if mode == "individual" else "",
                "piece_id": f"{label}_{piece:02d}" if mode == "individual" else "",
                "session": args.session, "mode": mode,
                "timestamp": datetime.now().isoformat(timespec="seconds"),
                "width": img.shape[1], "height": img.shape[0],
                "n_pieces": len(valid), "threshold": round(float(thres), 1),
            })
            
            print("Salvo:", name)
    cv2.destroyAllWindows()

if __name__ == "__main__":
    main()
