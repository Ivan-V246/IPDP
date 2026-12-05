// Aquisição da ROI e segmentação
//
// Dois modos de segmentação (escolhidos em tempo de execução pela rota /cor):
//   luma : [|cinza - fundo|] -> gaussiano -> Otsu -> abertura -> fechamento   (fundo preto/escuro)
//   color: distância à cor do fundo -> gaussiano -> Otsu -> abertura -> fechamento (fundo de qualquer cor)

#pragma once

#include <Arduino.h>
#include "esp_camera.h"
#include "esp_timer.h"
#include "rle_huff.h"

// Configuração da captura
// true : a câmera captura em cor (RGB565) e o modo "color" fica disponível.
// false: a câmera captura em tons de cinza, como antes (só o modo "luma").
static const bool COLOR_CAPTURE = true;

// Configuração do processamento
static const bool OBJ_CLARO = true; // modo luma sem fundo: peça mais clara que o fundo
static const int  GAUSS_K = 3; // kernel do gaussiano: 1 (desliga), 3, 5, 7 ou 9
static const int  OPEN_K = 3;  // kernel da abertura (remove ruído): 0 ou 1 desliga
static const int  CLOSE_K = 3; // kernel do fechamento (fecha falhas): 0 ou 1 desliga
static const int  N_BACKGROUNDS = 8; // quadros na média do fundo

// Segmentação por cor: distância = (CHROMA_W * (|dCb| + |dCr|) + LUMA_W * |dY|) / 4
static const int CHROMA_W = 4; // peso da diferença de cor (4 = peso 1)
static const int LUMA_W = 1;   // peso da diferença de brilho (1 = peso 1/4: sombras pesam pouco)
static const uint8_t BG_COLOR_DEFAULT[3] = {100, 45, 130}; // cor inicial do fundo (R, G, B): roxo 

// wargs de erro
static_assert(GAUSS_K >= 1 && GAUSS_K <= 9 && GAUSS_K % 2 == 1, "GAUSS_K deve ser 1, 3, 5, 7 ou 9");
static_assert(OPEN_K <= 1 || OPEN_K % 2 == 1, "OPEN_K deve ser ímpar");
static_assert(CLOSE_K <= 1 || CLOSE_K % 2 == 1, "CLOSE_K deve ser ímpar");
static_assert(CHROMA_W >= 0 && LUMA_W >= 0 && CHROMA_W + LUMA_W > 0, "pesos da distância de cor inválidos");

// Modo de segmentação
enum SegMode { SEG_LUMA = 0, SEG_COLOR = 1 };
static SegMode seg_mode = SEG_LUMA; // começa como antes; a rota /cor muda para SEG_COLOR

// Cor do fundo (R, G, B) e a mesma cor em YCbCr, calculada uma vez
static int bg_r = BG_COLOR_DEFAULT[0], bg_g = BG_COLOR_DEFAULT[1], bg_b = BG_COLOR_DEFAULT[2];
static int bg_y = 0, bg_cb = 0, bg_cr = 0;

// Estado e buffers (PSRAM, alocados uma vez)
static int W = 0, H = 0, OX = 0, OY = 0; // tamanho e origem da ROI
static size_t N = 0; // pixels da ROI
static int FW = 0, FH = 0; // tamanho do quadro inteiro da câmera
static size_t N_CAP = 0; // pixels que os buffers comportam (quadro inteiro): a ROI pode mudar em execução
static uint8_t  *rgb_buf = nullptr; // ROI em RGB565, 2 bytes por pixel (só com COLOR_CAPTURE)
static uint8_t  *gray_buf = nullptr; // ROI em cinza
static uint8_t  *tmp_buf = nullptr; // imagem suavizada / plano de cor a enviar
static uint8_t  *aux_buf = nullptr; // diferença com o fundo ou distância de cor / passo da morfologia
static uint8_t  *mask_buf = nullptr; // máscara 0/1
static uint8_t  *background_buff = nullptr; // fundo
static uint8_t  *bits_buf = nullptr; // máscara empacotada
static uint16_t *blur_buf = nullptr; // passada horizontal do gaussiano (somas sem dividir)

// Memoria compartilhada: o gaussiano usa como blur_buf (2N bytes), a captura do
// fundo usa como soma (2N bytes) e a compressão GI escreve o pacote nela (2N + ~1 KB).
// As três coisas nunca acontecem ao mesmo tempo, e isso economiza memoria.
static uint8_t *work_buf = nullptr;
static size_t work_cap = 0;
static bool has_background = false;

// Lê o pixel i do RGB565 e expande para 8 bits por canal 
// primeiro byte = byte alto; os bits que faltam ficam em zero).
static inline void rgb_at(size_t i, int &r, int &g, int &b) {
    uint8_t hb = rgb_buf[2 * i];  // 8 bits iniciais
    uint8_t lb = rgb_buf[2 * i + 1]; // 8 bits finais

    r = hb & 0xF8; // os 6 bits do vermelho extraidos com a maskara
    g = ((hb & 0x07) << 5) | ((lb & 0xE0) >> 3); // extrai 3 bits mais significativos de hb e 5 de menos significativos de lb 
    b = (lb & 0x1F) << 3; // 5 bits mais significativos de lb
}

// RGB -> YCbCr (BT.601, faixa cheia) em aritmética inteira, com pesos de 8 bits.
// O espaco YCbCr é linear e separa a intensidade da cor 
static inline int luma(int r, int g, int b) { 
    return (77 * r + 150 * g + 29 * b + 128) >> 8; 
}

static inline int chroma_b(int r, int g, int b) { 
    return ((-43 * r - 85 * g + 128 * b + 128) >> 8) + 128; 
}

static inline int chroma_r(int r, int g, int b) { 
    return ((128 * r - 107 * g - 21 * b + 128) >> 8) + 128; 
}

// Define a cor do fundo e já guarda a versão em YCbCr
static void set_bg_color(int r, int g, int b) {
    // limita os valores de intensidade dos canais a valores possiveis
    bg_r = constrain(r, 0, 255);
    bg_g = constrain(g, 0, 255);
    bg_b = constrain(b, 0, 255);

    // converte para o espaco YCbCr
    bg_y = luma(bg_r, bg_g, bg_b);
    bg_cb = chroma_b(bg_r, bg_g, bg_b);
    bg_cr = chroma_r(bg_r, bg_g, bg_b);
}

// Distância de cada pixel à cor do fundo, de 0 (igual ao fundo) a 255.
static void color_distance(uint8_t *dst) {
    for (size_t i = 0; i < N; i++)
    {
        int r, g, b;
        rgb_at(i, r, g, b);

        // calcula a distancia abs da cor para o fundo
        int dc = abs(chroma_b(r, g, b) - bg_cb) + abs(chroma_r(r, g, b) - bg_cr);

        // calcula a distancia do brilho
        int dy = abs(luma(r, g, b) - bg_y);


        int d = (CHROMA_W * dc + LUMA_W * dy) >> 2;

        dst[i] = d > 255 ? 255 : d; // limiar de distancia 
    }
}

// Um canal (0 = R, 1 = G, 2 = B) da ROI em 8 bits, para enviar ao servidor.
static void color_plane(int ch, uint8_t *dst) {
    for (size_t i = 0; i < N; i++)
    {
        int r, g, b;
        rgb_at(i, r, g, b);

        dst[i] = ch == 0 ? r : ch == 1 ? g : b; // retorna o canal desejado
    }
}

// aloca memoria para os buffes
// Os buffers são do tamanho do quadro inteiro (N_CAP)
static bool alloc_buffers() {
    if (COLOR_CAPTURE)
        rgb_buf = (uint8_t *) ps_malloc(2 * N_CAP); // aloca memoria no psram de acordo com ROI

    gray_buf = (uint8_t *) ps_malloc(N_CAP);
    tmp_buf = (uint8_t *) ps_malloc(N_CAP);
    aux_buf = (uint8_t *) ps_malloc(N_CAP);
    mask_buf = (uint8_t *) ps_malloc(N_CAP);
    background_buff = (uint8_t *) ps_malloc(N_CAP);
    bits_buf = (uint8_t *) ps_malloc((N_CAP + 7) / 8);
    work_cap = gi_max_size((uint16_t)FW, (uint16_t)FH);
    work_buf = (uint8_t *) ps_malloc(work_cap);
    blur_buf = (uint16_t *)work_buf;

    set_bg_color(bg_r, bg_g, bg_b);

    // retorna se tudo deu certo
    return (rgb_buf || !COLOR_CAPTURE) && gray_buf && tmp_buf && aux_buf && mask_buf && background_buff && bits_buf && work_buf;
}

// Muda a região de interesse (em pixels do quadro inteiro). O fundo guardado deixa de valer,
// porque tem o tamanho da ROI antiga. Devolve false se a ROI não couber no quadro.
static bool set_roi(int x, int y, int w, int h) {
    int r_max = max(max(GAUSS_K, OPEN_K), CLOSE_K) / 2; // a ROI precisa ser maior que os kernels

    // verifica se o ROI tem tamnho adequado
    if (x < 0 || y < 0 || w <= 2 * r_max || h <= 2 * r_max || x + w > FW || y + h > FH || (size_t)w * h > N_CAP)
        return false;

    OX = x; OY = y; W = w; H = h;

    N = (size_t) W * H; // tamanho da regiao 

    has_background = false;

    return true;
}

// Copia a ROI do quadro da câmera (gray_buf e, em cor, também rgb_buf).
static bool get_roi(int64_t &t_capture) {
    int64_t t0 = esp_timer_get_time(); // t do frame
    camera_fb_t *fb = esp_camera_fb_get(); // pega frame da camera

    // em cor só cabe 1 buffer de quadro na PSRAM; o quadro guardado nele pode ser antigo,
    // então ele é descartado e a câmera captura um novo
    if (COLOR_CAPTURE && fb)
    {
        esp_camera_fb_return(fb);
        fb = esp_camera_fb_get();
    }

    // se a aquisição falhou
    if (!fb)
        return false;

    pixformat_t expected = COLOR_CAPTURE ? PIXFORMAT_RGB565 : PIXFORMAT_GRAYSCALE;

    // confere formato e se a ROI cabe no quadro
    if (fb->format != expected || (int)fb->width < OX + W || (int)fb->height < OY + H)
    {
        esp_camera_fb_return(fb); // libera buffer
        return false;
    }

    // cópia a região de interesse para o buffer
    if (COLOR_CAPTURE)
    {
        for (int y = 0; y < H; y++)
            memcpy(rgb_buf + (size_t)y * W * 2, fb->buf + ((size_t)(OY + y) * fb->width + OX) * 2, (size_t)W * 2);
    }
    else
    {
        for (int y = 0; y < H; y++)
            memcpy(gray_buf + (size_t)y * W, fb->buf + (size_t)(OY + y) * fb->width + OX, W);
    }

    esp_camera_fb_return(fb);

    // em cor, o cinza é o Y calculado a partir do RGB (mesma conta do servidor)
    if (COLOR_CAPTURE)
    {
        for (size_t i = 0; i < N; i++)
        {
            int r, g, b;
            rgb_at(i, r, g, b);
            gray_buf[i] = luma(r, g, b);
        }
    }

    t_capture = esp_timer_get_time() - t0; // tempo de captura do roi

    return true;
}

// Índice refletido na borda sem repetir o pixel da borda Gonzales
static inline int reflex(int i, int n)
{
    if (i < 0) 
        return -i;

    if (i >= n) 
        return 2 * n - 2 - i;

    return i;
}

// Coeficientes binomiais (linha k-1 do triângulo de Pascal): a aproximação inteira
// clássica da gaussiana. k=3: 1 2 1 | k=5: 1 4 6 4 1 | k=7: 1 6 15 20 15 6 1
// Amostragem da gaussiana
static void binomial_kernel(int k, uint16_t *c) {
    c[0] = 1;

    for (int i = 1; i < k; i++)
    {
        c[i] = 0;
        for (int j = i; j > 0; j--) 
            c[j] += c[j - 1];
    }
}

// Gaussiano KxK separável em aritmética inteira: passada horizontal (somas inteiras em blur_buf),
// passada vertical e uma única divisão arredondada por 4^(K-1).
static void gaussian_blur(const uint8_t *src, uint8_t *dst) {

    if (GAUSS_K <= 1) {
        if (dst != src) 
            memcpy(dst, src, N); // copia os dados para o destino e retorna
            return;
    }

    uint16_t c[9];
    binomial_kernel(GAUSS_K, c); // gera os coeficiente em c

    const int r = GAUSS_K / 2; // calcula o tamanho da mascara
    const int shift = 2 * (GAUSS_K - 1); // sum do kernel

    // passada orizontal
    for (int y = 0; y < H; y++)
    {
        const uint8_t *linha = src + (size_t) y * W;
        uint16_t *out = blur_buf + (size_t)y * W;

        for (int x = 0; x < W; x++)
        {
            uint32_t s = 0;
            for (int i = -r; i <= r; i++) 
                s += c[i + r] * linha[reflex(x + i, W)];

            out[x] = (uint16_t)s;
        }
    }

    // passada vertical
    for (int y = 0; y < H; y++) {  // vertical + normalização
        uint8_t *out = dst + (size_t) y * W;

        for (int x = 0; x < W; x++)
        {
            uint32_t s = 0;
            for (int i = -r; i <= r; i++) 
                s += c[i + r] * blur_buf[(size_t) reflex(y + i, H) * W + x];

            out[x] = (s + (1u << (shift - 1))) >> shift; // normaliza
        }
    }
}


// Limiar que maximiza a variância entre classes. Gozales
static uint8_t otsu(const uint8_t *img, size_t n)
{
    uint32_t hist[256] = {0};

    // calcula o histograma da imagem
    for (size_t i = 0; i < n; i++)
        hist[img[i]]++;

    uint64_t sum = 0;  // sum de t * hist[t]

    // acumulada das intensidades pelo peso
    for (int t = 0; t < 256; t++)
        sum += (uint64_t) t * hist[t];

    uint64_t sumB = 0;
    uint32_t wB = 0;
    double best = 0;
    uint8_t thres = 0;

    for (int t = 0; t < 256; t++) {
        wB += hist[t];// pixels com intensidade <= t (classe do fundo)

        if (wB == 0)
            continue; // ainda não há pixels abaixo de t

        uint32_t wF = n - wB; // pixels acima de t

        if (wF == 0)
            break; // todos os pixels já estão abaixo de t

        sumB += (uint64_t)t * hist[t];

        double mB = (double)sumB / wB;
        double mF = (double)(sum - sumB) / wF;
        double between = (double)wB * (double)wF * (mB - mF) * (mB - mF);  // variância entre classes

        // atualiza com o melhor limiar
        if (between > best)
        {
            best = between;
            thres = t;
        }
    }

    return thres;
}

// Uma passada 1D (horizontal ou vertical) numa janela de k pixels: mínimo (erosão) ou
// máximo (dilatação). Vizinhos fora da imagem são ignorados.
static void morph_1d(const uint8_t *src, uint8_t *dst, int k, bool is_erode, bool horizontal)
{
  const int r = k / 2;

    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {

            uint8_t v = is_erode ? 1 : 0;

            // kernel vetorizado na simetria de r
            for (int i = -r; i <= r; i++) {
                int xx = horizontal ? x + i : x;
                int yy = horizontal ? y : y + i;

                // dentro da imagem
                if (xx < 0 || yy < 0 || xx >= W || yy >= H)
                    continue;

                uint8_t p = src[(size_t)yy * W + xx];

                v = is_erode ? (v & p) : (v | p);
            }
            dst[(size_t)y * W + x] = v; // salva na posição adequada
        }
    }
}

// Erosão com elemento quadrado KxK (separável).
static void erode(uint8_t *src, uint8_t *dst, uint8_t *tmp, int k) {
    if (k <= 1)
    {
        if (dst != src)
            memcpy(dst, src, N);
        return;

    }
    morph_1d(src, tmp, k, true, true);
    morph_1d(tmp, dst, k, true, false);
}

// Dilatação com elemento quadrado KxK (separável).
static void dilate(uint8_t *src, uint8_t *dst, uint8_t *tmp, int k) {
    if (k <= 1)
    {
        if (dst != src)
            memcpy(dst, src, N);
        return;
    }

    morph_1d(src, tmp, k, false, true);
    morph_1d(tmp, dst, k, false, false);
}

// Segmenta a ROI -> mask_buf (0/1). Devolve o limiar de Otsu usado.
static uint8_t threshold_otsu() {
    const uint8_t *src = gray_buf;
    bool bright = OBJ_CLARO;

    if (COLOR_CAPTURE && seg_mode == SEG_COLOR)
    {
        color_distance(aux_buf); // longe da cor do fundo = claro = peça
        src = aux_buf;
        bright = true;
    }
    else if (has_background)
    {
        for (size_t i = 0; i < N; i++) // diferença absoluta: fica clara qualquer que seja sua cor
            aux_buf[i] = abs((int)gray_buf[i] - (int)background_buff[i]);

        src = aux_buf;
        bright = true;
    }

    // blur na imagem
    gaussian_blur(src, tmp_buf);
    uint8_t thres = otsu(tmp_buf, N); // calcula o limiar de otsu

    // aplica a limiarização
    for (size_t i = 0; i < N; i++)
    {
        bool above = tmp_buf[i] > thres;
        mask_buf[i] = (bright ? above : !above) ? 1 : 0;
    }

    // operações morfologicas de pós-processamento
    if (OPEN_K > 1)
    {
        erode(mask_buf, mask_buf, aux_buf, OPEN_K);
        dilate(mask_buf, mask_buf, aux_buf, OPEN_K);
    }

    if (CLOSE_K > 1)
    {
        dilate(mask_buf, mask_buf, aux_buf, CLOSE_K);
        erode(mask_buf, mask_buf, aux_buf, CLOSE_K);
    }

    return thres;
}

// Empacota a máscara: 8 pixels por byte, bit mais significativo primeiro.
static size_t pack_bits()
{
    size_t nb = (N + 7) / 8;

    memset(bits_buf, 0, nb);

    for (size_t i = 0; i < N; i++)
        if (mask_buf[i]) bits_buf[i >> 3] |= 0x80 >> (i & 7);

    return nb;
}
