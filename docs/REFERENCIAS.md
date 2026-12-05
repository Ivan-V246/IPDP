# Algoritmos e referências

Lista de todos os algoritmos de processamento de imagem e de classificação usados no projeto, onde estão no código e a referência de cada um. A matemática está nos documentos de fundamentos:

| Tema | Documento |
| --- | --- |
| Cor, suavização, Otsu, morfologia | [SEGMENTACAO.md](SEGMENTACAO.md) |
| Compressão GI e JPEG | [COMPRESSAO.md](COMPRESSAO.md#9-fundamentos-matemáticos) |
| Componentes, contornos, descritores de forma | [DESCRITORES.md](DESCRITORES.md) |
| Momentos de Hu e Flusser | [readme_moments.md](readme_moments.md) |
| k-means | [readme_kmeans.md](readme_kmeans.md) |
| Padronização, k-NN, SVM, validação, métricas | [CLASSIFICACAO.md](CLASSIFICACAO.md) |

## Algoritmos por etapa

| Etapa | Algoritmo | Onde (placa / servidor) | Ref. |
| --- | --- | --- | --- |
| Cor | Expansão RGB565 → 8 bits | `rgb_at()` / `rgb565_to_bgr()` | — |
| Cor | RGB → YCbCr (BT.601, inteiro) | `luma()`, `chroma_b()`, `chroma_r()` / `ycbcr()` | [itu2011], [gonzalez2018] |
| Segmentação | Média de fundo e subtração de fundo | `/fundo`, `threshold_otsu()` / `load_background()`, `segment()` | [piccardi2004] |
| Segmentação | Distância à cor do fundo (L1 ponderada em Cb, Cr, Y) | `color_distance()` | [smith1996] |
| Segmentação | Gaussiano binomial separável e inteiro | `gaussian_blur()` | [haddad1991], [gonzalez2018] |
| Segmentação | Borda reflect-101 | `reflex()` / `np.pad(mode="reflect")` | [gonzalez2018] |
| Segmentação | Limiar de Otsu | `otsu()` | [otsu1979] |
| Segmentação | Erosão, dilatação, abertura e fechamento (quadrado separável) | `morph_1d()`, `erode()`, `dilate()` | [serra1982], [gonzalez2018] |
| Compressão | Quantização uniforme, reconstrução no centro do intervalo | `rle_huff.cpp` / `quantize()`, `reconstruct()` | [gonzalez2018] |
| Compressão | Codificação por comprimento de corrida (RLE) | `rle_huff.cpp` / `gi_decoder.py` | [golomb1966] |
| Compressão | Entropia | — (análise) | [shannon1948] |
| Compressão | Huffman | `rle_huff.cpp` / `gi_decoder.py` | [huffman1952] |
| Compressão | Huffman canônico | `rle_huff.cpp` / `gi_decoder.py` | [schwartz1964] |
| Compressão | JPEG (comparação) | biblioteca da câmera / OpenCV | [wallace1992] |
| Descrição | Rotulação de componentes conexos (8-vizinhança) | `components()` | [rosenfeld1966] |
| Descrição | Seguimento de contorno com hierarquia | `descriptors()` (`findContours`) | [suzuki1985] |
| Descrição | Momentos brutos, centrais e normalizados | `moments()` | [hu1962], [gonzalez2018] |
| Descrição | Invariantes de Hu ($I_1$–$I_7$) | `hu_invariants_moments()` | [hu1962] |
| Descrição | Invariante de Flusser ($I_8$) | `hu_invariants_moments()` | [flusser2000] |
| Descrição | Número de Euler, compacidade, excentricidade | `descriptors()` | [gonzalez2018], [costa2001] |
| Descrição | Retângulo de área mínima (alongamento) | `descriptors()` (`minAreaRect`) | [freeman1975], [toussaint1983] |
| Descrição | Fecho convexo (solidez) | `descriptors()` (`convexHull`) | [sklansky1982] |
| Classificação | Padronização z-score | `StandardScaler` | [hastie2009] |
| Classificação | k-means (Lloyd) + k-means++ | `KMeansClassifier` | [lloyd1982], [arthur2007] |
| Classificação | k vizinhos mais próximos | `KNeighborsClassifier` | [cover1967] |
| Classificação | SVM (linear e RBF) | `SVC` | [cortes1995] |
| Avaliação | Validação cruzada estratificada por grupo, busca em grade | `StratifiedGroupKFold`, `GridSearchCV` | [hastie2009], [pedregosa2011] |

## Referências

| Chave | Referência |
| --- | --- |
| arthur2007 | ARTHUR, D.; VASSILVITSKII, S. k-means++: the advantages of careful seeding. In: *Proceedings of the 18th ACM-SIAM Symposium on Discrete Algorithms (SODA)*, p. 1027–1035, 2007. |
| cortes1995 | CORTES, C.; VAPNIK, V. Support-vector networks. *Machine Learning*, v. 20, n. 3, p. 273–297, 1995. |
| costa2001 | COSTA, L. F.; CESAR JR., R. M. *Shape Analysis and Classification: Theory and Practice*. CRC Press, 2001. |
| cover1967 | COVER, T.; HART, P. Nearest neighbor pattern classification. *IEEE Transactions on Information Theory*, v. 13, n. 1, p. 21–27, 1967. |
| flusser2000 | FLUSSER, J. On the independence of rotation moment invariants. *Pattern Recognition*, v. 33, n. 9, p. 1405–1410, 2000. |
| freeman1975 | FREEMAN, H.; SHAPIRA, R. Determining the minimum-area encasing rectangle for an arbitrary closed curve. *Communications of the ACM*, v. 18, n. 7, p. 409–413, 1975. |
| golomb1966 | GOLOMB, S. W. Run-length encodings. *IEEE Transactions on Information Theory*, v. 12, n. 3, p. 399–401, 1966. |
| gonzalez2018 | GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 4. ed. Pearson, 2018. |
| haddad1991 | HADDAD, R. A.; AKANSU, A. N. A class of fast Gaussian binomial filters for speech and image processing. *IEEE Transactions on Signal Processing*, v. 39, n. 3, p. 723–727, 1991. |
| hastie2009 | HASTIE, T.; TIBSHIRANI, R.; FRIEDMAN, J. *The Elements of Statistical Learning*. 2. ed. Springer, 2009. |
| hu1962 | HU, M.-K. Visual pattern recognition by moment invariants. *IRE Transactions on Information Theory*, v. 8, n. 2, p. 179–187, 1962. |
| huffman1952 | HUFFMAN, D. A. A method for the construction of minimum-redundancy codes. *Proceedings of the IRE*, v. 40, n. 9, p. 1098–1101, 1952. |
| itu2011 | ITU-R. *Recommendation BT.601-7: Studio encoding parameters of digital television for standard 4:3 and wide-screen 16:9 aspect ratios*. Genebra: ITU, 2011. |
| lloyd1982 | LLOYD, S. Least squares quantization in PCM. *IEEE Transactions on Information Theory*, v. 28, n. 2, p. 129–137, 1982. |
| otsu1979 | OTSU, N. A threshold selection method from gray-level histograms. *IEEE Transactions on Systems, Man, and Cybernetics*, v. 9, n. 1, p. 62–66, 1979. |
| pedregosa2011 | PEDREGOSA, F. et al. Scikit-learn: machine learning in Python. *Journal of Machine Learning Research*, v. 12, p. 2825–2830, 2011. |
| piccardi2004 | PICCARDI, M. Background subtraction techniques: a review. In: *IEEE International Conference on Systems, Man and Cybernetics*, v. 4, p. 3099–3104, 2004. |
| rosenfeld1966 | ROSENFELD, A.; PFALTZ, J. L. Sequential operations in digital picture processing. *Journal of the ACM*, v. 13, n. 4, p. 471–494, 1966. |
| schwartz1964 | SCHWARTZ, E. S.; KALLICK, B. Generating a canonical prefix encoding. *Communications of the ACM*, v. 7, n. 3, p. 166–169, 1964. |
| serra1982 | SERRA, J. *Image Analysis and Mathematical Morphology*. Academic Press, 1982. |
| shannon1948 | SHANNON, C. E. A mathematical theory of communication. *Bell System Technical Journal*, v. 27, n. 3, p. 379–423, 1948. |
| sklansky1982 | SKLANSKY, J. Finding the convex hull of a simple polygon. *Pattern Recognition Letters*, v. 1, n. 2, p. 79–83, 1982. |
| smith1996 | SMITH, A. R.; BLINN, J. F. Blue screen matting. In: *Proceedings of SIGGRAPH '96*, p. 259–268, 1996. |
| suzuki1985 | SUZUKI, S.; ABE, K. Topological structural analysis of digitized binary images by border following. *Computer Vision, Graphics, and Image Processing*, v. 30, n. 1, p. 32–46, 1985. |
| toussaint1983 | TOUSSAINT, G. T. Solving geometric problems with the rotating calipers. In: *Proceedings of IEEE MELECON '83*, Atenas, 1983. |
| wallace1992 | WALLACE, G. K. The JPEG still picture compression standard. *IEEE Transactions on Consumer Electronics*, v. 38, n. 1, p. xviii–xxxiv, 1992. |