# Segmentação pela cor do fundo

> A matemática da conversão YCbCr e da distância de cor está em [Segmentação, seções 2 e 3](SEGMENTACAO.md#2-representação-da-cor).

Até aqui, a segmentação dependia do **brilho**: ou o fundo era escuro e as peças claras (limiar direto, `OBJ_CLARO`), ou havia uma foto da bandeja vazia para subtrair. Com o modo **cor**, basta dizer à placa **qual é a cor do fundo** (um pano verde, por exemplo): a peça é tudo o que está **longe dessa cor**, seja ela clara, escura ou colorida.

![Comparação entre os modos](img/comparacao_modos.png)

*Fundo verde com sombra. No modo luminância (sem foto de fundo), a peça azul tem quase o mesmo cinza que o verde e some. No modo cor, as duas aparecem e a sombra fica de fora.*

## Sumário

1. [Os dois modos](#1-os-dois-modos)
2. [Como a distância de cor é calculada](#2-como-a-distância-de-cor-é-calculada)
3. [Na placa](#3-na-placa)
4. [No servidor](#4-no-servidor)
5. [Como usar](#5-como-usar)
6. [Limitações](#6-limitações)
7. [Como foi verificado](#7-como-foi-verificado)

---

## 1. Os dois modos

| Modo | Imagem de entrada do limiar | Quando usar |
| --- | --- | --- |
| `luma` (padrão ao ligar) | cinza, ou `|cinza − fundo|` se houver foto de fundo | fundo preto/branco, retroiluminação, ou quando há foto da bandeja vazia |
| `color` | distância de cada pixel até a cor do fundo | fundo de cor viva e uniforme (pano, EVA, cartolina) |

Depois dessa primeira etapa, **o resto é igual** nos dois modos: gaussiano binomial, Otsu, abertura e fechamento. No modo `color` a distância é sempre "peça = valor alto", então o Otsu trata a peça como clara.

O modo e a cor ficam na RAM da placa e mudam com ela ligada (rota `/cor`). Ao reiniciar, ela volta para `luma` com `BG_COLOR_DEFAULT`.

## 2. Como a distância de cor é calculada

### Por que YCbCr e não RGB

Em RGB, a mesma cor mais clara ou mais escura muda os três canais juntos. Uma sombra no pano verde ficaria "longe" do verde e viraria peça. Em **YCbCr** (BT.601), o brilho fica num canal só (Y) e a cor em dois (Cb = azul − brilho, Cr = vermelho − brilho). Dá para dar **peso alto à cor e peso baixo ao brilho**, e a sombra pesa pouco.

### A conta (inteira, igual nos dois lados)

Conversão, com pesos de 8 bits (somam 256) e arredondamento:

```
Y  = (  77 R + 150 G +  29 B + 128) >> 8
Cb = (( -43 R -  85 G + 128 B + 128) >> 8) + 128
Cr = (( 128 R - 107 G -  21 B + 128) >> 8) + 128
```

Distância de um pixel `(Y, Cb, Cr)` até o fundo `(Yf, Cbf, Crf)`:

```
d = min(255, (CHROMA_W · (|Cb − Cbf| + |Cr − Crf|) + LUMA_W · |Y − Yf|) >> 2)
```

Com os padrões `CHROMA_W = 4` e `LUMA_W = 1`, a diferença de cor entra com peso 1 e a de brilho com peso ¼. É uma distância L1 (soma de módulos), barata no microcontrolador: sem raiz, sem ponto flutuante.

Exemplo com o fundo verde padrão `(0, 160, 60)`, que em YCbCr é `(101, 105, 56)`:

| Pixel | RGB | YCbCr | Distância |
| --- | --- | --- | --- |
| fundo | (0, 160, 60) | (101, 105, 56) | 0 |
| sombra (fundo a 60 %) | (0, 96, 36) | (60, 114, 85) | 48 |
| peça azul | (30, 80, 200) | (79, 196, 93) | 133 |
| peça cinza (metal) | (160, 160, 165) | (161, 131, 128) | 113 |
| peça preta | (30, 30, 30) | (30, 128, 128) | 112 |

As peças ficam acima de 100; a sombra, abaixo de 50. O Otsu escolhe sozinho um limiar entre os dois grupos.

### De onde vem a cor

A câmera entrega **RGB565** (5 bits de vermelho, 6 de verde, 5 de azul em 2 bytes, byte alto primeiro). A placa expande para 8 bits por canal deixando os bits que faltam em zero:

```
R = hb & 0xF8
G = ((hb & 0x07) << 5) | ((lb & 0xE0) >> 3)
B = (lb & 0x1F) << 3
```

No modo cor, o "cinza" usado pela E1 em cinza, pelo `/fundo` e pelo modo `luma` é o **Y** dessa conta, e o servidor usa exatamente o mesmo Y (`ip.grayscale()` com imagem colorida), não o `cv2.cvtColor`.

## 3. Na placa

### Configuração (`image_process.h`)

| Constante | Padrão | Função |
| --- | --- | --- |
| `COLOR_CAPTURE` | `true` | Captura em RGB565. `false` volta à captura em cinza (menos memória, sem modo cor) |
| `CHROMA_W` | 4 | Peso da cor |
| `LUMA_W` | 1 | Peso do brilho |
| `BG_COLOR_DEFAULT` | `{100, 45, 130}` (roxo) | Cor do fundo ao ligar |

`CHROMA_W` e `LUMA_W` precisam ser iguais no `config.py`.

### O que muda no código

- `inspect_objectos.ino`: com `COLOR_CAPTURE`, a câmera usa `PIXFORMAT_RGB565`, `fb_count = 1` e `CAMERA_GRAB_WHEN_EMPTY`. Com um único buffer, o primeiro quadro pode ser antigo; o `get_roi()` descarta um quadro antes de usar o seguinte.
- `image_process.h`:
  - `get_roi()` copia a ROI em RGB565 para `rgb_buf` e calcula o Y em `gray_buf`;
  - `set_bg_color(r, g, b)` guarda a cor e calcula o YCbCr do fundo **uma vez**;
  - `color_distance(dst)` gera a imagem de distância;
  - `color_plane(ch, dst)` extrai o plano R, G ou B (usado na E1 em cor e no `/raw`);
  - `threshold_otsu()` escolhe a entrada: distância de cor (modo `color`), diferença com o fundo, ou o cinza.
- `app_httpd.h`:
  - nova rota `/cor` (consulta, define a cor, troca o modo);
  - `/fundo?action=capturar` também mede a **cor média** da bandeja vazia e a usa como cor do fundo;
  - no modo `color`, a E1 manda a imagem em cor: contêiner **GC** com um pacote GI por canal ([COMPRESSAO.md](COMPRESSAO.md#8-contêiner-gc-e1-em-cor)), ou JPEG colorido;
  - `/raw` e `/paridade` mandam os planos R, G, B quando a captura é em cor;
  - cabeçalhos novos: `X-Channels` (1 ou 3) e `X-Seg-Mode` (no `/paridade`);
  - `/status` inclui `color_capture`, `seg_mode`, `bg_color`, `bg_ycbcr`, `chroma_w` e `luma_w`.

A E2 não muda de formato: a máscara continua binária, só a forma de calculá-la mudou.

### Memória

Em VGA, a captura em cor acrescenta o `rgb_buf` (2N ≈ 600 KB) e o quadro da câmera passa a ter 2 bytes por pixel. O total fica perto de **3,4 MB** dos ~4 MB de PSRAM. Para sobrar espaço, a média do fundo no `/fundo` passou a usar o `work_buf` como acumulador (antes alocava um buffer novo). Em QVGA, o uso cai para um quarto.

## 4. No servidor

| Módulo | O que mudou |
| --- | --- |
| `config.py` | `SEG_MODE`, `BG_COLOR` (usados só sem placa e sem `session_<s>.json`), `CHROMA_W`, `LUMA_W` |
| `image_process.py` | `ycbcr()`, `ycbcr_of_color()`, `color_distance()`, `rgb565_to_bgr()`, `bg_color_from_status()`, `pick_color()`; `segment()` e `process_image()` aceitam `bg_color` |
| `gi_decoder.py` | `decode_color()` e `color_compressed_size()` para o contêiner GC |
| `esp32_client.py` | `color()`, `set_color()`, `set_seg_mode()`, `seg_settings()`; `raw()`, `e1()` e `parity()` entendem imagem em cor |
| `capture_dataset.py` | clique escolhe a cor do fundo, `c` troca o modo, a sessão grava o modo e a cor |
| `classification_pipeline.py` | a E1 segmenta com a cor da placa; clique, `c` e `f` atualizam a cor |
| `training_pipeline.py` | cada sessão é segmentada no modo em que foi capturada; tamanhos da E1 em cor com o contêiner GC |

A regra é uma só: **o servidor sempre segmenta do mesmo jeito que a placa**. Ao vivo ele lê o modo e a cor do `/status` (`esp.seg_settings()`); no treino, do `session_<s>.json`.

## 5. Como usar

1. Grave o firmware com `COLOR_CAPTURE = true`.
2. Estenda o pano colorido e ilumine de forma **difusa**.
3. Defina a cor do fundo, de um destes jeitos:
   - `http://IP/fundo?action=capturar` com a bandeja vazia (mede a cor média) e depois `http://IP/cor?mode=color`;
   - `http://IP/cor?r=0&g=160&b=60` ou `http://IP/cor?hex=00A03C`;
   - clique no fundo na janela do `capture_dataset.py` (ou do `classification_pipeline.py` na E1 em cor).
4. Confira na janela do `capture_dataset.py`: a linha `segmentacao:` deve mostrar `color` com a cor do pano.
5. Monte o dataset (uma sessão por pano/modo), treine e classifique normalmente.

Para voltar ao modo antigo: `http://IP/cor?mode=luma`.

## 6. Limitações

- **Peças da cor do fundo** somem. Escolham uma cor que nenhuma peça tenha (o sensor ultrassônico é azul: evitem pano azul; o joelho é bege/marrom: evitem pano bege).
- **Fundo sem cor** (branco, cinza, preto) tem Cb ≈ Cr ≈ 128, igual às peças metálicas. Aí a distância vira quase só brilho; usem o modo `luma` ou aumentem `LUMA_W`.
- **Sombras fortes** escurecem e dessaturam o pano: o Cb/Cr da sombra se aproxima de 128 e a distância cresce. Num teste sintético com sombra de 40 %, parte da sombra entrou na máscara. Luz difusa resolve; diminuir `LUMA_W` ou aumentar `OPEN_K` ajuda.
- **Reflexos** no metal puxam o pixel para o branco (longe do verde): continuam sendo peça, o que é o desejado.
- **Custo:** a E1 em cor manda três planos, cerca de 3× os bytes da E1 em cinza, e a captura em RGB565 é um pouco mais lenta. A E2 só ganha a conta da distância (uma passada pela imagem).
- O **balanço de branco automático** pode mudar a cor do pano ao longo do tempo. Depois de ajustar a câmera, recapturem a cor (`f` ou clique).

## 7. Como foi verificado

- O firmware compila sem avisos com `COLOR_CAPTURE = true` e `false` (arduino-cli, core esp32 2.0.9).
- As funções de cor do firmware foram compiladas no PC e comparadas com o Python em **50 casos** (5 cores de fundo, 2 tamanhos, 5 combinações de kernels e pesos): cinza, distância, limiar, YCbCr do fundo, planos RGB e máscara **idênticos** em todos.
- Contêiner GC gerado com o `rle_huff.cpp` original: decodificado pelo Python igual a `quantize()` para 1, 2, 4, 6 e 8 bits, com tamanho igual a `color_compressed_size()`.
- Dataset sintético em cor (fundo verde com gradiente de luz e sombra, 5 classes, peças escuras e claras): o `training_pipeline` segmentou as 180 fotos sem nenhuma falha, inclusive na E1 com 1 bit; o modo luminância sem fundo não encontrava a peça escura.
- Cliente testado contra uma ESP32 simulada: `/cor`, `seg_settings()` e a E1 em cor.