#include <WiFi.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include <atomic>

const char* wifiName = "WIFI_NEVE";
const char* wifiPassword = "WIFI_JELSZAVA";

enum Phase : uint32_t {
  STARTUP, CAMERA_INIT, CAMERA_ERROR, WIFI_CONNECT, SERVER_ERROR,
  IDLE, CAPTURE, SEND
};

const char* const phaseNames[] = {
  "startup", "camera_init", "camera_error", "wifi_connect", "server_error",
  "idle", "capture", "send"
};
std::atomic<uint32_t> phase{STARTUP};
std::atomic<uint32_t> framesSent{0};
std::atomic<uint32_t> captureErrors{0};
std::atomic<uint32_t> sendErrors{0};

void heartbeat(void*) {
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(5000));
    Serial.printf(
      "[ESP] uptime=%lus phase=%s frames=%lu camera_err=%lu send_err=%lu heap=%lu wifi=%d\n",
      (unsigned long)(millis() / 1000), phaseNames[phase.load()],
      (unsigned long)framesSent.load(), (unsigned long)captureErrors.load(),
      (unsigned long)sendErrors.load(), (unsigned long)ESP.getFreeHeap(),
      (int)WiFi.status());
  }
}

camera_config_t cameraConfig() {
  camera_config_t camera = {};
  // Freenove ESP32-S3 WROOM CAM
  camera.pin_pwdn = -1;
  camera.pin_reset = -1;
  camera.pin_xclk = 15;
  camera.pin_sccb_sda = 4;
  camera.pin_sccb_scl = 5;
  camera.pin_d0 = 11;
  camera.pin_d1 = 9;
  camera.pin_d2 = 8;
  camera.pin_d3 = 10;
  camera.pin_d4 = 12;
  camera.pin_d5 = 18;
  camera.pin_d6 = 17;
  camera.pin_d7 = 16;
  camera.pin_vsync = 6;
  camera.pin_href = 7;
  camera.pin_pclk = 13;
  camera.ledc_channel = LEDC_CHANNEL_0;
  camera.ledc_timer = LEDC_TIMER_0;
  camera.xclk_freq_hz = 20000000;
  camera.pixel_format = PIXFORMAT_JPEG;
  const bool hasPsram = psramFound();
  camera.frame_size = hasPsram ? FRAMESIZE_VGA : FRAMESIZE_QVGA;
  camera.jpeg_quality = 12;
  camera.fb_count = hasPsram ? 2 : 1;
  camera.fb_location = hasPsram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  camera.grab_mode = hasPsram ? CAMERA_GRAB_LATEST : CAMERA_GRAB_WHEN_EMPTY;
  return camera;
}

static const char page[] = R"HTML(
<!doctype html>
<html lang="hu">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ESP32-S3 kamerateszt</title>
<h1>ESP32-S3 kamerakép</h1>
<p id="status" role="status">Első kép letöltése…</p>
<img id="camera" alt="Kamerakép">
<script>
  const camera = document.getElementById('camera');
  const statusLine = document.getElementById('status');
  let previousUrl;
  async function refresh() {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 3000);
    let nextDelay = 300;
    try {
      const response = await fetch('/kep', {
        cache: 'no-store', signal: controller.signal
      });
      if (!response.ok) throw new Error('HTTP ' + response.status);
      const url = URL.createObjectURL(await response.blob());
      camera.src = url;
      if (previousUrl) URL.revokeObjectURL(previousUrl);
      previousUrl = url;
      statusLine.textContent = 'Utolsó letöltés: ' + new Date().toLocaleTimeString();
    } catch (error) {
      nextDelay = 1000;
      statusLine.textContent = error.name === 'AbortError'
        ? 'A képletöltés túllépte a 3 másodpercet. Újrapróbálkozás…'
        : 'Képletöltési hiba. Újrapróbálkozás…';
    } finally {
      clearTimeout(timeout);
      setTimeout(refresh, nextDelay);
    }
  }
  refresh();
</script>
</html>
)HTML";

esp_err_t servePage(httpd_req_t* request) {
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, page, HTTPD_RESP_USE_STRLEN);
}

esp_err_t serveFrame(httpd_req_t* request) {
  phase.store(CAPTURE);
  camera_fb_t* frame = esp_camera_fb_get();
  phase.store(SEND);
  esp_err_t result;
  if (frame == nullptr) {
    ++captureErrors;
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_set_type(request, "text/plain");
    result = httpd_resp_sendstr(request, "Camera capture failed");
  } else {
    httpd_resp_set_type(request, "image/jpeg");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    result = httpd_resp_send(request, reinterpret_cast<const char*>(frame->buf), frame->len);
    esp_camera_fb_return(frame);
    if (result == ESP_OK) ++framesSent;
  }
  if (result != ESP_OK) ++sendErrors;
  phase.store(IDLE);
  return result;
}

esp_err_t startServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.recv_wait_timeout = 2;
  config.send_wait_timeout = 2;
  config.lru_purge_enable = true;
  httpd_handle_t server = nullptr;

  esp_err_t error = httpd_start(&server, &config);
  if (error != ESP_OK) return error;

  httpd_uri_t root = {};
  root.uri = "/";
  root.method = HTTP_GET;
  root.handler = servePage;
  httpd_uri_t image = {};
  image.uri = "/kep";
  image.method = HTTP_GET;
  image.handler = serveFrame;

  error = httpd_register_uri_handler(server, &root);
  if (error == ESP_OK) error = httpd_register_uri_handler(server, &image);
  if (error != ESP_OK) httpd_stop(server);
  return error;
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.printf("[BOOT] reset_reason=%d PSRAM=%lu bytes\n",
                (int)esp_reset_reason(), (unsigned long)ESP.getPsramSize());

  if (xTaskCreate(heartbeat, "heartbeat", 4096, nullptr, 2, nullptr) != pdPASS) {
    Serial.println("[BOOT] Heartbeat task creation failed");
  }

  phase.store(CAMERA_INIT);
  camera_config_t camera = cameraConfig();
  esp_err_t error = esp_camera_init(&camera);
  if (error != ESP_OK) {
    phase.store(CAMERA_ERROR);
    Serial.printf("[BOOT] Camera init failed: 0x%x\n", (unsigned)error);
    return;
  }

  phase.store(WIFI_CONNECT);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(wifiName, wifiPassword);
  while (WiFi.status() != WL_CONNECTED) delay(250);

  phase.store(IDLE);
  error = startServer();
  if (error != ESP_OK) {
    phase.store(SERVER_ERROR);
    Serial.printf("[BOOT] HTTP server start failed: 0x%x\n", (unsigned)error);
    return;
  }
  Serial.print("Kamera címe: http://");
  Serial.println(WiFi.localIP());
}

void loop() {
  delay(1000);
}
