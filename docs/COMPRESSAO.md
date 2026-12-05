# Compressão GI (RLE + Huffman canônico)

O formato **GI** foi implementado pelo grupo para reduzir o que a ESP32 envia pela rede. A compressão roda na placa, em C; a descompressão roda no servidor, em Python.

## Sumário

1. [Arquivos](#1-arquivos)
2. [Como o algoritmo funciona](#2-como-o-algoritmo-funciona)
3. [Formato do pacote](#3-formato-do-pacote)
4. [Codificador em C (`rle_huff`)](#4-codificador-em-c-rle_huff)
5. [Decodificadores em Python](#5-decodificadores-em-python)
6. [Testar a compressão no PC](#6-testar-a-compressão-no-pc)
7. [Cuidados](#7-cuidados)
8. [Contêiner GC (E1 em cor)](#8-contêiner-gc-e1-em-cor)
9. [Fundamentos matemáticos](#9-fundamentos-matemáticos)
10. [Referências](#10-referências)

---

## 1. Arquivos

| Arquivo | Onde roda | Função |
| --- | --- | --- |
| `src/enconding/rle_huff.h` | ESP32 e PC | Formato do pacote e interface do codificador |
| `src/enconding/rle_huff.cpp` | ESP32 e PC | Codificador (`gi_encode`) |
| `src/enconding/decod.py` | PC | Decodificador de referência, por linha de comando (lê `.gi` e salva PNG) |
| `src/enconding/test_rle_huff.cpp` | PC | Comprime uma imagem e mostra as estatísticas |
| `src/enconding/stb_image.h` | PC | Leitura de PNG/JPEG para o teste (biblioteca de terceiros) |
| `src/server/gi_decoder.py` | servidor | Decodificador usado pelo sistema (mesmo algoritmo do `decod.py`, a partir dos bytes da resposta HTTP) |
| `src/edger/inspect_objectos/rle_huff.*` | ESP32 | Cópia do codificador compilada no firmware |

## 2. Como o algoritmo funciona

**1. Quantização.** Cada pixel mantém só os `bits` bits mais significativos (`valor >> (8 − bits)`). Com `bits = 8` não há perda; com menos bits, tons vizinhos viram o mesmo nível e surgem corridas mais longas.

**2. RLE.** A imagem, lida linha após linha, vira uma sequência de corridas `(comprimento, valor)`. Uma corrida tem no máximo 255 pixels (`GI_MAX_RUN`); corridas maiores são divididas.

**3. Huffman canônico.** Comprimentos e valores ganham **tabelas de Huffman separadas**, porque têm distribuições muito diferentes. Símbolos frequentes recebem códigos curtos.

**4. Códigos canônicos.** Ordenando os símbolos por (tamanho do código, símbolo), o primeiro recebe o código 0 e cada seguinte recebe o anterior + 1, deslocado à esquerda quando o tamanho aumenta. Assim o pacote só precisa levar o **tamanho** do código de cada símbolo, e não o código inteiro.

**5. Duas passadas.** O codificador percorre a imagem duas vezes: a primeira só conta as frequências para montar as tabelas; a segunda escreve os códigos.

Na reconstrução, cada índice quantizado volta para o **centro do seu intervalo**: com 4 bits, o índice 3 representa os tons 48 a 63 e vira 56.

## 3. Formato do pacote

Todos os campos são *little-endian*.

| Deslocamento | Tamanho | Campo |
| --- | --- | --- |
| 0 | 2 | magic `'G' 'I'` |
| 2 | 1 | versão (`GI_VERSION` = 1) |
| 3 | 1 | bits de quantização (1 a 8) |
| 4 | 2 | largura (uint16) |
| 6 | 2 | altura (uint16) |
| 8 | 4 | número de corridas (uint32) |
| 12 | 2 | `kc` = nº de símbolos da tabela de comprimentos |
| 14 | 2·`kc` | pares (comprimento da corrida, tamanho do código), em ordem crescente de símbolo |
| … | 2 | `kv` = nº de símbolos da tabela de valores |
| … | 2·`kv` | pares (valor quantizado, tamanho do código) |
| … | … | bitstream (bit mais significativo primeiro): para cada corrida, código do comprimento e depois código do valor |

Tamanho total = 12 + (2 + 2·`kc`) + (2 + 2·`kv`) + ⌈bits do fluxo / 8⌉.

## 4. Codificador em C (`rle_huff`)

```c
size_t gi_max_size(uint16_t w, uint16_t h);
size_t gi_encode(const uint8_t *img, uint16_t w, uint16_t h, uint8_t bits,
                 uint8_t *out, size_t out_cap, gi_stats_t *stats);
```

| Função | Descrição |
| --- | --- |
| `gi_max_size(w, h)` | Maior tamanho possível do pacote; use para alocar o buffer de saída (na ESP: `ps_malloc(gi_max_size(w, h))`) |
| `gi_encode(...)` | Comprime `img` (w×h bytes, 1 byte por pixel) mantendo `bits` bits. Devolve o número de bytes escritos em `out`, ou 0 em caso de erro (parâmetros inválidos ou `out_cap` insuficiente) |

`stats` é opcional (pode ser `NULL`) e devolve o número de corridas, de símbolos de cada tabela e o tamanho do cabeçalho, do fluxo e do total.

O codificador **não usa `malloc` nem a STL**: a memória de trabalho é estática (cerca de 9 KB), o que o torna seguro para a ESP32. Por isso também não é seguro chamá-lo de duas tarefas ao mesmo tempo; no firmware, o servidor HTTP atende um pedido por vez.

## 5. Decodificadores em Python

### `src/server/gi_decoder.py` (usado pelo sistema)

| Função | Descrição |
| --- | --- |
| `read_header(data)` | Devolve `(bits, largura, altura, nº de corridas)`; erro se não for um pacote GI versão 1 |
| `decode(data)` | Devolve `(bits, índices)`, com os índices quantizados numa matriz altura × largura |
| `reconstruct(indices, bits)` | Índice → tom de cinza, no centro do intervalo |
| `decode_image(data)` | Pacote da E1 → imagem em cinza reconstruída |
| `decode_mask(data)` | Pacote da E2 → máscara 0/255 (exige `bits = 8`) |
| `quantize(img, bits)` | O que a E1 entrega ao servidor depois de comprimir e descomprimir, sem precisar comprimir de verdade |
| `compressed_size(img, bits)` | Número **exato** de bytes que o `gi_encode()` geraria, sem montar o fluxo de bits |

O `compressed_size()` é exato porque o custo total de um código de Huffman ótimo não depende de como os empates são resolvidos: basta somar as fusões da construção da árvore. Ele é usado pela avaliação offline do `training_pipeline.py`, que mede bytes e acurácia sem a placa.

A descompressão é Python puro. Na E2, a máscara volta em poucos milissegundos; na E1 sem perdas, uma imagem VGA leva da ordem de centenas de milissegundos, porque quase todo pixel vira uma corrida. Esse tempo aparece separado como `t_decompress_ms`.

### `src/enconding/decod.py` (ferramenta de linha de comando)

```bash
python src/enconding/decod.py arquivo.gi                 # salva arquivo_decoded.png
python src/enconding/decod.py arquivo.gi -o saida.png
```

Precisa do **Pillow** (`pip install pillow`), que não está no `requirements.txt`.

## 6. Testar a compressão no PC

```bash
cd src/enconding
g++ -O2 -o test_rle_huff test_rle_huff.cpp rle_huff.cpp
./test_rle_huff parafuso_0.png 4            # comprime com 4 bits -> parafuso_0_q4.gi
python decod.py parafuso_0_q4.gi            # descomprime -> parafuso_0_q4_decoded.png
```

O teste mostra o número de corridas, os símbolos de cada tabela, o tamanho do cabeçalho e do fluxo e a razão de compressão.

## 7. Cuidados

- **A máscara da E2 deve ser comprimida com `bits = 8`.** A máscara da ESP32 tem valores 0 e 1. Com `bits = 1`, o codificador guarda só o bit mais significativo, que é sempre 0: a máscara inteira viraria zero, sem erro. O firmware já faz isso certo, e o `decode_mask()` recusa pacotes com outro valor.
- **O RLE não ajuda em imagem ruidosa sem perdas.** Na E1 com 8 bits, pixels vizinhos raramente são iguais, então quase todo pixel vira uma corrida e a razão de compressão fica perto de 1. Com menos bits, as corridas crescem e a compressão melhora muito.
- **Mantenham as duas cópias iguais.** O firmware compila a cópia em `src/edger/inspect_objectos/`. Se mudarem o codificador em `src/enconding/`, copiem para lá.

## 8. Contêiner GC (E1 em cor)

O codificador GI trabalha com **um plano de 8 bits**. Para mandar a imagem colorida na E1 (modo de segmentação `color`), o firmware separa a ROI em três planos (R, G e B, cada um com 8 bits expandidos do RGB565), comprime cada um com o **mesmo** `gi_encode()` e junta tudo num contêiner simples. O codificador não foi alterado.

| Deslocamento | Tamanho | Campo |
| --- | --- | --- |
| 0 | 2 | magic `'G' 'C'` |
| 2 | 1 | número de planos (3) |
| 3 | 1 | reservado (0) |
| 4 | 4 | tamanho do pacote GI do plano R (uint32, *little-endian*) |
| 8 | … | pacote GI do plano R |
| … | 4 + … | tamanho e pacote do plano G |
| … | 4 + … | tamanho e pacote do plano B |
| fim − 4 | 4 | tempo total de compressão na placa, em µs (uint32) |

Os planos são comprimidos e enviados **um de cada vez** (cada pacote cabe no `work_buf`), em resposta HTTP em partes (*chunked*). Por isso o tempo de compressão só é conhecido no fim e vai no rodapé, e não no cabeçalho `X-Proc-Time-us`.

No servidor:

- `gi_decoder.decode_color(data)` → `(bits, imagem BGR, tempo_us)`; cada plano passa pelo `decode()` normal.
- `gi_decoder.color_compressed_size(img_bgr, bits)` → tamanho exato do contêiner sem montá-lo (usado na avaliação offline do treino).
- `gi_decoder.quantize()` funciona igual em imagem colorida: quantiza os três canais.

Verificado com o codificador em C: para 1, 2, 4, 6 e 8 bits, a imagem decodificada é idêntica a `quantize(img, bits)` e o tamanho bate byte a byte com `color_compressed_size()`.

Custo: três planos ≈ três vezes os bytes da E1 em cinza. A E2 não muda: a máscara continua sendo 1 plano binário, seja qual for o modo de segmentação.

## 9. Fundamentos matemáticos

A compressão de imagens explora três redundâncias [1]: **de codificação** (símbolos frequentes merecem códigos curtos), **espacial** (pixels vizinhos parecidos) e **irrelevante** (informação que a aplicação não usa). O GI ataca as três: a quantização remove informação irrelevante, o RLE remove a redundância espacial e o Huffman remove a de codificação.

### 9.1 Razão de compressão

Com $n_1$ bytes sem compressão e $n_2$ comprimidos:

$$
C_R = \frac{n_1}{n_2}, \qquad R_D = 1 - \frac{1}{C_R}
$$

$R_D$ é a fração redundante dos dados. Na E1, $n_1$ é canais × largura × altura; na E2, $\lceil N/8 \rceil$ (1 bit por pixel). O `training_pipeline` mostra $C_R$ na coluna `compression_ratio`.

### 9.2 Quantização uniforme

Com $b$ bits, o passo é $\Delta = 2^{8-b}$, e cada pixel vira o índice

$$
q = \left\lfloor \frac{f}{\Delta} \right\rfloor = f \gg (8 - b)
$$

Na reconstrução, o índice volta ao **centro** do intervalo $[q\Delta,\ (q+1)\Delta)$:

$$
\hat f = q\,\Delta + \frac{\Delta}{2} \qquad (\text{para } b < 8)
$$

O erro fica limitado a $\lvert f - \hat f \rvert \le \Delta / 2$. Se $f$ for aproximadamente uniforme dentro do intervalo, o erro quadrático médio é

$$
\mathrm{EQM} = \frac{\Delta^2}{12}
\qquad\Rightarrow\qquad
\mathrm{PSNR} \approx 10 \log_{10} \frac{255^2}{\Delta^2 / 12} \approx 6{,}02\, b + 10{,}8 \ \text{dB}
$$

Cada bit a menos reduz o PSNR em cerca de 6 dB. Esse é o único passo **com perdas** do GI.

**Efeito do RGB565.** A câmera entrega R e B com 5 bits e G com 6 (ver [Segmentação, 2.1](SEGMENTACAO.md#21-rgb565)). Quantizar para $b \ge 6$ não muda nenhum índice relevante: os pacotes de 6, 7 e 8 bits têm exatamente o mesmo tamanho, e a E1 a 6 bits é, na prática, sem perdas para este sensor.

**Efeito na segmentação por cor.** A distância à cor do fundo depende de diferenças pequenas de $C_b$ e $C_r$. Com $b = 1$, o roxo do pano (138, 133, 218) e um metal (160, 160, 165) caem no **mesmo** nível, (192, 192, 192): a peça desaparece. Por isso a acurácia da E1 despenca abaixo de 4 bits, e não cai aos poucos.

### 9.3 RLE

A imagem é lida linha após linha como um único vetor e vira uma sequência de $R$ corridas $(\ell_k, v_k)$, com $1 \le \ell_k \le 255$ (`GI_MAX_RUN`) [2]. Uma corrida mais longa é dividida, então

$$
R \ \ge\ \left\lceil \frac{N}{255} \right\rceil
$$

O RLE só compensa quando as corridas são longas:

| Imagem | Corridas | Por quê |
| --- | --- | --- |
| Máscara (E2) | poucas: em cada linha, fundo, peça, fundo | dois valores, regiões grandes |
| Foto com 8 bits (E1) | quase uma por pixel | o ruído do sensor torna vizinhos diferentes |
| Foto com poucos bits | intermediário | a quantização junta tons vizinhos |

### 9.4 Entropia e Huffman

Seja uma fonte que emite o símbolo $s$ com probabilidade $p_s$. A **entropia** é o menor número médio de bits por símbolo que um código sem perdas pode atingir [3]:

$$
H = -\sum_s p_s \log_2 p_s
$$

O **código de Huffman** [4] constrói, a partir das frequências, um código de prefixo de comprimento médio $\bar L$ mínimo entre todos os códigos de prefixo símbolo a símbolo, com

$$
H \ \le\ \bar L \ <\ H + 1
$$

A construção junta repetidamente os dois nós de menor peso numa árvore. A profundidade de cada folha é o tamanho $l_s$ do código do símbolo, e os tamanhos satisfazem a **desigualdade de Kraft**:

$$
\sum_s 2^{-l_s} \le 1
$$

O GI usa **duas tabelas**, uma para os comprimentos $\ell_k$ e outra para os valores $v_k$, porque as duas distribuições são muito diferentes: numa máscara, os valores são só 0 e 1, enquanto os comprimentos variam de 1 a 255.

### 9.5 Código canônico

O pacote não leva a árvore, só o tamanho $l_s$ de cada símbolo usado. Os códigos são refeitos pela regra canônica [5]: ordenando os símbolos por $(l_s, s)$,

$$
\text{código}_1 = 0, \qquad
\text{código}_{i+1} = (\text{código}_i + 1) \ll (l_{i+1} - l_i)
$$

O decodificador aplica a mesma regra e obtém os mesmos códigos. Cada símbolo custa 2 bytes no cabeçalho (símbolo, tamanho).

### 9.6 Tamanho exato do pacote

O total de bits do fluxo é a soma, sobre os símbolos, de frequência × tamanho do código:

$$
B = \sum_s f_s\, l_s
$$

Na árvore de Huffman, cada folha contribui com $f_s$ a cada nó interno no caminho até a raiz. Logo $B$ é a **soma dos pesos de todas as junções** feitas na construção, e não depende de como os empates são resolvidos. É assim que `compressed_size()` calcula o tamanho exato sem gerar o fluxo:

$$
\text{bytes} = 12 + (2 + 2k_c) + (2 + 2k_v) + \left\lceil \frac{B_c + B_v}{8} \right\rceil
$$

com $k_c$ e $k_v$ símbolos distintos nas tabelas de comprimentos e de valores. No contêiner GC, soma-se isso para os 3 planos, mais 4 bytes de tamanho por plano, 4 de prefixo e 4 de rodapé.

### 9.7 Por que a E2 comprime tanto

Na E2, a imagem tem dois valores e poucas transições. As corridas são longas e o RLE reduz a máscara a algumas centenas ou poucos milhares de corridas. Como o valor alterna sempre entre 0 e 1, a tabela de valores tem 2 símbolos de 1 bit, e quase todo o fluxo é dos comprimentos, que o Huffman comprime pela repetição de corridas de 255 no fundo. No dataset, a E2 ficou em cerca de 0,9 KB, contra cerca de 109 KB da E1 sem perdas, com a mesma acurácia: a máscara é idêntica.

### 9.8 Comparação com o JPEG

O JPEG [6] divide a imagem em blocos 8×8, aplica a transformada discreta do cosseno (DCT), quantiza mais forte as frequências altas e guarda a cor ($C_b$, $C_r$) com metade da resolução. Em fotografia ele é muito mais eficiente que o RLE: no dataset, a qualidade 10 ficou em cerca de 4,4 KB. Mas as perdas caem justamente nas bordas da peça (alta frequência) e na cor (subamostrada), que são o que a segmentação por cor e os descritores de forma usam. Por isso o JPEG nunca alcançou a acurácia da E1 sem perdas.

## 10. Referências

1. GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 4. ed. Pearson, 2018. Cap. 8 (compressão de imagens).
2. GOLOMB, S. W. Run-length encodings. *IEEE Transactions on Information Theory*, v. 12, n. 3, p. 399–401, 1966.
3. SHANNON, C. E. A mathematical theory of communication. *Bell System Technical Journal*, v. 27, n. 3, p. 379–423, 1948.
4. HUFFMAN, D. A. A method for the construction of minimum-redundancy codes. *Proceedings of the IRE*, v. 40, n. 9, p. 1098–1101, 1952.
5. SCHWARTZ, E. S.; KALLICK, B. Generating a canonical prefix encoding. *Communications of the ACM*, v. 7, n. 3, p. 166–169, 1964.
6. WALLACE, G. K. The JPEG still picture compression standard. *IEEE Transactions on Consumer Electronics*, v. 38, n. 1, p. xviii–xxxiv, 1992.

