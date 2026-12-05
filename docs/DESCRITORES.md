# Representação e descrição: fundamentos matemáticos

Depois da segmentação, o servidor separa cada peça da máscara e a resume num vetor de **15 números**: 8 invariantes de momentos, 5 descritores de forma e 2 de tamanho. Isso acontece em `src/server/image_process.py` (`components()`, `descriptors()`) e `src/server/moments.py`, igual na E1 e na E2.

A teoria dos momentos (Hu e Flusser) está detalhada em [Momentos invariantes](readme_moments.md). Este documento cobre o resto: componentes conexos, contornos e descritores de forma.

## Sumário

1. [Componentes conexos](#1-componentes-conexos)
2. [Contornos e hierarquia](#2-contornos-e-hierarquia)
3. [Descritores de tamanho](#3-descritores-de-tamanho)
4. [Número de Euler](#4-número-de-euler)
5. [Compacidade](#5-compacidade)
6. [Excentricidade](#6-excentricidade)
7. [Alongamento](#7-alongamento)
8. [Solidez](#8-solidez)
9. [Invariantes de momentos](#9-invariantes-de-momentos)
10. [O vetor de características](#10-o-vetor-de-características)
11. [Referências](#11-referências)

---

## 1. Componentes conexos

### 1.1 Vizinhança e conexidade

Dois pixels de peça $p$ e $q$ são **8-vizinhos** se $\max(\lvert x_p - x_q \rvert, \lvert y_p - y_q \rvert) = 1$, ou seja, se encostam por um lado ou por um canto. Um **componente conexo** é um conjunto maximal de pixels de peça ligados por caminhos de 8-vizinhos [1]. Cada componente é candidato a uma peça.

### 1.2 Rotulação

`components()` usa `cv2.connectedComponentsWithStats(mask, connectivity=8)`, que dá um rótulo a cada componente. O algoritmo clássico é o de duas passadas [2]:

1. **Primeira passada:** percorre a imagem; cada pixel de peça recebe o rótulo de um vizinho já visitado ou um rótulo novo. Quando dois rótulos se encontram, registra a equivalência.
2. **Resolução:** une as equivalências (estrutura *union-find*).
3. **Segunda passada:** troca cada rótulo pelo representante da sua classe.

O custo é linear no número de pixels. A mesma chamada devolve, por componente, a caixa envolvente $(x, y, w, h)$, a área e o centroide.

### 1.3 Filtros

| Filtro | Regra | Motivo |
| --- | --- | --- |
| Área mínima | descarta se área $<$ `MIN_AREA` (80 px) | ruído que sobreviveu à abertura |
| Borda | marca como cortada se $x \le m$, $y \le m$, $x + w \ge W - m$ ou $y + h \ge H - m$, com $m$ = `BORDER_MARGIN` (3 px) | silhueta incompleta: os descritores estariam errados |
| Recorte | máscara da peça na caixa, com `CROP_PAD` (4 px) de margem | o contorno não encosta na borda do recorte |

Peças cortadas aparecem na tela, mas não são classificadas.

---

## 2. Contornos e hierarquia

`descriptors()` extrai os contornos do recorte com `cv2.findContours(..., RETR_CCOMP, CHAIN_APPROX_NONE)`, que implementa o **seguimento de borda** de Suzuki e Abe [3]. O algoritmo percorre a imagem e, ao achar um pixel de borda, segue a fronteira de vizinho em vizinho até voltar ao início, anotando se ela é **externa** (separa a peça do fundo de fora) ou de **furo** (separa a peça de um buraco dentro dela).

- `RETR_CCOMP` organiza os contornos em dois níveis: contornos externos e, como filhos, os furos de cada um.
- `CHAIN_APPROX_NONE` guarda todos os pontos da fronteira, sem simplificar segmentos retos. Isso é necessário para o perímetro (seção 3).
- O contorno externo usado é o de **maior área** entre os de nível superior.

---

## 3. Descritores de tamanho

**Área.** O número de pixels da peça, que é o momento $m_{00}$ da máscara binária:

$$
A = \sum_{x, y} M(x, y)
$$

**Perímetro.** O comprimento do contorno externo $(\mathbf{p}_0, \dots, \mathbf{p}_{n-1})$, fechado (`cv2.arcLength(contour, True)`):

$$
P = \sum_{k=0}^{n-1} \lVert \mathbf{p}_{k+1} - \mathbf{p}_k \rVert, \qquad \mathbf{p}_n = \mathbf{p}_0
$$

Como os pontos são 8-vizinhos, cada passo vale 1 (horizontal ou vertical) ou $\sqrt 2$ (diagonal).

Área e perímetro **não** são invariantes à escala: dependem da distância da câmera. Funcionam aqui porque a altura é fixa (30 cm). O treino pode deixá-los de fora com `--features hu shape`.

---

## 4. Número de Euler

Para uma figura binária, o número de Euler é

$$
E = C - H
$$

em que $C$ é o número de componentes conexos e $H$ o número de furos [1]. Cada recorte tem uma peça só ($C = 1$), então

$$
E = 1 - H
$$

O código conta como furo cada contorno filho do contorno externo com área $\ge$ `MIN_HOLE_AREA` (8 px), para ignorar furinhos de ruído. Uma arruela dá $E = 0$; as outras peças, vistas de cima, $E = 1$.

$E$ é um invariante **topológico**: não muda com translação, rotação, escala nem deformações contínuas, só com o surgimento ou o fechamento de furos. Por isso um fechamento morfológico grande, que fecha o furo da arruela, muda $E$.

---

## 5. Compacidade

$$
\kappa = \frac{P^2}{4\pi A}
$$

Pela **desigualdade isoperimétrica**, entre todas as figuras planas de mesmo perímetro o círculo é a de maior área: $4\pi A \le P^2$, com igualdade só no círculo. Logo $\kappa \ge 1$, vale 1 no círculo e cresce em formas alongadas ou recortadas [1, 4].

| Forma | $\kappa$ |
| --- | --- |
| círculo | 1 |
| quadrado | $16 / 4\pi \approx 1{,}27$ |
| retângulo $10:1$ | $\approx 3{,}85$ |

$\kappa$ é invariante à translação, à rotação e à escala ($P^2$ e $A$ crescem com $s^2$). Em formas pequenas, a discretização do perímetro em passos de 1 e $\sqrt 2$ desvia um pouco o valor; a comparação entre peças continua válida porque todas passam pela mesma conta.

---

## 6. Excentricidade

Os momentos centrais de ordem 2 da máscara formam a matriz de covariância (detalhes em [Momentos invariantes, seção 5.5](readme_moments.md#55-momentos-de-segunda-ordem-a-matriz-de-covariância)):

$$
\Sigma = \frac{1}{\mu_{00}}
\begin{bmatrix}
\mu_{20} & \mu_{11} \\
\mu_{11} & \mu_{02}
\end{bmatrix},
\qquad \lambda_1 \ge \lambda_2 \ \text{autovalores}
$$

$\lambda_1$ e $\lambda_2$ são as variâncias ao longo dos eixos principais da peça, os eixos da **elipse equivalente** (a elipse com os mesmos momentos de ordem 2). A excentricidade dessa elipse é

$$
e = \sqrt{1 - \frac{\lambda_2}{\lambda_1}}
$$

Vale 0 num disco ou num quadrado e se aproxima de 1 numa barra. O código usa `np.linalg.eigvalsh`, próprio para matrizes simétricas. $e$ é invariante à translação, à rotação e à escala.

---

## 7. Alongamento

$$
\text{alongamento} = \frac{\max(w_r, h_r)}{\min(w_r, h_r)}
$$

em que $w_r \times h_r$ é o **retângulo de área mínima** que contém o contorno (`cv2.minAreaRect`). Freeman e Shapira [5] mostraram que esse retângulo tem sempre um lado colinear com uma aresta do fecho convexo. Basta, então, testar uma orientação por aresta do fecho, o que o método dos *rotating calipers* faz em tempo linear [6].

A diferença para a excentricidade: a excentricidade olha a distribuição de **massa** (momentos), e o alongamento olha a **caixa** que envolve a peça. Uma peça em L tem excentricidade moderada e alongamento perto de 1; um parafuso tem os dois altos.

---

## 8. Solidez

$$
\text{solidez} = \frac{A_{\text{contorno}}}{A_{\text{fecho convexo}}}
$$

O **fecho convexo** é o menor polígono convexo que contém a peça (`cv2.convexHull`, algoritmo de Sklansky [7]). As duas áreas são de polígonos, calculadas pela fórmula do laço (*shoelace*), que vem do teorema de Green:

$$
A = \frac{1}{2} \left\lvert \sum_{k=0}^{n-1} \big( x_k\, y_{k+1} - x_{k+1}\, y_k \big) \right\rvert
$$

A solidez vale 1 numa forma convexa (disco, retângulo) e diminui com reentrâncias: a rosca de um parafuso, o vão interno de um joelho, os entalhes de uma placa. É invariante à translação, à rotação e à escala [4].

---

## 9. Invariantes de momentos

$I_1, \dots, I_7$ de Hu [8] e $I_8$ de Flusser [9], calculados por `moments.py` a partir dos momentos normalizados $\nu_{pq}$ da máscara e comprimidos por

$$
h' = -\operatorname{sign}(h)\, \log_{10}\!\big(\lvert h \rvert + 10^{-30}\big)
$$

Toda a dedução (momentos brutos, centrais, normalizados, momentos complexos, reflexão e independência) está em [Momentos invariantes](readme_moments.md).

---

## 10. O vetor de características

| Grupo (`--features`) | Descritores | Translação | Rotação | Escala |
| --- | --- | --- | --- | --- |
| `hu` | $I_1, \dots, I_8$ (log) | ✓ | ✓ ($I_7, I_8$ trocam de sinal no espelhamento) | ✓ |
| `shape` | Euler, compacidade, excentricidade, alongamento, solidez | ✓ | ✓ | ✓ |
| `size` | área, perímetro | ✓ | ✓ | ✗ |

Os 15 valores vão para `features.csv` e, antes do classificador, são padronizados (z-score); ver [Classificação](CLASSIFICACAO.md).

---

## 11. Referências

1. GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 4. ed. Pearson, 2018. Cap. 2 (conectividade) e cap. 11 (representação e descrição: número de Euler, descritores de região).
2. ROSENFELD, A.; PFALTZ, J. L. Sequential operations in digital picture processing. *Journal of the ACM*, v. 13, n. 4, p. 471–494, 1966.
3. SUZUKI, S.; ABE, K. Topological structural analysis of digitized binary images by border following. *Computer Vision, Graphics, and Image Processing*, v. 30, n. 1, p. 32–46, 1985.
4. COSTA, L. F.; CESAR JR., R. M. *Shape Analysis and Classification: Theory and Practice*. CRC Press, 2001.
5. FREEMAN, H.; SHAPIRA, R. Determining the minimum-area encasing rectangle for an arbitrary closed curve. *Communications of the ACM*, v. 18, n. 7, p. 409–413, 1975.
6. TOUSSAINT, G. T. Solving geometric problems with the rotating calipers. In: *Proceedings of IEEE MELECON '83*, Atenas, 1983.
7. SKLANSKY, J. Finding the convex hull of a simple polygon. *Pattern Recognition Letters*, v. 1, n. 2, p. 79–83, 1982.
8. HU, M.-K. Visual pattern recognition by moment invariants. *IRE Transactions on Information Theory*, v. 8, n. 2, p. 179–187, 1962.
9. FLUSSER, J. On the independence of rotation moment invariants. *Pattern Recognition*, v. 33, n. 9, p. 1405–1410, 2000.
