# Classificação e avaliação: fundamentos matemáticos

O vetor de 15 descritores de cada peça ([Descritores](DESCRITORES.md)) vai para um classificador. O principal é o **k-means usado como classificador** (`src/server/k_means.py`); k-NN e SVM entram para comparação. O treino e a avaliação estão em `src/server/training_pipeline.py`.

A teoria do k-means (algoritmo de Lloyd, k-means++ e regiões de Voronoi) está em [K-means](readme_kmeans.md). Este documento cobre a padronização, o k-NN, o SVM, a validação e as métricas.

## Sumário

1. [Padronização (z-score)](#1-padronização-z-score)
2. [k-means como classificador](#2-k-means-como-classificador)
3. [k vizinhos mais próximos (k-NN)](#3-k-vizinhos-mais-próximos-k-nn)
4. [Máquina de vetores de suporte (SVM)](#4-máquina-de-vetores-de-suporte-svm)
5. [Divisão por peça física e validação cruzada](#5-divisão-por-peça-física-e-validação-cruzada)
6. [Métricas](#6-métricas)
7. [Avaliação offline da compressão](#7-avaliação-offline-da-compressão)
8. [Referências](#8-referências)

---

## 1. Padronização (z-score)

Os descritores têm escalas muito diferentes: a área vai a milhares de pixels, a solidez fica entre 0 e 1. Os três classificadores usam distâncias ou produtos internos, então sem padronização a área dominaria. Para cada descritor $j$:

$$
z_j = \frac{x_j - \bar x_j}{s_j}
$$

com média $\bar x_j$ e desvio padrão $s_j$ calculados **só nos dados de treino** e reaplicados no teste. O `StandardScaler` fica dentro de um `Pipeline` do scikit-learn [7], então essa regra vale também dentro de cada dobra da validação cruzada: nenhuma estatística do conjunto de validação vaza para o treino.

---

## 2. k-means como classificador

O k-means agrupa sem olhar os rótulos. `KMeansClassifier` o transforma em classificador:

1. **Agrupar** os vetores de treino em $k$ grupos com o `KMeans` do scikit-learn: algoritmo de Lloyd [1], inicialização k-means++ [2], `n_init` = 10 execuções, fica a de menor inércia.
2. **Rotular** cada grupo pela classe mais frequente entre seus membros:

$$
\ell(j) = \arg\max_{c}\ \big\lvert \{\, i \in S_j : y_i = c \,\} \big\rvert
$$

  Um grupo vazio recebe a primeira classe.

3. **Prever** pelo centro mais próximo:

$$
\hat y(\mathbf x) = \ell\Big(\arg\min_j \lVert \mathbf x - \mathbf c_j \rVert\Big)
$$

$k$ é escolhido por validação cruzada entre 6, 8, 10, 15, 20, 30 e 40 (só valores $\ge$ número de classes). Com mais grupos que classes, uma classe com formas diferentes (peça de frente e de lado, joelho e seu espelho) ganha vários centros, e a fronteira de decisão vira uma união de regiões de Voronoi, linear por partes. Detalhes em [K-means](readme_kmeans.md).

---

## 3. k vizinhos mais próximos (k-NN)

Para uma amostra $\mathbf x$, sejam $N_k(\mathbf x)$ os $k$ vetores de treino mais próximos pela distância euclidiana. A classe prevista é a mais votada entre eles [3]:

$$
\hat y(\mathbf x) = \arg\max_c \sum_{i \in N_k(\mathbf x)} [\, y_i = c \,]
$$

- Não há treino propriamente dito: o modelo guarda os exemplos.
- $k$ é escolhido entre 1, 3, 5, 7 e 9. $k$ pequeno segue de perto os dados (baixa tendência, alta variância); $k$ grande suaviza a fronteira.
- **Garantia de Cover e Hart** [3]: com infinitas amostras, o erro do 1-NN fica abaixo de duas vezes o erro de Bayes (o menor erro possível para o problema).
- Cuidado com a avaliação: se fotos da **mesma peça física** estão no treino e no teste, o vizinho mais próximo é quase sempre ela mesma, e o 1-NN parece perfeito. Por isso a divisão é por peça (seção 5).

---

## 4. Máquina de vetores de suporte (SVM)

### 4.1 Margem máxima

Para duas classes $y_i \in \{-1, +1\}$, o SVM procura o hiperplano $\mathbf w^\top \mathbf x + b = 0$ que separa as classes com a **maior margem**, a distância $2 / \lVert \mathbf w \rVert$ entre os hiperplanos $\mathbf w^\top \mathbf x + b = \pm 1$. Com variáveis de folga $\xi_i$ para permitir erros (margem suave) [4]:

$$
\min_{\mathbf w,\, b,\, \boldsymbol\xi}\ \ \frac{1}{2} \lVert \mathbf w \rVert^2 + C \sum_{i=1}^{n} \xi_i
\qquad \text{sujeito a}\ \ y_i(\mathbf w^\top \mathbf x_i + b) \ge 1 - \xi_i,\ \ \xi_i \ge 0
$$

$C$ controla o compromisso: $C$ grande pune os erros de treino e estreita a margem; $C$ pequeno aceita erros e alarga a margem. O treino escolhe $C$ entre 0,1, 1, 10 e 100.

### 4.2 Forma dual e núcleo

Pelos multiplicadores de Lagrange, o problema equivale a

$$
\max_{\boldsymbol\alpha}\ \sum_i \alpha_i - \frac{1}{2} \sum_{i,j} \alpha_i \alpha_j\, y_i y_j\, K(\mathbf x_i, \mathbf x_j)
\qquad \text{sujeito a}\ \ 0 \le \alpha_i \le C,\ \ \sum_i \alpha_i y_i = 0
$$

e a decisão fica

$$
f(\mathbf x) = \operatorname{sign}\Big( \sum_i \alpha_i\, y_i\, K(\mathbf x_i, \mathbf x) + b \Big)
$$

Só os pontos com $\alpha_i > 0$, os **vetores de suporte**, contam. Os dados aparecem apenas em produtos internos, então dá para trocá-los por um **núcleo** $K$, que equivale a um produto interno num espaço de dimensão maior (o truque do núcleo). O treino testa dois:

| Núcleo | $K(\mathbf x, \mathbf x')$ | Fronteira |
| --- | --- | --- |
| linear | $\mathbf x^\top \mathbf x'$ | hiperplano |
| RBF (gaussiano) | $\exp\!\big(-\gamma \lVert \mathbf x - \mathbf x' \rVert^2\big)$ | curva, ajustável a qualquer forma |

O `SVC` usa $\gamma$ = `"scale"` $= 1 / (d \cdot \operatorname{Var}(X))$, com $d$ = 15 descritores.

### 4.3 Várias classes

O `SVC` resolve um problema de duas classes para cada par de classes (*um contra um*): com 6 classes, $\binom{6}{2} = 15$ classificadores. A classe final é a mais votada.

---

## 5. Divisão por peça física e validação cruzada

### 5.1 Por que dividir por peça

Fotos da mesma peça física são quase iguais. Se uma vai para o treino e outra para o teste, o modelo "reconhece a peça", não a classe, e a acurácia sai otimista. A divisão usa o `piece_id` como **grupo**: todas as fotos de uma peça ficam do mesmo lado.

### 5.2 Validação cruzada estratificada por grupo

`StratifiedGroupKFold` divide os dados em $n$ dobras de forma que:

1. nenhum grupo (peça) aparece em mais de uma dobra;
2. a proporção de cada classe em cada dobra fica o mais perto possível da proporção global.

| Uso | Dobras |
| --- | --- |
| Treino × teste | $n = \min(5,\ \text{menor número de peças de uma classe})$; a primeira dobra vira o teste |
| Escolha dos hiperparâmetros (no treino) | $n = \min(4,\ \text{menor número de peças de uma classe no treino})$ |

**Classes com uma peça só** não podem ficar dos dois lados. Para elas, as fotos são divididas, na ordem de captura, em 5 blocos que fazem o papel de peças (`pseudo_pieces()`). Fotos vizinhas no tempo ficam no mesmo bloco, o que reduz o vazamento, mas o resultado **dessas classes** continua otimista, e o treino avisa.

### 5.3 Busca em grade

`GridSearchCV` treina o `Pipeline` (padronização + classificador) para cada combinação de hiperparâmetros em cada dobra e escolhe a de maior **F1 macro** médio nas dobras de validação. O modelo escolhido é avaliado uma vez no teste e, no fim, retreinado com todos os dados e salvo em `models/classifier.joblib`.

---

## 6. Métricas

Para cada classe $c$, contando sobre o conjunto de teste:

| | Previsto $c$ | Previsto outra |
| --- | --- | --- |
| **Verdadeiro $c$** | $VP_c$ | $FN_c$ |
| **Verdadeiro outra** | $FP_c$ | — |

$$
\text{precisão}_c = \frac{VP_c}{VP_c + FP_c}
\qquad
\text{revocação}_c = \frac{VP_c}{VP_c + FN_c}
\qquad
F1_c = \frac{2\, \text{precisão}_c\, \text{revocação}_c}{\text{precisão}_c + \text{revocação}_c}
$$

$$
\text{acurácia} = \frac{\sum_c VP_c}{n}
\qquad\qquad
F1_{\text{macro}} = \frac{1}{\lvert \mathcal C \rvert} \sum_{c} F1_c
$$

- A **precisão** responde: quando o modelo diz "sensor", quantas vezes é sensor?
- A **revocação** responde: dos sensores, quantos o modelo achou?
- O **F1** é a média harmônica das duas: só é alto se as duas forem altas.
- O **F1 macro** dá o mesmo peso a todas as classes. Uma classe ruim derruba o F1 macro mesmo que as outras sejam ótimas, enquanto a acurácia pode esconder isso se a classe ruim for pequena.

A **matriz de confusão** (`confusion_matrix_<modelo>.png`) mostra, na linha $i$ e coluna $j$, quantas peças da classe $i$ foram classificadas como $j$. A diagonal são os acertos; fora dela, quais classes se confundem.

---

## 7. Avaliação offline da compressão

Para cada configuração de envio (E1 com 1 a 8 bits, E1 em JPEG, E2), nas fotos de teste:

1. **Bytes:** o tamanho exato que a placa enviaria (`compressed_size()`, `color_compressed_size()` ou o JPEG do OpenCV).
2. **Imagem recebida:** `quantize()` simula exatamente o que a E1 entrega depois de descomprimir; o JPEG é decodificado; a E2 usa a máscara sem perdas.
3. **Acurácia:** segmenta, descreve e classifica. **Falha de segmentação conta como erro:**

$$
\text{acurácia} = \frac{\text{acertos}}{\text{fotos de teste}}
\qquad \text{(fotos sem exatamente uma peça entram no denominador)}
$$

4. **Razão de compressão:** $C_R = \bar n_{\text{original}} / \bar n_{\text{comprimido}}$, com médias sobre as fotos (ver [Compressão](COMPRESSAO.md#9-fundamentos-matemáticos)).

O resultado é a curva bytes × acurácia (`tradeoff_curve.png`) e a tabela `compression_offline.csv`.

---

## 8. Referências

1. LLOYD, S. Least squares quantization in PCM. *IEEE Transactions on Information Theory*, v. 28, n. 2, p. 129–137, 1982.
2. ARTHUR, D.; VASSILVITSKII, S. k-means++: the advantages of careful seeding. In: *Proceedings of the 18th ACM-SIAM Symposium on Discrete Algorithms (SODA)*, p. 1027–1035, 2007.
3. COVER, T.; HART, P. Nearest neighbor pattern classification. *IEEE Transactions on Information Theory*, v. 13, n. 1, p. 21–27, 1967.
4. CORTES, C.; VAPNIK, V. Support-vector networks. *Machine Learning*, v. 20, n. 3, p. 273–297, 1995.
5. HASTIE, T.; TIBSHIRANI, R.; FRIEDMAN, J. *The Elements of Statistical Learning*. 2. ed. Springer, 2009. Cap. 7 (avaliação e validação cruzada), 12 (SVM) e 13 (k-NN e k-means).
6. GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 4. ed. Pearson, 2018. Cap. 12 (reconhecimento de padrões).
7. PEDREGOSA, F. et al. Scikit-learn: machine learning in Python. *Journal of Machine Learning Research*, v. 12, p. 2825–2830, 2011.
