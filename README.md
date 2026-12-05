# Inspeção de Peças com Câmera Barata

Trabalho final de **Processamento Digital de Imagens** (UFPI): uma estação de inspeção em que as peças passam por baixo de uma ESP32-CAM e um computador diz o que cada uma é, usando só métodos clássicos de PDI (segmentação, compressão, momentos invariantes e descritores de forma).

**Autores:** Gleidson Luan Sena Alves e Ivan Vitor Dias de Oliveira

---

## A ideia

A ESP32-CAM é barata, mas tem pouca memória e pouco processamento. Por isso, o trabalho é dividido entre a placa e o computador, e a pergunta do projeto é: **o que vale a pena mandar pela rede?**

| Estratégia | A ESP32 faz... | E envia... | O computador faz... |
| --- | --- | --- | --- |
| **E1 · imagem inteira** | captura e comprime | a imagem (compressão GI ou JPEG) | descomprime, segmenta, descreve e classifica |
| **E2 · só a máscara** | captura, **segmenta** e comprime | a máscara binária (compressão GI) | descomprime, descreve e classifica |

A segmentação é a mesma conta, em aritmética inteira, na placa (C++) e no servidor (Python). Assim, a única diferença entre E1 e E2 é **onde** a segmentação acontece e **o que** atravessa a rede.

## Classes

`parafuso` · `arruela` · `antena` (RF) · `sensor_ultrassonico` (HC-SR04) · `motor_passo` (28BYJ-48) · `joelho` (de cano)

## O que tem de PDI

| Tema (Gonzalez e Woods) | Implementação |
| --- | --- |
| **Segmentação** | gaussiano binomial separável, limiar de Otsu, abertura e fechamento, subtração de fundo ou **distância à cor do fundo em YCbCr** (fundo de qualquer cor) |
| **Compressão** | **GI**, escrita pelo grupo: quantização + RLE + Huffman canônico. Na E1 em cor, um pacote GI por canal (contêiner GC) |
| **Representação e descrição** | componentes conexos, 7 invariantes de Hu + I8 de Flusser, número de Euler, compacidade, excentricidade, alongamento, solidez, área e perímetro |
| **Classificação** | k-means, com treino e teste separados por peça física |

## Resultado principal

Nas 283 fotos de teste, com o k-means:

| Estratégia | Bytes por imagem | Acurácia |
| --- | --- | --- |
| E1 · GI 8 bits (sem perdas) | ~109 KB | 0,869 |
| E1 · GI 4 bits | ~46 KB | 0,763 |
| E1 · JPEG qualidade 10 | ~4,4 KB | 0,753 |
| **E2 · máscara GI** | **~0,9 KB** | **0,869** |

A E2 manda cerca de **118 vezes menos** dados que a imagem sem perdas, **com a mesma acurácia**. Uma máscara binária tem poucas corridas longas, o melhor caso para RLE + Huffman. A discussão completa está no relatório.

## Como o repositório está organizado

```
IPDP/
├── src/
│   ├── edger/inspect_objectos/   firmware da ESP32-CAM (Arduino): captura, segmentação, compressão, HTTP
│   ├── enconding/                compressão GI original (C++) e decodificador de referência (decod.py)
│   ├── server/                   Python: captura do dataset, treino e classificação
│   └── data/                     dataset (criado pela captura): fotos, metadata.csv, sessões
├── docs/                         documentação de cada módulo
├── 3d_models/                    suporte da câmera para a esteira (STL)
├── report/                       relatório (LaTeX, modelo SBC)
└── requirements.txt
```

## Começo rápido

```bash
pip install -r requirements.txt
```

1. **Placa:** crie `src/edger/inspect_objectos/keys.h` com `WIFI_SSID` e `WIFI_PASS`, grave o firmware pela Arduino IDE (placa AI Thinker ESP32-CAM, com PSRAM) e coloque o IP mostrado no Monitor Serial em `ESP32_URL`, no `src/server/config.py`.
2. **Dataset:** `python -m src.server.capture_dataset --session s1_led`
3. **Treino:** `python -m src.server.training_pipeline`
4. **Classificação ao vivo:** `python -m src.server.classification_pipeline` (tecla `1` = E1, `2` = E2)

Os comandos rodam da raiz do repositório. O passo a passo completo está no [Guia de uso](docs/GUIA_DE_USO.md).

## Documentação

| Documento | Conteúdo |
| --- | --- |
| [docs/GUIA_DE_USO.md](docs/GUIA_DE_USO.md) | Passo a passo: gravar a placa, montar o dataset, treinar e classificar |
| [docs/ARQUITETURA.md](docs/ARQUITETURA.md) | Visão geral, estratégias E1 e E2, caminho dos dados |
| [docs/SEGMENTACAO_POR_COR.md](docs/SEGMENTACAO_POR_COR.md) | Segmentação pela cor do fundo (fundo de qualquer cor) |
| [docs/FIRMWARE.md](docs/FIRMWARE.md) | Firmware da ESP32-CAM e rotas HTTP |
| [docs/COMPRESSAO.md](docs/COMPRESSAO.md) | Compressão GI (RLE + Huffman) e contêiner GC |
| [docs/SERVIDOR.md](docs/SERVIDOR.md) | Módulos Python do servidor |
| [docs/DATASET.md](docs/DATASET.md) | Protocolo de captura e formato do dataset |
| [3d_models/README.md](3d_models/README.md) | Suporte da câmera: peças, impressão e montagem |

### Fundamentos matemáticos

| Documento | Conteúdo |
| --- | --- |
| [docs/SEGMENTACAO.md](docs/SEGMENTACAO.md) | RGB565, YCbCr, subtração de fundo, distância de cor, gaussiano binomial, Otsu, morfologia |
| [docs/COMPRESSAO.md](docs/COMPRESSAO.md#9-fundamentos-matemáticos) | Quantização, RLE, entropia, Huffman canônico, tamanho exato, comparação com JPEG |
| [docs/DESCRITORES.md](docs/DESCRITORES.md) | Componentes conexos, contornos, Euler, compacidade, excentricidade, alongamento, solidez |
| [docs/readme_moments.md](docs/readme_moments.md) | Momentos invariantes de Hu e Flusser |
| [docs/readme_kmeans.md](docs/readme_kmeans.md) | K-means (Lloyd, k-means++) como classificador |
| [docs/CLASSIFICACAO.md](docs/CLASSIFICACAO.md) | Padronização, k-means como classificador, validação por peça, métricas |
| [docs/REFERENCIAS.md](docs/REFERENCIAS.md) | Todos os algoritmos com suas referências, e o BibTeX |

## Referência principal

GONZALEZ, R. C.; WOODS, R. E. *Digital Image Processing*. 3. ed. Pearson.