#include <Arduino.h>
#include <ETH.h>
#include <Network.h>
#include "esp_camera.h"
#include "esp_http_server.h"

// ESP32-S3-ETH layout from the Waveshare ETH_Web_CAM example.
// Verify the PCB revision against its schematic if using a clone.
constexpr int ethCs = 14;
constexpr int ethInterrupt = 10;
constexpr int ethReset = 9;
constexpr int ethClock = 13;
constexpr int ethMiso = 12;
constexpr int ethMosi = 11;
constexpr int cameraEnable = 8;

camera_config_t cameraConfig() {
  const bool hasPsram = psramFound();
  camera_config_t camera{};
  camera.ledc_channel = LEDC_CHANNEL_0;
  camera.ledc_timer = LEDC_TIMER_0;
  camera.pin_d0 = 41;
  camera.pin_d1 = 45;
  camera.pin_d2 = 46;
  camera.pin_d3 = 42;
  camera.pin_d4 = 40;
  camera.pin_d5 = 38;
  camera.pin_d6 = 15;
  camera.pin_d7 = 18;
  camera.pin_xclk = 3;
  camera.pin_pclk = 39;
  camera.pin_vsync = 1;
  camera.pin_href = 2;
  camera.pin_sccb_sda = 48;
  camera.pin_sccb_scl = 47;
  camera.pin_pwdn = -1;
  camera.pin_reset = -1;
  camera.xclk_freq_hz = 20000000;
  camera.pixel_format = PIXFORMAT_JPEG;
  camera.frame_size = hasPsram ? FRAMESIZE_SVGA : FRAMESIZE_QVGA;
  camera.jpeg_quality = 12;
  camera.fb_count = hasPsram ? 2 : 1;
  camera.fb_location = hasPsram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  camera.grab_mode = hasPsram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;
  return camera;
}

void onNetworkEvent(arduino_event_id_t event) {
  switch (event) {
    case ARDUINO_EVENT_ETH_START:
      ETH.setHostname("vizora-eth");
      break;
    case ARDUINO_EVENT_ETH_GOT_IP:
      Serial.printf("[ETH] Kep: http://%s/capture\n", ETH.localIP().toString().c_str());
      break;
    case ARDUINO_EVENT_ETH_DISCONNECTED:
      Serial.println("[ETH] Kabelkapcsolat megszakadt.");
      break;
    default:
      break;
  }
}

esp_err_t serveIndex(httpd_req_t* request) {
  const char* page = "<!doctype html><html lang='hu'><meta charset='utf-8'>"
                     "<title>Vízóra Ethernet kamera</title>"
                     "<p><a href='/capture'>JPEG megnyitása</a></p>"
                     "<img src='/capture' alt='Vízóra kameraképe' style='max-width:100%'></html>";
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, page);
}

esp_err_t serveCapture(httpd_req_t* request) {
  camera_fb_t* frame = esp_camera_fb_get();
  if (frame == nullptr) {
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_set_type(request, "text/plain");
    return httpd_resp_sendstr(request, "Camera capture failed");
  }

  httpd_resp_set_type(request, "image/jpeg");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  const esp_err_t result = httpd_resp_send(
      request, reinterpret_cast<const char*>(frame->buf), frame->len);
  esp_camera_fb_return(frame);
  return result;
}

esp_err_t startHttpServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.lru_purge_enable = true;
  config.send_wait_timeout = 3;
  httpd_handle_t server = nullptr;
  esp_err_t result = httpd_start(&server, &config);
  if (result != ESP_OK) return result;

  httpd_uri_t index{};
  index.uri = "/";
  index.method = HTTP_GET;
  index.handler = serveIndex;
  httpd_uri_t capture{};
  capture.uri = "/capture";
  capture.method = HTTP_GET;
  capture.handler = serveCapture;
  result = httpd_register_uri_handler(server, &index);
  if (result == ESP_OK) result = httpd_register_uri_handler(server, &capture);
  if (result != ESP_OK) httpd_stop(server);
  return result;
}

void setup() {
  Serial.begin(115200);
  pinMode(cameraEnable, OUTPUT);
  digitalWrite(cameraEnable, LOW);

  Network.onEvent(onNetworkEvent);
  if (!ETH.begin(ETH_PHY_W5500, 1, ethCs, ethInterrupt, ethReset,
                 SPI3_HOST, ethClock, ethMiso, ethMosi)) {
    Serial.println("[ETH] W5500 inicializalasi hiba.");
    return;
  }

  camera_config_t camera = cameraConfig();
  const esp_err_t error = esp_camera_init(&camera);
  if (error != ESP_OK) {
    Serial.printf("[CAM] Inicializalasi hiba: %s\n", esp_err_to_name(error));
    return;
  }

  sensor_t* sensor = esp_camera_sensor_get();
  if (sensor != nullptr && sensor->id.PID == OV5640_PID) {
    sensor->set_vflip(sensor, 1);
    Serial.println("[CAM] OV5640");
  }
  Serial.printf("[CAM] Felbontas: %s\n",
                camera.frame_size == FRAMESIZE_SVGA ? "800x600" : "320x240");

  const esp_err_t serverError = startHttpServer();
  if (serverError != ESP_OK) {
    Serial.printf("[HTTP] Inditasi hiba: %s\n", esp_err_to_name(serverError));
  }
}

void loop() {
  delay(1000);
}
