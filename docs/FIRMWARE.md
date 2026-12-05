# Firmware da ESP32-CAM (`src/edger/inspect_objectos`)

Firmware enxuto que transforma a ESP32-CAM num servidor HTTP de imagens. Ele captura em **tons de cinza, sem compressão**, e faz na própria placa só o que cada estratégia exige: comprimir (E1) ou segmentar e comprimir (E2).

## Sumário

1. [Arquivos](#1-arquivos)
2. [Como gravar](#2-como-gravar)
3. [Configuração](#3-configuração)
4. [Módulos](#4-módulos)
5. [Referência das rotas HTTP](#5-referência-das-rotas-http)
6. [Memória](#6-memória)
7. [O exemplo CameraWebServer](#7-o-exemplo-camerawebserver)

---

## 1. Arquivos

| Arquivo | Conteúdo |
| --- | --- |
| `inspect_objectos.ino` | Arquivo principal: inicializa a câmera, define a ROI, conecta no Wi-Fi e liga o servidor |
| `camera_pins.h` | Pinos do módulo de câmera da AI Thinker ESP32-CAM |
| `image_process.h` | Constantes da segmentação, buffers, ROI, gaussiano, Otsu, erosão, dilatação e segmentação |
| `app_httpd.h` | Todas as rotas HTTP |
| `rle_huff.h` / `rle_huff.cpp` | Compressão GI (cópia de `src/enconding/`) |
| `keys.h` | Nome e senha do Wi-Fi (`WIFI_SSID`, `WIFI_PASS`); **não deve ir para o Git** |
| `partitions.csv` | Divisão da memória flash (cerca de 3,75 MB para o programa) |

> Se alterarem `src/enconding/rle_huff.cpp` ou `rle_huff.h`, copiem a nova versão para esta pasta: o firmware compila a cópia local.

## 2. Como gravar

1. Instale o pacote **esp32 da Espressif** no Gerenciador de Placas da Arduino IDE.
2. Crie o `keys.h` na pasta do sketch:
   ```cpp
   #pragma once
   #define WIFI_SSID "nome_da_rede"
   #define WIFI_PASS "senha_da_rede"
   ```
3. Abra o `inspect_objectos.ino`. A pasta precisa se chamar `inspect_objectos`, igual ao `.ino`, senão a IDE não abre o sketch.
4. Em *Ferramentas*: placa **AI Thinker ESP32-CAM** e **PSRAM habilitada**.
5. Grave (se o módulo não tiver placa USB com botão, ligue o GPIO0 ao GND durante a gravação).
6. Abra o Monitor Serial em **9600** baud. A placa mostra o tamanho do quadro, a ROI e, depois de conectar, o IP:
   ```
   Quadro 640x480 | ROI 640x480 em (0,0)
   Conectando ao Wi-Fi.....
   Pronto: http://10.13.31.16
   ```
7. Teste no navegador: `http://IP/status` deve devolver um JSON.

## 3. Configuração

### Captura (`inspect_objectos.ino`)

| Constante | Padrão | Função |
| --- | --- | --- |
| `FRAME_SIZE` | `FRAMESIZE_VGA` | Resolução (VGA = 640×480). `FRAMESIZE_QVGA` (320×240) deixa a segmentação cerca de 4× mais rápida |
| `ROI_X`, `ROI_Y` | 0 | Canto superior esquerdo da região de interesse |
| `ROI_W`, `ROI_H` | 0 | Largura e altura da ROI (0 = até o fim do quadro) |

A **ROI** recorta só a área útil (a esteira) antes de qualquer processamento. Vale para todas as rotas: imagem, máscara e fundo têm o tamanho da ROI.

Os ajustes fixos do sensor ficam em `init_camera()`. Depois de achar bons valores de exposição e ganho (pela rota `/set` ou pelas teclas do `capture_dataset.py`), descomentem e gravem:

```cpp
s->set_exposure_ctrl(s, 0);   // desliga a exposição automática
s->set_aec_value(s, 300);     // exposição manual
s->set_gain_ctrl(s, 0);       // desliga o ganho automático
s->set_agc_gain(s, 0);        // ganho manual
```

### Segmentação (`image_process.h`)

| Constante | Padrão | Valores | Função |
| --- | --- | --- | --- |
| `OBJ_CLARO` | `true` | `true` / `false` | Sem fundo capturado: a peça é mais clara que o fundo? (retroiluminação ou fundo branco: `false`) |
| `GAUSS_K` | 3 | 1, 3, 5, 7, 9 | Tamanho do gaussiano (1 desliga) |
| `OPEN_K` | 3 | 0/1 ou ímpar | Abertura: remove pontos soltos |
| `CLOSE_K` | 3 | 0/1 ou ímpar | Fechamento: fecha falhas pequenas (valores grandes fecham os furos das peças) |
| `N_BACKGROUNDS` | 8 | inteiro | Quadros na média do fundo |
| `COLOR_CAPTURE` | `true` | `true` / `false` | Captura em cor (RGB565). Necessário para segmentar pela cor do fundo. `false` volta à captura em cinza, que gasta menos memória |
| `CHROMA_W` | 4 | inteiro ≥ 0 | Peso da diferença de **cor** (Cb, Cr) na distância até a cor do fundo |
| `LUMA_W` | 1 | inteiro ≥ 0 | Peso da diferença de **brilho** (Y). Baixo = sombras pesam pouco; aumente para fundos cinza/brancos/pretos |
| `BG_COLOR_DEFAULT` | `{100, 45, 130}` (roxo) | R, G, B | Cor do fundo ao ligar a placa (muda pela rota `/cor`) |

**`OBJ_CLARO`, `GAUSS_K`, `OPEN_K`, `CLOSE_K`, `CHROMA_W` e `LUMA_W` precisam ser iguais a `BRIGHT_OBJECT`, `GAUSS_K`, `OPEN_K`, `CLOSE_K`, `CHROMA_W` e `LUMA_W` do `src/server/config.py`.**

A placa tem dois **modos de segmentação**, trocados em tempo de execução pela rota `/cor`: `luma` (o de sempre: limiar no cinza ou diferença com a imagem de fundo) e `color` (a peça é o que está longe da cor do fundo). Ela liga em `luma`. Detalhes em [SEGMENTACAO_POR_COR.md](SEGMENTACAO_POR_COR.md). Valores inválidos (gaussiano par ou maior que 9, morfologia par) são barrados na compilação por `static_assert`.

## 4. Módulos

### `inspect_objectos.ino`

Junta tudo. O `loop()` não faz nada: todo o trabalho acontece nas tarefas do servidor HTTP.

| Função | O que faz |
| --- | --- |
| `init_camera()` | Configura o sensor: RGB565 com 1 buffer e "espera o quadro novo" quando `COLOR_CAPTURE`; cinza com 2 buffers e "sempre o mais recente" quando não. Liga o balanço de branco automático |
| `setup_roi()` | Lê o tamanho do quadro inteiro (`FW`, `FH`, `N_CAP`) e aplica a ROI inicial com `set_roi()` |
| `setup()` | Verifica a PSRAM, inicia a câmera, define a ROI, aloca os buffers, conecta no Wi-Fi e liga o servidor |

### `image_process.h`

Toda a parte de imagem da placa. Os buffers são alocados **uma única vez** na PSRAM, do tamanho do quadro inteiro, para a ROI poder mudar em execução. A matemática de cada função está em [Segmentação](SEGMENTACAO.md).

| Função | O que faz | Fundamento |
| --- | --- | --- |
| `alloc_buffers()` | Aloca `rgb_buf` (em cor), `gray_buf`, `tmp_buf`, `aux_buf`, `mask_buf`, `background_buff`, `bits_buf` e a área de trabalho `work_buf` | [Firmware, Memória](#6-memória) |
| `set_roi(x, y, w, h)` | Valida e aplica a região de interesse; apaga o fundo guardado | — |
| `get_roi(t_capture)` | Pega um quadro (em cor, descarta um antes), copia a ROI e calcula o cinza Y | [Segmentação 2](SEGMENTACAO.md#2-representação-da-cor) |
| `rgb_at(i, r, g, b)` | Expande o pixel RGB565 para 8 bits por canal | [Segmentação 2.1](SEGMENTACAO.md#21-rgb565) |
| `luma()`, `chroma_b()`, `chroma_r()` | RGB → YCbCr (BT.601, inteiro) | [Segmentação 2.2](SEGMENTACAO.md#22-ycbcr-itu-r-bt601-faixa-cheia) |
| `set_bg_color(r, g, b)` | Guarda a cor do fundo e o YCbCr dela | — |
| `color_distance(dst)` | Distância de cada pixel à cor do fundo | [Segmentação 3.2](SEGMENTACAO.md#32-distância-à-cor-do-fundo) |
| `color_plane(ch, dst)` | Extrai o plano R, G ou B (E1 em cor, `/raw`) | — |
| `reflex(i, n)` | Índice refletido na borda (reflect-101) | [Segmentação 4.3](SEGMENTACAO.md#43-borda) |
| `binomial_kernel(k, c)` | Coeficientes binomiais: a aproximação inteira da gaussiana | [Segmentação 4.1](SEGMENTACAO.md#41-o-núcleo) |
| `gaussian_blur(src, dst)` | Gaussiano `GAUSS_K`×`GAUSS_K` separável, inteiro, com uma divisão arredondada no fim | [Segmentação 4.2](SEGMENTACAO.md#42-separabilidade) |
| `otsu(img, n)` | Limiar que maximiza a variância entre classes | [Segmentação 5](SEGMENTACAO.md#5-limiarização-de-otsu) |
| `morph_1d(...)` | Uma passada 1D (horizontal ou vertical) de mínimo ou máximo | [Segmentação 6.2](SEGMENTACAO.md#62-separabilidade-do-quadrado) |
| `erode()`, `dilate()` | Erosão e dilatação com elemento quadrado k×k (duas passadas 1D) | [Segmentação 6](SEGMENTACAO.md#6-morfologia-matemática) |
| `threshold_otsu()` | Segmentação completa: entrada (cor do fundo, diferença com o fundo ou cinza) → gaussiano → Otsu → abertura → fechamento. Escreve `mask_buf` (0/1) e devolve o limiar | [Segmentação 1](SEGMENTACAO.md#1-visão-geral) |
| `pack_bits()` | Empacota a máscara em 8 pixels por byte | [Segmentação 7](SEGMENTACAO.md#7-empacotamento-da-máscara) |

Variáveis de estado: `W`, `H`, `OX`, `OY`, `N` (ROI atual), `FW`, `FH`, `N_CAP` (quadro inteiro), `has_background`, `seg_mode` (`SEG_LUMA` ou `SEG_COLOR`), `bg_r/g/b` e `bg_y/cb/cr` (cor do fundo).

### `app_httpd.h`

| Função | O que faz |
| --- | --- |
| `get_param(req, key, val, n)` | Lê um parâmetro da query string |
| `set_headers(req, h, t_cap, t_proc)` | Cabeçalhos comuns: tamanho e tempos |
| `send_color_planes()`, `send_e1_color()` | Envio em partes dos planos R, G, B e do contêiner GC |
| `raw_handler`, `e1_handler`, `e2_handler`, `parity_handler`, `background_handler`, `color_handler`, `roi_handler`, `set_handler`, `status_handler` | Uma função por rota (ver a referência abaixo) |
| `register_route(srv, uri, handler)` | Registra uma rota GET |
| `start_server()` | Liga o servidor HTTP na porta 80 (até 12 rotas) e registra todas |

### `rle_huff.h` / `rle_huff.cpp`

Compressão GI: quantização, RLE e Huffman canônico. Formato e matemática em [Compressão](COMPRESSAO.md).

## 5. Referência das rotas HTTP

Todas as rotas são `GET` na porta 80. Toda resposta com imagem traz:

| Cabeçalho | Conteúdo |
| --- | --- |
| `X-Width`, `X-Height` | Tamanho da ROI |
| `X-Capture-Time-us` | Captura do quadro + recorte da ROI, em µs |
| `X-Proc-Time-us` | Processamento na placa (compressão; na E2, também a segmentação), em µs. Na E1 em cor vem 0: o tempo real vai no rodapé do contêiner GC |
| `X-Channels` | `1` (cinza) ou `3` (cor, planos R, G, B) |

### `/raw`

Imagem **sem compressão**, para montar o dataset.

- **Resposta:** com `COLOR_CAPTURE = false`, `N` bytes de cinza, linha após linha. Com `COLOR_CAPTURE = true`, `3N` bytes: plano R, plano G e plano B (`X-Channels: 3`). Com `/raw?fmt=rgb565`, os `2N` bytes RGB565 da câmera direto (byte alto primeiro, cabeçalho `X-Pixel-Format: rgb565`): um terço menos dados, e o servidor expande com a mesma conta da placa.

### `/e1`: estratégia E1

| Parâmetro | Padrão | Valores |
| --- | --- | --- |
| `bits` | 8 | 1 a 8 (8 = sem perdas) |
| `codec` | `gi` | `gi` ou `jpeg` |
| `q` | 50 | 1 a 100 (só com `codec=jpeg`, escala do OpenCV) |

- **Resposta:** pacote GI (`application/octet-stream`) ou JPEG (`image/jpeg`). **No modo `color`** a E1 manda a imagem em cor: um contêiner **GC** com um pacote GI por canal (R, G, B), formato em [COMPRESSAO.md](COMPRESSAO.md#8-contêiner-gc-e1-em-cor), ou um JPEG colorido.
- **Cabeçalhos extras:** `X-Codec` (`gi` ou `jpeg`), `X-Bits` ou `X-Quality`, `X-Raw-Bytes` (tamanho sem compressão = canais × largura × altura), `X-Channels`.
- **Exemplos:** `/e1?bits=4`, `/e1?codec=jpeg&q=70`.

### `/e2`: estratégia E2

| Parâmetro | Padrão | Valores |
| --- | --- | --- |
| `fmt` | `gi` | `gi` (comprimida), `bits` (8 pixels por byte) ou `bytes` (1 byte por pixel, 0/1) |

- **Resposta:** a máscara no formato pedido. No formato `gi`, a máscara 0/1 é comprimida com `bits = 8`.
- **Cabeçalhos extras:** `X-Threshold` (limiar de Otsu), `X-Format`, `X-Raw-Bytes` (máscara empacotada = ⌈largura × altura / 8⌉).

### `/paridade`

Imagem **e** máscara do **mesmo quadro**, para comparar a segmentação da placa com a do Python (`ESP32().parity()` no servidor).

- **Resposta:** a imagem (`N` bytes de cinza, ou `3N` bytes R, G, B com `COLOR_CAPTURE = true`) seguida de `N` bytes de máscara (0/1), com `N = largura × altura`.
- **Cabeçalhos extras:** `X-Threshold`, `X-Fundo` (`1` se há fundo capturado), `X-Channels`, `X-Seg-Mode` (`luma` ou `color`).

### `/fundo`

| Chamada | Efeito | Resposta |
| --- | --- | --- |
| `/fundo?action=capturar` | Tira a média de `N_BACKGROUNDS` quadros (bandeja **vazia**) e guarda como fundo. Em cor, também mede a **cor média** do fundo e passa a usá-la no modo `color` | `fundo capturado` (+ `cor media R,G,B`) |
| `/fundo?action=limpar` | Apaga o fundo; a segmentação passa a usar só o limiar e `OBJ_CLARO` | `fundo apagado` |
| `/fundo` | Baixa o fundo guardado | `N` bytes, ou erro 404 `sem fundo` |

O fundo fica só na RAM: **some quando a placa reinicia**.

### `/cor`

Cor do fundo e modo de segmentação.

| Chamada | Efeito |
| --- | --- |
| `/cor` | Só consulta |
| `/cor?r=0&g=160&b=60` | Define a cor do fundo (R, G, B) e liga o modo `color` |
| `/cor?hex=00A03C` | O mesmo, em hexadecimal |
| `/cor?mode=color` / `/cor?mode=luma` | Troca o modo sem mudar a cor |

- **Resposta:** JSON `{"color_capture": true, "seg_mode": "color", "bg_color": [0,160,60], "bg_ycbcr": [101,105,56], "chroma_w": 4, "luma_w": 1}`.
- Com `COLOR_CAPTURE = false`, pedir o modo `color` dá erro 400 e a placa continua em `luma`.

### `/roi`

Muda a região de interesse com a placa ligada, sem regravar: `/roi?x=120&y=200&w=400&h=280` (pixels do quadro inteiro), `/roi?reset=1` volta ao quadro todo e `/roi` só consulta. Responde `{"roi":[x,y,w,h],"quadro":[640,480]}`. Os buffers já são do tamanho do quadro inteiro, então qualquer recorte cabe. O fundo guardado é apagado (tem o tamanho da ROI antiga) e, ao reiniciar, a placa volta a `ROI_X`, `ROI_Y`, `ROI_W`, `ROI_H`. Um recorte menor também deixa a transferência mais rápida.

### `/set`

Ajusta o sensor: `/set?var=X&val=Y`. Responde `ok` ou erro 400.

| `var` | Valores | Efeito |
| --- | --- | --- |
| `aec` | 0 / 1 | Exposição automática |
| `aec_value` | 0 a 1200 | Exposição manual (com `aec=0`) |
| `agc` | 0 / 1 | Ganho automático |
| `agc_gain` | 0 a 30 | Ganho manual (com `agc=0`) |
| `brightness` | −2 a 2 | Brilho |
| `contrast` | −2 a 2 | Contraste |
| `saturation` | −2 a 2 | Saturação |
| `awb` | 0 / 1 | Balanço de branco automático (ligado por padrão: desligado, a imagem fica esverdeada) |
| `awb_gain` | 0 / 1 | Ganho do balanço de branco |
| `wb_mode` | 0 a 4 | 0 automático, 1 sol, 2 nublado, 3 escritório, 4 casa. Um preset fixo deixa a cor do fundo estável durante a captura |

### `/status`

JSON com o estado da placa:

```json
{"largura": 640, "altura": 480, "roi": [0, 0, 640, 480], "fundo": true,
 "obj_claro": true, "gauss_k": 3, "open_k": 3, "close_k": 3,
 "aec": 0, "aec_value": 300, "agc": 0, "agc_gain": 0, "brightness": 0, "contrast": 0}
```

Os campos de `/cor` (`color_capture`, `seg_mode`, `bg_color`, `bg_ycbcr`, `chroma_w`, `luma_w`) também vêm no `/status`. O servidor usa `obj_claro`, `gauss_k`, `open_k`, `close_k`, `chroma_w` e `luma_w` para avisar quando a segmentação da placa difere do `config.py`, e `seg_mode`/`bg_color` para segmentar a E1 do mesmo jeito que a placa.

## 6. Memória

Todos os buffers ficam na PSRAM e são alocados uma vez, no `setup()`. Em VGA (N = 307.200 pixels):

| Buffer | Tamanho | Uso |
| --- | --- | --- |
| `gray_buf` | N | ROI em cinza |
| `tmp_buf` | N | imagem suavizada |
| `aux_buf` | N | diferença com o fundo e passo da morfologia |
| `mask_buf` | N | máscara 0/1 |
| `background_buff` | N | fundo |
| `bits_buf` | N/8 | máscara empacotada |
| `work_buf` | `gi_max_size(W, H)` ≈ 2N | área compartilhada: passada do gaussiano, soma da média do fundo **e** saída da compressão GI |
| `rgb_buf` | 2N | ROI em RGB565 (só com `COLOR_CAPTURE = true`) |

Em cor e VGA o total fica perto de 3,4 MB, dentro dos ~4 MB de PSRAM da AI Thinker, já contando o quadro RGB565 da câmera (`fb_count = 1`). O cinza, nesse caso, é o Y calculado do RGB565 com a mesma conta inteira do servidor.

O `work_buf` é compartilhado porque o gaussiano e a compressão nunca acontecem ao mesmo tempo: na E2, a segmentação termina antes da compressão começar. Isso economiza cerca de 600 KB em VGA. Se a alocação falhar, a placa avisa no Serial: reduzam a resolução para QVGA ou a ROI.

## 7. O exemplo CameraWebServer

A pasta `src/edger/CameraWebServer/` guarda o exemplo original da Espressif, com página de controle e vídeo ao vivo. Ele **não** tem as rotas do projeto, mas é útil para posicionar a câmera e ajustar a luz. Já está configurado para a AI Thinker (`CAMERA_MODEL_AI_THINKER` em `board_config.h`). O guia do exemplo está em `src/edger/README.md`.