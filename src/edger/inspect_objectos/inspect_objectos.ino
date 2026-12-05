/*
 * inspect_objectos.ino 
 *
 * Estratégias:
 *   E1: a placa envia a imagem inteira comprimida em GI (RLE + Huffman): em cinza (modo luma) ou os planos R, G e B (modo color).
 *   E2: a placa segmenta as peças e envia só a máscara binária, comprimida em GI.
 *
 * Segmentação (rota /cor):
 *   luma : fundo escuro/claro ou subtração da imagem da bandeja vazia
 *   color: distância de cada pixel à cor do fundo (qualquer cor), em YCbCr
 *
 * Arquivos:
 *   camera_pins.h          pinos da AI Thinker ESP32-CAM
 *   image_process.h        ROI, gaussiano, Otsu, erosão, dilatação e segmentação
 *   app_httpd.h            rotas HTTP
 *   rle_huff.h / .cpp      compressão GI (cópia de Enconding/)
 *   inspect_objectos.ino   câmera, ROI, Wi-Fi, setup e loop
 */

#include <Arduino.h>
#include <WiFi.h>
#include "esp_camera.h"
#include "keys.h"  // WIFI_SSID e WIFI_PASS
#include "camera_pins.h"
#include "image_process.h"
#include "app_httpd.h"

#define FRAME_SIZE FRAMESIZE_VGA  // VGA 640x480

// Região de interesse recortada (0 = quadro inteiro)
#define ROI_X 0
#define ROI_Y 0
#define ROI_W 0
#define ROI_H 0

static bool init_camera() {
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = COLOR_CAPTURE ? PIXFORMAT_RGB565 : PIXFORMAT_GRAYSCALE;
  config.frame_size = FRAME_SIZE;
  config.fb_location = CAMERA_FB_IN_PSRAM;

  // em cor o quadro ocupa o dobro (2 bytes/pixel): só cabe 1 buffer junto com os demais na PSRAM
  config.fb_count = COLOR_CAPTURE ? 1 : 2;

  config.grab_mode = COLOR_CAPTURE ? CAMERA_GRAB_WHEN_EMPTY : CAMERA_GRAB_LATEST;
  if (esp_camera_init(&config) != ESP_OK) return false;

  sensor_t *s = esp_camera_sensor_get();
  
  // Balanço de branco LIGADO: com ele desligado o OV2640 usa ganhos de fábrica e a imagem fica
  // esverdeada (o roxo vira verde-acinzentado). Para a cor do fundo não variar durante a captura,
  // depois de ajustar a luz troque para um preset fixo: /set?var=wb_mode&val=3 (escritório) ou 4 (casa).
  s->set_whitebal(s, 1);
  s->set_awb_gain(s, 1);
  s->set_wb_mode(s, 0); // 0 = automático
  // s->set_exposure_ctrl(s, 0);
  // s->set_aec_value(s, 300);
  // s->set_gain_ctrl(s, 0);
  // s->set_agc_gain(s, 0);
  return true;
}

// Define a ROI a partir do tamanho real do quadro.
static bool setup_roi() {
  camera_fb_t *fb = esp_camera_fb_get(); // buffer com imagem

  // verfica se conseguiu ler 
  if (!fb) {
    Serial.println("Falha no primeiro quadro");
    return false;
  }

  FW = fb->width; FH = fb->height; // dimensões do quadro inteiro
  N_CAP = (size_t)FW * FH; // os buffers comportam o quadro inteiro

  // libera buffer
  esp_camera_fb_return(fb);

  // ROI inicial (a rota /roi muda em execução, mas volta a esta ao reiniciar)
  int w = (ROI_W > 0) ? ROI_W : FW - ROI_X;
  int h = (ROI_H > 0) ? ROI_H : FH - ROI_Y;

  if (!set_roi(ROI_X, ROI_Y, w, h))
  {
    Serial.println("ROI inválida: confira ROI_X, ROI_Y, ROI_W e ROI_H");
    return false;
  }

  Serial.printf("Quadro %dx%d %s | ROI %dx%d em (%d,%d)\n", FW, FH, COLOR_CAPTURE ? "RGB565" : "cinza", W, H, OX, OY);
  return true;
}

void setup() {
  Serial.begin(9600);
  Serial.println();

  if (!psramFound()) 
  { 
    Serial.println("PSRAM não encontrada (Ferramentas > PSRAM)"); 
    return; 
  }

  if (!init_camera()) 
  { 
    Serial.println("Falha ao iniciar a câmera");
    return; 
  }

  if (!setup_roi()) 
    return;

  if (!alloc_buffers()) 
  { 
    Serial.println("Falha ao alocar buffers (tente QVGA ou uma ROI menor)"); 
    return; 
  }

  WiFi.begin(WIFI_SSID, WIFI_PASS); // inicia conexão
  WiFi.setSleep(false);
  Serial.print("Conectando ao Wi-Fi");

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();

  start_server();
  Serial.print("Pronto: http://");
  
  Serial.println(WiFi.localIP());
}

void loop() {
  delay(10000);  // tudo acontece nas tarefas do servidor HTTP
}
