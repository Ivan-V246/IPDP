# Segmentação: fundamentos matemáticos

A segmentação transforma a região de interesse (ROI) numa máscara binária $M(x, y) \in \{0, 1\}$, em que 1 é peça e 0 é fundo. Ela é a mesma na placa (`src/edger/inspect_objectos/image_process.h`) e no servidor (`src/server/image_process.py`): todas as contas são inteiras, com as mesmas bordas e o mesmo desempate, e as duas máscaras são idênticas.

Este documento explica a matemática de cada etapa. Para o uso no dia a dia, veja o [Guia de uso](GUIA_DE_USO.md); para a escolha da cor do fundo, [Segmentação por cor](SEGMENTACAO_POR_COR.md).

## Sumário

1. [Visão geral](#1-visão-geral)
2. [Representação da cor](#2-representação-da-cor)
3. [Imagem de entrada do limiar](#3-imagem-de-entrada-do-limiar)
4. [Suavização: gaussiano binomial](#4-suavização-gaussiano-binomial)
5. [Limiarização de Otsu](#5-limiarização-de-otsu)
6. [Morfologia matemática](#6-morfologia-matemática)
7. [Empacotamento da máscara](#7-empacotamento-da-máscara)
8. [Por que tudo é inteiro](#8-por-que-tudo-é-inteiro)
9. [Referências](#9-referências)

---

## 1. Visão geral

$$
f \xrightarrow{\ \text{entrada}\ } g \xrightarrow{\ \text{gaussiano}\ } \tilde g \xrightarrow{\ \text{Otsu}\ } M_0 \xrightarrow{\ \text{abertura}\ } M_1 \xrightarrow{\ \text{fechamento}\ } M
$$

| Etapa | Função (placa / servidor) | Parâmetro |
| --- | --- | --- |
| Entrada do limiar | `threshold_otsu()` / `segment()` | modo `luma` ou `color` |
| Gaussiano | `gaussian_blur()` | `GAUSS_K` |
| Otsu | `otsu()` | — |
| Abertura | `erode()` + `dilate()` | `OPEN_K` |
| Fechamento | `dilate()` + `erode()` | `CLOSE_K` |

---

## 2. Representação da cor

### 2.1 RGB565

A câmera entrega cada pixel em 16 bits, com o byte alto primeiro:

$$
\underbrace{R_4 R_3 R_2 R_1 R_0\, G_5 G_4 G_3}_{\text{byte alto } h}\ \underbrace{G_2 G_1 G_0\, B_4 B_3 B_2 B_1 B_0}_{\text{byte baixo } l}
$$

A expansão para 8 bits por canal (`rgb_at()` / `rgb565_to_bgr()`) desloca cada campo para os bits mais altos e deixa os mais baixos em zero:

$$
R = h \,\&\, \texttt{0xF8}, \qquad
G = \big((h \,\&\, \texttt{0x07}) \ll 5\big) \,|\, \big((l \,\&\, \texttt{0xE0}) \gg 3\big), \qquad
B = (l \,\&\, \texttt{0x1F}) \ll 3
$$

Consequência: R e B só assumem 32 valores (múltiplos de 8) e G só 64 (múltiplos de 4). Isso explica por que, na E1, quantizar para 6, 7 ou 8 bits produz exatamente o mesmo pacote (ver [Compressão](COMPRESSAO.md#9-fundamentos-matemáticos)).

### 2.2 YCbCr (ITU-R BT.601, faixa cheia)

A transformação é linear:

$$
\begin{bmatrix} Y \\ C_b \\ C_r \end{bmatrix} =
\begin{bmatrix}
0{,}299 & 0{,}587 & 0{,}114 \\
-0{,}1687 & -0{,}3313 & 0{,}5 \\
0{,}5 & -0{,}4187 & -0{,}0813
\end{bmatrix}
\begin{bmatrix} R \\ G \\ B \end{bmatrix}
+
\begin{bmatrix} 0 \\ 128 \\ 128 \end{bmatrix}
$$

- $Y$ é a luminância. Os pesos seguem a sensibilidade do olho: máxima no verde, mínima no azul.
- $C_b = 0{,}564\,(B - Y) + 128$ e $C_r = 0{,}713\,(R - Y) + 128$ são diferenças de cor. Em qualquer cinza ($R = G = B$), $C_b = C_r = 128$.

Na implementação, cada coeficiente é multiplicado por 256 e arredondado. Os pesos de $Y$ somam 256 e os de $C_b$ e $C_r$ somam 0, então o branco dá $Y = 255$ e todo cinza dá $C_b = C_r = 128$ exatos:

$$
Y = (77R + 150G + 29B + 128) \gg 8
$$

$$
C_b = \big((-43R - 85G + 128B + 128) \gg 8\big) + 128, \qquad
C_r = \big((128R - 107G - 21B + 128) \gg 8\big) + 128
$$

O $+128$ antes do deslocamento arredonda ao inteiro mais próximo, já que $x \gg 8 = \lfloor x / 256 \rfloor$. O deslocamento de um número negativo também arredonda para baixo, em C++ e em NumPy, então placa e servidor dão o mesmo resultado.

**Por que não HSV.** O HSV exige máximo, mínimo, divisões e ramificações por pixel, e o matiz não é definido para cinzas ($S = 0$), justamente a cor do metal. No YCbCr, os cinzas são um ponto bem definido ($C_b = C_r = 128$) e a conta é linear.

---

## 3. Imagem de entrada do limiar

A imagem $g$ que vai para o limiar é escolhida de forma que a peça seja **clara**:

| Modo | $g(x, y)$ | Peça |
| --- | --- | --- |
| `color` | distância à cor do fundo, $d(x, y)$ | $g$ alto |
| `luma`, com fundo capturado | $\lvert Y(x, y) - B(x, y) \rvert$ | $g$ alto |
| `luma`, sem fundo | $Y(x, y)$ | $g$ alto se `OBJ_CLARO`, baixo se não |

### 3.1 Subtração de fundo

O fundo é a média arredondada de $N$ quadros da bandeja vazia (`N_BACKGROUNDS` = 8):

$$
B(x, y) = \left\lfloor \frac{\sum_{k=1}^{N} Y_k(x, y) + N/2}{N} \right\rfloor
$$

Se cada quadro tem ruído independente de variância $\sigma^2$, a média tem variância $\sigma^2 / N$: o fundo fica $\sqrt{8} \approx 2{,}8$ vezes menos ruidoso que um quadro. A diferença absoluta $\lvert Y - B \rvert$ é grande onde há algo que não estava na bandeja vazia, seja mais claro ou mais escuro, e compensa a iluminação desigual, porque $B$ guarda um valor por pixel.

### 3.2 Distância à cor do fundo

Com a cor do fundo $(Y^f, C_b^f, C_r^f)$:

$$
d(x, y) = \min\!\left(255,\ \left\lfloor \frac{w_c \big(\lvert C_b - C_b^f \rvert + \lvert C_r - C_r^f \rvert\big) + w_y \lvert Y - Y^f \rvert}{4} \right\rfloor\right)
$$

com $w_c$ = `CHROMA_W` = 4 e $w_y$ = `LUMA_W` = 1. É uma distância $L_1$ ponderada: a diferença de cor pesa 1 e a de brilho pesa $1/4$.

- Uma **sombra** sobre o fundo reduz $R$, $G$ e $B$ na mesma proporção $\alpha$. Pela linearidade, $Y \to \alpha Y$ e $C_{b,r} - 128 \to \alpha\,(C_{b,r} - 128)$: o brilho muda muito, e a cor se aproxima de 128 só na proporção da saturação do fundo. Com peso baixo no brilho, a sombra fica com $d$ pequeno.
- Uma **peça neutra** (metal, preto, branco) tem $C_b = C_r = 128$ e fica longe de um fundo saturado no plano $C_b C_r$.

A norma $L_1$ é usada no lugar da euclidiana porque não precisa de raiz quadrada, e a ordem dos pixels por distância é parecida. A técnica é a mesma do *chroma key* [5]. Exemplos numéricos e limitações estão em [Segmentação por cor](SEGMENTACAO_POR_COR.md).

---

## 4. Suavização: gaussiano binomial

### 4.1 O núcleo

O gaussiano contínuo é $G_\sigma(x) \propto e^{-x^2 / 2\sigma^2}$. A versão discreta e inteira usada aqui são os **coeficientes binomiais**, a linha $K-1$ do triângulo de Pascal (`binomial_kernel()`):

$$
c_i = \binom{K-1}{i}, \quad i = 0, \dots, K-1
\qquad
\begin{aligned}
K = 3 &: \ 1\ 2\ 1 \\
K = 5 &: \ 1\ 4\ 6\ 4\ 1
\end{aligned}
$$

Pelo teorema de De Moivre–Laplace, a distribuição binomial $\mathrm{Bin}(K-1, 1/2)$ tende a uma gaussiana de variância

$$
\sigma^2 = \frac{K - 1}{4}
\qquad\Rightarrow\qquad
\sigma_{K=3} \approx 0{,}71,\ \ \sigma_{K=5} = 1,\ \ \sigma_{K=7} \approx 1{,}22,\ \ \sigma_{K=9} \approx 1{,}41 \text{ pixel}
$$

Os coeficientes somam $2^{K-1}$, então a normalização é uma potência de 2 e vira deslocamento de bits [3].

### 4.2 Separabilidade

O núcleo 2D é o produto externo do 1D, $k(i, j) = c_i\, c_j$, então a convolução 2D equivale a duas 1D:

$$
\tilde g(x, y) = \left\lfloor \frac{\displaystyle\sum_{i} c_i \sum_{j} c_j\, g(x + j - r,\ y + i - r) + 2^{\,2(K-1)-1}}{4^{\,K-1}} \right\rfloor,
\qquad r = \lfloor K/2 \rfloor
$$

- A passada horizontal guarda a soma inteira, de no máximo $255 \cdot 2^{K-1} \le 65\,280$ para $K \le 9$: cabe em 16 bits (`blur_buf`).
- A passada vertical termina a soma, e uma única divisão com arredondamento (o termo $2^{2(K-1)-1}$ é meio divisor) dá o resultado.
- Custo por pixel: $2K$ multiplicações em vez de $K^2$.

### 4.3 Borda

Fora da imagem, os pixels são refletidos sem repetir o da borda (*reflect-101*, `reflex()` / `np.pad(mode="reflect")`):

$$
\text{reflex}(x) =
\begin{cases}
-x, & x < 0 \\
2(W - 1) - x, & x \ge W \\
x, & \text{caso contrário}
\end{cases}
$$

Essa reflexão não cria degrau artificial na borda e é a mesma do `BORDER_REFLECT_101` do OpenCV.

---

## 5. Limiarização de Otsu

### 5.1 Formulação

Seja $h(t)$ o histograma de $\tilde g$, com $n$ pixels, e $p_t = h(t)/n$. Um limiar $t$ divide os pixels em duas classes, $C_0 = \{\tilde g \le t\}$ e $C_1 = \{\tilde g > t\}$:

$$
\omega_0(t) = \sum_{i=0}^{t} p_i, \qquad \omega_1(t) = 1 - \omega_0(t)
$$

$$
\mu_0(t) = \frac{1}{\omega_0} \sum_{i=0}^{t} i\, p_i, \qquad
\mu_1(t) = \frac{1}{\omega_1} \sum_{i=t+1}^{255} i\, p_i
$$

A variância total $\sigma_T^2$ não depende de $t$ e se decompõe em variância dentro das classes e entre as classes:

$$
\sigma_T^2 = \underbrace{\omega_0 \sigma_0^2 + \omega_1 \sigma_1^2}_{\sigma_W^2(t)} + \underbrace{\omega_0 \omega_1 (\mu_0 - \mu_1)^2}_{\sigma_B^2(t)}
$$

Logo, **maximizar a variância entre classes é o mesmo que minimizar a variância dentro das classes** [6]:

$$
t^{\star} = \arg\max_t\ \sigma_B^2(t) = \arg\max_t\ \omega_0(t)\, \omega_1(t)\, \big(\mu_0(t) - \mu_1(t)\big)^2
$$

### 5.2 Implementação

O código usa contagens em vez de probabilidades ($w_b = n\,\omega_0$, $w_f = n\,\omega_1$), o que multiplica $\sigma_B^2$ por $n^2$ e não muda o $\arg\max$:

$$
\texttt{between}(t) = w_b\, w_f\, (m_b - m_f)^2
$$

As somas acumuladas $w_b$ e $\sum i\, h(i)$ são atualizadas a cada $t$, então o limiar sai em uma passada pela imagem (o histograma) e uma pelo histograma: $O(n + 256)$.

- **Desempate:** só troca o limiar se `between > best` (estritamente maior), ou seja, fica com o **primeiro** $t$ de valor máximo. Placa e servidor percorrem $t$ na mesma ordem.
- **Máscara:** $M_0 = [\tilde g > t^{\star}]$ quando a peça é clara, e $[\tilde g \le t^{\star}]$ quando é escura.

O Otsu funciona bem quando o histograma é **bimodal** (fundo e peça). Com o fundo vazio, ele ainda escolhe um limiar, que separa ruído; por isso as regiões pequenas são filtradas depois por `MIN_AREA` (ver [Descritores](DESCRITORES.md)).

---

## 6. Morfologia matemática

### 6.1 Erosão e dilatação

Para um conjunto $A$ (os pixels da máscara) e um elemento estruturante $S$ (aqui, um quadrado $K \times K$ centrado):

$$
A \ominus S = \{\, z \mid S_z \subseteq A \,\}
\qquad\qquad
A \oplus S = \{\, z \mid \hat S_z \cap A \neq \varnothing \,\}
$$

em que $S_z$ é $S$ transladado para $z$ e $\hat S$ é sua reflexão (igual a $S$, por ser simétrico). Numa imagem binária, isso é o **mínimo** e o **máximo** na janela:

$$
(M \ominus S)(x, y) = \min_{(i,j) \in S} M(x+i,\ y+j),
\qquad
(M \oplus S)(x, y) = \max_{(i,j) \in S} M(x+i,\ y+j)
$$

### 6.2 Separabilidade do quadrado

O quadrado é a soma de Minkowski de um segmento horizontal e um vertical, $S = S_h \oplus S_v$. Pela associatividade da dilatação e pela regra da cadeia da erosão:

$$
A \oplus S = (A \oplus S_h) \oplus S_v, \qquad A \ominus S = (A \ominus S_h) \ominus S_v
$$

Por isso `morph_1d()` / `_morph_pass()` faz uma passada horizontal e outra vertical: $2K$ comparações por pixel em vez de $K^2$. **Fora da imagem**, o vizinho é ignorado: na erosão ele conta como 1 e na dilatação como 0 (o elemento neutro de cada operação).

### 6.3 Abertura e fechamento

$$
A \circ S = (A \ominus S) \oplus S \qquad\qquad A \bullet S = (A \oplus S) \ominus S
$$

| Operação | Propriedades | Efeito na máscara |
| --- | --- | --- |
| Abertura (`OPEN_K`) | $A \circ S \subseteq A$ (antiextensiva), idempotente | Remove pontos e pontes menores que $S$; o que sobra é a união das cópias de $S$ que cabem em $A$ |
| Fechamento (`CLOSE_K`) | $A \subseteq A \bullet S$ (extensiva), idempotente | Fecha falhas, rachaduras e furos menores que $S$ |

A ordem abertura → fechamento remove primeiro o ruído do fundo e depois fecha as falhas da peça. **Cuidado:** um fechamento grande também fecha furos de verdade, como o da arruela, e muda o número de Euler.

---

## 7. Empacotamento da máscara

Na E2 com `fmt=bits`, a máscara é empacotada com 8 pixels por byte, o primeiro pixel no bit mais significativo (`pack_bits()`):

$$
\text{byte}_k = \sum_{j=0}^{7} M_{8k + j} \cdot 2^{\,7 - j}
\qquad\Rightarrow\qquad
\lceil N / 8 \rceil \text{ bytes}
$$

É a representação sem compressão de referência da E2 (`X-Raw-Bytes`).

---

## 8. Por que tudo é inteiro

A E2 só é comparável à E1 se a máscara feita na placa for a mesma que o servidor faria. Com ponto flutuante, uma diferença de arredondamento muda o histograma, o histograma muda o limiar de Otsu e o limiar muda centenas de pixels da máscara. Por isso:

- todas as contas são inteiras e com o mesmo arredondamento ($+\,$meio divisor antes da divisão);
- as bordas usam a mesma regra (reflect-101 no gaussiano, vizinho ignorado na morfologia);
- o Otsu desempata do mesmo jeito.

Durante o desenvolvimento, as funções da placa foram compiladas no PC e comparadas com as do Python: as máscaras deram idênticas pixel a pixel em todos os casos testados. A rota `/paridade` permite repetir a comparação com a placa real, porque devolve a imagem e a máscara do mesmo quadro (`ESP32().parity()`).

---

## 9. Referências

1. ITU-R. *Recommendation BT.601-7: Studio encoding parameters of digital television for standard 4:3 and wide-screen 16:9 aspect ratios*. Genebra: ITU, 2011.
2. GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 4. ed. Pearson, 2018. Cap. 3 (filtragem espacial), 6 (cor), 9 (morfologia) e 10 (segmentação).
3. HADDAD, R. A.; AKANSU, A. N. A class of fast Gaussian binomial filters for speech and image processing. *IEEE Transactions on Signal Processing*, v. 39, n. 3, p. 723–727, 1991.
4. PICCARDI, M. Background subtraction techniques: a review. In: *IEEE International Conference on Systems, Man and Cybernetics*, v. 4, p. 3099–3104, 2004.
5. SMITH, A. R.; BLINN, J. F. Blue screen matting. In: *Proceedings of SIGGRAPH '96*, p. 259–268, 1996.
6. OTSU, N. A threshold selection method from gray-level histograms. *IEEE Transactions on Systems, Man, and Cybernetics*, v. 9, n. 1, p. 62–66, 1979.
7. SERRA, J. *Image Analysis and Mathematical Morphology*. Academic Press, 1982.