// app_httpd.h  -  rotas HTTP
//
//   GET /raw                      imagem sem compressão (dataset): cinza, ou planos R, G, B em cor
//   GET /raw?fmt=rgb565           em cor: o RGB565 da câmera direto (2 bytes/pixel, 1/3 menos dados)
//   GET /e1?bits=8                E1: imagem comprimida em GI (RLE + Huffman), 1..8 bits (8 = sem perdas)
//                                 modo luma: 1 pacote GI (cinza) | modo color: contêiner "GC" com 3 pacotes (R, G, B)
//   GET /e1?codec=jpeg&q=50       E1 com JPEG, para comparação (qualidade 1..100, escala do OpenCV)
//   GET /e2                       E2: máscara 0/1 comprimida em GI (bits = 8, sem perdas)
//   GET /e2?fmt=bits|bytes        E2 sem compressão (bits: 8 pixels por byte), para comparação
//   GET /paridade                 imagem + máscara do MESMO quadro (teste com o Python)
//   GET /fundo?action=capturar    média de N_BACKGROUNDS quadros da bandeja vazia (e, em cor, a cor média)
//   GET /fundo?action=limpar      apaga o fundo (segmentação sem subtração)
//   GET /fundo                    baixa o fundo guardado
//   GET /cor                      modo de segmentação e cor do fundo, em JSON
//   GET /cor?r=0&g=160&b=60       define a cor do fundo e liga o modo color (ou /cor?hex=00A03C)
//   GET /cor?mode=luma|color      troca o modo de segmentação
//   GET /roi?x=&y=&w=&h=          muda a região de interesse (pixels do quadro inteiro); /roi?reset=1 volta ao quadro todo
//   GET /set?var=X&val=Y          exposição, ganho, brilho, contraste, saturação, balanço de branco
//   GET /status                   ajustes atuais em JSON
#pragma once

#include <Arduino.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "img_converters.h"
#include "image_process.h"
#include "rle_huff.h"

// Lê um parâmetro da query string.
static bool get_param(httpd_req_t *req, const char *key, char *val, size_t n) {
  char q[96];
  return httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && httpd_query_key_value(q, key, val, n) == ESP_OK;
}

// Cabeçalhos comuns. Os textos ficam no struct para ficar ativo até o envio da resposta.
struct Headers {
  char w[8], h[8], cap[24], proc[24], extra[16], raw[16], bits[4], ch[4];
};

static void set_headers(httpd_req_t *req, Headers &c, int64_t t_cap, int64_t t_proc) {
  snprintf(c.w, sizeof(c.w), "%d", W);
  snprintf(c.h, sizeof(c.h), "%d", H);
  snprintf(c.cap, sizeof(c.cap), "%lld", (long long)t_cap);
  snprintf(c.proc, sizeof(c.proc), "%lld", (long long)t_proc);
  httpd_resp_set_hdr(req, "X-Width", c.w);
  httpd_resp_set_hdr(req, "X-Height", c.h);
  httpd_resp_set_hdr(req, "X-Capture-Time-us", c.cap);  // captura + cópia da ROI
  httpd_resp_set_hdr(req, "X-Proc-Time-us", c.proc);    // processamento na placa
}

// Número de canais que a imagem enviada tem: 3 (R, G, B) quando o servidor precisa da cor
static int image_channels() {
  return (COLOR_CAPTURE && seg_mode == SEG_COLOR) ? 3 : 1;
}

static void set_channels_header(httpd_req_t *req, Headers &c, int channels) {
  snprintf(c.ch, sizeof(c.ch), "%d", channels);
  httpd_resp_set_hdr(req, "X-Channels", c.ch);
}

// Envia um inteiro de 32 bits (little-endian) como um pedaço da resposta.
static esp_err_t send_u32(httpd_req_t *req, uint32_t v) {
  uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
  return httpd_resp_send_chunk(req, (const char *)b, 4);
}

// Envia os planos R, G e B da ROI, um após o outro (3N bytes), usando tmp_buf.
static esp_err_t send_color_planes(httpd_req_t *req) {
  for (int ch = 0; ch < 3; ch++) {
    color_plane(ch, tmp_buf);
    if (httpd_resp_send_chunk(req, (const char *)tmp_buf, N) != ESP_OK) return ESP_FAIL;
  }
  return ESP_OK;
}

// GET /raw
static esp_err_t raw_handler(httpd_req_t *req) {
  int64_t t_cap;
  if (!get_roi(t_cap)) return httpd_resp_send_500(req);
  Headers c;
  set_headers(req, c, t_cap, 0);
  set_channels_header(req, c, COLOR_CAPTURE ? 3 : 1);
  httpd_resp_set_type(req, "application/octet-stream");

  if (!COLOR_CAPTURE)
    return httpd_resp_send(req, (const char *)gray_buf, N);

  // RGB565 direto: 2N bytes em vez de 3N e sem conversão na placa (o servidor expande igual)
  char fmt[8];
  if (get_param(req, "fmt", fmt, sizeof(fmt)) && !strcmp(fmt, "rgb565")) {
    httpd_resp_set_hdr(req, "X-Pixel-Format", "rgb565");
    return httpd_resp_send(req, (const char *)rgb_buf, 2 * N);
  }

  if (send_color_planes(req) != ESP_OK) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// E1 em cor: contêiner "GC" com um pacote GI por canal.
//   "GC" | nº de planos (1 byte) | reservado (1 byte)
//   para cada plano: tamanho (u32) + pacote GI
//   rodapé: tempo de compressão em µs (u32)
// Os pacotes são comprimidos e enviados um de cada vez (cabem em work_buf), por isso o tempo
// total só é conhecido no fim e vai no rodapé, e não no cabeçalho X-Proc-Time-us.
static esp_err_t send_e1_color(httpd_req_t *req, int bits) {
  const uint8_t prefix[4] = {'G', 'C', 3, 0};
  if (httpd_resp_send_chunk(req, (const char *)prefix, 4) != ESP_OK) return ESP_FAIL;

  int64_t t_proc = 0;
  for (int ch = 0; ch < 3; ch++) {
    int64_t t0 = esp_timer_get_time();
    color_plane(ch, tmp_buf);
    size_t len = gi_encode(tmp_buf, (uint16_t)W, (uint16_t)H, (uint8_t)bits, work_buf, work_cap, nullptr);
    t_proc += esp_timer_get_time() - t0;
    if (!len) return ESP_FAIL;
    if (send_u32(req, len) != ESP_OK) return ESP_FAIL;
    if (httpd_resp_send_chunk(req, (const char *)work_buf, len) != ESP_OK) return ESP_FAIL;
  }
  if (send_u32(req, (uint32_t)t_proc) != ESP_OK) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// GET /e1?bits=8 (GI) | /e1?codec=jpeg&q=50
static esp_err_t e1_handler(httpd_req_t *req) {
  char codec[8] = "gi", v[8];
  get_param(req, "codec", codec, sizeof(codec));
  bool jpeg = !strcmp(codec, "jpeg");
  int channels = image_channels();

  int64_t t_cap;
  if (!get_roi(t_cap)) return httpd_resp_send_500(req);
  Headers c;

  if (jpeg) {
    int q = get_param(req, "q", v, sizeof(v)) ? atoi(v) : 50;
    q = constrain(q, 1, 100);
    int64_t t0 = esp_timer_get_time();
    uint8_t *jpg = nullptr;
    size_t jpg_len = 0;
    bool ok = channels == 3 ? fmt2jpg(rgb_buf, 2 * N, W, H, PIXFORMAT_RGB565, q, &jpg, &jpg_len)
                            : fmt2jpg(gray_buf, N, W, H, PIXFORMAT_GRAYSCALE, q, &jpg, &jpg_len);
    if (!ok) return httpd_resp_send_500(req);
    set_headers(req, c, t_cap, esp_timer_get_time() - t0);
    set_channels_header(req, c, channels);
    snprintf(c.extra, sizeof(c.extra), "%d", q);
    snprintf(c.raw, sizeof(c.raw), "%u", (unsigned)(channels * N));
    httpd_resp_set_hdr(req, "X-Codec", "jpeg");
    httpd_resp_set_hdr(req, "X-Quality", c.extra);
    httpd_resp_set_hdr(req, "X-Raw-Bytes", c.raw);
    httpd_resp_set_type(req, "image/jpeg");
    esp_err_t r = httpd_resp_send(req, (const char *)jpg, jpg_len);
    free(jpg);
    return r;
  }

  int bits = get_param(req, "bits", v, sizeof(v)) ? atoi(v) : 8;
  bits = constrain(bits, 1, 8);
  snprintf(c.bits, sizeof(c.bits), "%d", bits);
  snprintf(c.raw, sizeof(c.raw), "%u", (unsigned)(channels * N));

  if (channels == 3) {
    set_headers(req, c, t_cap, 0);  // o tempo real de compressão vai no rodapé do contêiner
    set_channels_header(req, c, 3);
    httpd_resp_set_hdr(req, "X-Codec", "gi");
    httpd_resp_set_hdr(req, "X-Bits", c.bits);
    httpd_resp_set_hdr(req, "X-Raw-Bytes", c.raw);
    httpd_resp_set_type(req, "application/octet-stream");
    return send_e1_color(req, bits);
  }

  int64_t t0 = esp_timer_get_time();
  size_t len = gi_encode(gray_buf, (uint16_t)W, (uint16_t)H, (uint8_t)bits, work_buf, work_cap, nullptr);
  if (!len) return httpd_resp_send_500(req);
  set_headers(req, c, t_cap, esp_timer_get_time() - t0);
  set_channels_header(req, c, 1);
  httpd_resp_set_hdr(req, "X-Codec", "gi");
  httpd_resp_set_hdr(req, "X-Bits", c.bits);
  httpd_resp_set_hdr(req, "X-Raw-Bytes", c.raw);  // tamanho sem compressão
  httpd_resp_set_type(req, "application/octet-stream");
  return httpd_resp_send(req, (const char *)work_buf, len);
}

// GET /e2 (GI) | /e2?fmt=bits|bytes (sem compressão)
static esp_err_t e2_handler(httpd_req_t *req) {
  char fmt[8] = "gi";
  get_param(req, "fmt", fmt, sizeof(fmt));
  bool bytes = !strcmp(fmt, "bytes");
  bool packed = !strcmp(fmt, "bits");

  int64_t t_cap;
  if (!get_roi(t_cap)) return httpd_resp_send_500(req);
  int64_t t0 = esp_timer_get_time();
  uint8_t thres = threshold_otsu();

  const uint8_t *payload;
  size_t n;
  if (bytes) {
    payload = mask_buf;
    n = N;
  } else if (packed) {
    n = pack_bits();
    payload = bits_buf;
  } else {
    // máscara com valores 0/1: bits = 8 preserva os valores (com bits = 1 tudo viraria 0)
    n = gi_encode(mask_buf, (uint16_t)W, (uint16_t)H, 8, work_buf, work_cap, nullptr);
    if (!n) return httpd_resp_send_500(req);
    payload = work_buf;
  }
  int64_t t_proc = esp_timer_get_time() - t0;

  Headers c;
  set_headers(req, c, t_cap, t_proc);
  snprintf(c.extra, sizeof(c.extra), "%u", thres);
  snprintf(c.raw, sizeof(c.raw), "%u", (unsigned)((N + 7) / 8));
  httpd_resp_set_hdr(req, "X-Threshold", c.extra);
  httpd_resp_set_hdr(req, "X-Format", bytes ? "bytes" : packed ? "bits" : "gi");
  httpd_resp_set_hdr(req, "X-Raw-Bytes", c.raw);  // máscara empacotada, 1 bit por pixel
  httpd_resp_set_type(req, "application/octet-stream");
  return httpd_resp_send(req, (const char *)payload, n);
}

// GET /paridade : imagem (cinza N bytes, ou R, G, B 3N bytes) seguida de N bytes de máscara, do mesmo quadro
static esp_err_t parity_handler(httpd_req_t *req) {
  int64_t t_cap;
  if (!get_roi(t_cap)) return httpd_resp_send_500(req);
  int64_t t0 = esp_timer_get_time();
  uint8_t thres = threshold_otsu();
  Headers c;
  set_headers(req, c, t_cap, esp_timer_get_time() - t0);
  set_channels_header(req, c, COLOR_CAPTURE ? 3 : 1);
  snprintf(c.extra, sizeof(c.extra), "%u", thres);
  httpd_resp_set_hdr(req, "X-Threshold", c.extra);
  httpd_resp_set_hdr(req, "X-Fundo", has_background ? "1" : "0");
  httpd_resp_set_hdr(req, "X-Seg-Mode", seg_mode == SEG_COLOR ? "color" : "luma");
  httpd_resp_set_type(req, "application/octet-stream");

  if (COLOR_CAPTURE) {
    if (send_color_planes(req) != ESP_OK) return ESP_FAIL;  // tmp_buf já foi usado: pode sobrescrever
  } else {
    if (httpd_resp_send_chunk(req, (const char *)gray_buf, N) != ESP_OK) return ESP_FAIL;
  }
  if (httpd_resp_send_chunk(req, (const char *)mask_buf, N) != ESP_OK) return ESP_FAIL;
  return httpd_resp_send_chunk(req, nullptr, 0);
}

// GET /fundo?action=capturar|limpar  (sem ação: baixa o fundo)
static esp_err_t background_handler(httpd_req_t *req) {
  char action[12] = "";
  get_param(req, "action", action, sizeof(action));

  if (!strcmp(action, "capturar")) {
    uint16_t *sum = (uint16_t *)work_buf;  // work_buf tem 2N bytes ou mais e está livre agora
    memset(sum, 0, N * sizeof(uint16_t));
    uint64_t sum_r = 0, sum_g = 0, sum_b = 0;  // para a cor média (só em cor)
    int64_t t;
    for (int k = 0; k < N_BACKGROUNDS; k++) {
      if (!get_roi(t))
        return httpd_resp_send_500(req);
      for (size_t i = 0; i < N; i++) sum[i] += gray_buf[i];
      if (COLOR_CAPTURE) {
        for (size_t i = 0; i < N; i++) {
          int r, g, b;
          rgb_at(i, r, g, b);
          sum_r += r; sum_g += g; sum_b += b;
        }
      }
      delay(60);  // garante quadros diferentes
    }
    for (size_t i = 0; i < N; i++) background_buff[i] = (sum[i] + N_BACKGROUNDS / 2) / N_BACKGROUNDS;
    has_background = true;

    if (!COLOR_CAPTURE)
      return httpd_resp_sendstr(req, "fundo capturado");

    // a cor média da bandeja vazia vira a cor do fundo (o modo não muda)
    uint64_t n_tot = (uint64_t)N * N_BACKGROUNDS;
    set_bg_color((sum_r + n_tot / 2) / n_tot, (sum_g + n_tot / 2) / n_tot, (sum_b + n_tot / 2) / n_tot);
    char msg[64];
    snprintf(msg, sizeof(msg), "fundo capturado | cor media %d,%d,%d", bg_r, bg_g, bg_b);
    return httpd_resp_sendstr(req, msg);
  }
  if (!strcmp(action, "limpar")) {
    has_background = false;
    return httpd_resp_sendstr(req, "fundo apagado");
  }
  if (!has_background) {
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "sem fundo");
    return ESP_FAIL;
  }
  Headers c;
  set_headers(req, c, 0, 0);
  httpd_resp_set_type(req, "application/octet-stream");
  return httpd_resp_send(req, (const char *)background_buff, N);
}

// JSON com o modo de segmentação e a cor do fundo
static int color_json(char *out, size_t n) {
  return snprintf(
    out, 
    n, 
    "{\"color_capture\":%s,\"seg_mode\":\"%s\",\"bg_color\":[%d,%d,%d],"
    "\"bg_ycbcr\":[%d,%d,%d],\"chroma_w\":%d,\"luma_w\":%d}",
    COLOR_CAPTURE ? "true" : "false", seg_mode == SEG_COLOR ? "color" : "luma",
    bg_r, 
    bg_g, 
    bg_b, 
    bg_y, 
    bg_cb, 
    bg_cr, 
    CHROMA_W, 
    LUMA_W
  );
}

// GET /cor | /cor?r=..&g=..&b=.. | /cor?hex=RRGGBB | /cor?mode=luma|color
static esp_err_t color_handler(httpd_req_t *req) {
  char v[12];

  if (get_param(req, "hex", v, sizeof(v))) {
    long rgb = strtol(v[0] == '#' ? v + 1 : v, nullptr, 16);
    set_bg_color((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
    seg_mode = SEG_COLOR;
  } else if (get_param(req, "r", v, sizeof(v))) {
    int r = atoi(v), g = 0, b = 0;
    if (get_param(req, "g", v, sizeof(v))) g = atoi(v);
    if (get_param(req, "b", v, sizeof(v))) b = atoi(v);
    set_bg_color(r, g, b);
    seg_mode = SEG_COLOR;
  }

  if (get_param(req, "mode", v, sizeof(v))) {
    if (!strcmp(v, "color")) seg_mode = SEG_COLOR;
    else if (!strcmp(v, "luma")) seg_mode = SEG_LUMA;
    else {
      httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "mode deve ser luma ou color");
      return ESP_FAIL;
    }
  }

  if (seg_mode == SEG_COLOR && !COLOR_CAPTURE) {
    seg_mode = SEG_LUMA;
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "firmware com COLOR_CAPTURE = false: modo color indisponivel");
    return ESP_FAIL;
  }

  char out[192];
  color_json(out, sizeof(out));
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, out);
}

// GET /roi?x=..&y=..&w=..&h=..  |  /roi?reset=1  |  /roi (só consulta)
static esp_err_t roi_handler(httpd_req_t *req) {
  char v[4][8];
  const char *keys[4] = {"x", "y", "w", "h"};
  int n = 0;
  for (int i = 0; i < 4; i++) n += get_param(req, keys[i], v[i], sizeof(v[i]));

  bool ok = true;
  if (get_param(req, "reset", v[0], sizeof(v[0])))
    ok = set_roi(0, 0, FW, FH);
  else if (n == 4)
    ok = set_roi(atoi(v[0]), atoi(v[1]), atoi(v[2]), atoi(v[3]));
  else if (n != 0)
    ok = false;

  if (!ok) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ROI invalida: use x, y, w, h dentro do quadro");
    return ESP_FAIL;
  }

  char out[96];
  snprintf(out, sizeof(out), "{\"roi\":[%d,%d,%d,%d],\"quadro\":[%d,%d]}", OX, OY, W, H, FW, FH);
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, out);
}

// GET /set?var=X&val=Y
static esp_err_t set_handler(httpd_req_t *req) {
  char var[20], val[12];
  if (!get_param(req, "var", var, sizeof(var)) || !get_param(req, "val", val, sizeof(val))) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "use /set?var=X&val=Y");
    return ESP_FAIL;
  }

  int v = atoi(val);
  sensor_t *s = esp_camera_sensor_get();
  int r = -1;

  if (!strcmp(var, "aec"))             r = s->set_exposure_ctrl(s, v);  // exposição automática 0/1
  else if (!strcmp(var, "aec_value"))  r = s->set_aec_value(s, v);      // exposição manual 0..1200
  else if (!strcmp(var, "agc"))        r = s->set_gain_ctrl(s, v);      // ganho automático 0/1
  else if (!strcmp(var, "agc_gain"))   r = s->set_agc_gain(s, v);       // ganho manual 0..30
  else if (!strcmp(var, "brightness")) r = s->set_brightness(s, v);     // -2..2
  else if (!strcmp(var, "contrast"))   r = s->set_contrast(s, v);       // -2..2
  else if (!strcmp(var, "saturation")) r = s->set_saturation(s, v);     // -2..2
  else if (!strcmp(var, "awb"))        r = s->set_whitebal(s, v);       // balanço de branco automático 0/1
  else if (!strcmp(var, "awb_gain"))   r = s->set_awb_gain(s, v);       // ganho do balanço de branco 0/1
  else if (!strcmp(var, "wb_mode"))    r = s->set_wb_mode(s, v);        // 0 auto, 1 sol, 2 nublado, 3 escritório, 4 casa
  if (r != 0) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "variavel ou valor invalido");
    return ESP_FAIL;
  }
  return httpd_resp_sendstr(req, "ok");
}

// GET /status
static esp_err_t status_handler(httpd_req_t *req) {
  sensor_t *s = esp_camera_sensor_get();
  char color[192], out[640];
  int n = color_json(color, sizeof(color));
  color[n - 1] = '\0';  // tira o '}' para juntar os dois JSON
  snprintf(out, sizeof(out),
    "{\"largura\":%d,\"altura\":%d,\"roi\":[%d,%d,%d,%d],\"fundo\":%s,"
    "\"obj_claro\":%s,\"gauss_k\":%d,\"open_k\":%d,\"close_k\":%d,"
    "\"aec\":%u,\"aec_value\":%u,\"agc\":%u,\"agc_gain\":%u,\"brightness\":%d,\"contrast\":%d,"
    "\"saturation\":%d,\"awb\":%u,\"awb_gain\":%u,\"wb_mode\":%u,%s}",
    W, H, OX, OY, W, H, has_background ? "true" : "false",
    OBJ_CLARO ? "true" : "false", GAUSS_K, OPEN_K, CLOSE_K,
    s->status.aec, s->status.aec_value, s->status.agc, s->status.agc_gain,
    s->status.brightness, s->status.contrast,
    s->status.saturation, s->status.awb, s->status.awb_gain, s->status.wb_mode, color + 1);
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_sendstr(req, out);
}

// Registra uma rota GET. A struct começa zerada, então os campos opcionais
// (websocket etc.) ficam com valores padrão e não geram avisos.
static void register_route(httpd_handle_t srv, const char *uri, esp_err_t (*handler)(httpd_req_t *)) {
  httpd_uri_t r = {};
  r.uri = uri;
  r.method = HTTP_GET;
  r.handler = handler;
  r.user_ctx = nullptr;
  httpd_register_uri_handler(srv, &r);
}

static void start_server() {
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 8192;
  cfg.max_uri_handlers = 12; // o padrão é 8; há 9 rotas
  httpd_handle_t srv = nullptr;
  if (httpd_start(&srv, &cfg) != ESP_OK) {
    Serial.println("Falha ao iniciar o servidor HTTP");
    return;
  }
  register_route(srv, "/raw", raw_handler);
  register_route(srv, "/e1", e1_handler);
  register_route(srv, "/e2", e2_handler);
  register_route(srv, "/paridade", parity_handler);
  register_route(srv, "/fundo", background_handler);
  register_route(srv, "/cor", color_handler);
  register_route(srv, "/roi", roi_handler);
  register_route(srv, "/set", set_handler);
  register_route(srv, "/status", status_handler);
}