#include <WiFi.h>
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"
#include <atomic>
#include <cstring>
#include "freertos/semphr.h"

const char* wifiName = "WIFI_NEVE";
const char* wifiPassword = "WIFI_JELSZAVA";
constexpr bool directWifiTest = true; // false: use the home router again
constexpr uint8_t directWifiChannel = 1;

enum Phase : uint32_t {
  STARTUP, CAMERA_INIT, CAMERA_ERROR, WIFI_CONNECT, SERVER_ERROR,
  IDLE, SEND
};

const char* const phaseNames[] = {
  "startup", "camera_init", "camera_error", "wifi_connect", "server_error",
  "idle", "send"
};
std::atomic<uint32_t> phase{STARTUP};
std::atomic<uint32_t> framesSent{0};
std::atomic<uint32_t> captureErrors{0};
std::atomic<uint32_t> sendErrors{0};
constexpr uint32_t maxFrameAgeMs = 1500;
constexpr uint32_t captureIntervalMs = 1000;
constexpr size_t jpegCapacity = 24 * 1024;
SemaphoreHandle_t jpegLock = nullptr;
uint8_t latestJpeg[jpegCapacity];
uint8_t outgoingJpeg[jpegCapacity]; // Used only by the single HTTP server task.
size_t latestLength = 0;
int64_t latestTimestampUs = 0;
std::atomic<uint32_t> framesCaptured{0};
std::atomic<bool> captureBusy{false};
std::atomic<uint32_t> staleFrames{0};
std::atomic<uint32_t> lastFrameAgeMs{0};
std::atomic<uint32_t> lastCaptureMs{0};
std::atomic<uint32_t> lastSendMs{0};

void heartbeat(void*) {
  TickType_t next = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&next, pdMS_TO_TICKS(5000));
    const auto wifiStatus = WiFi.status();
    Serial.printf(
      "[ESP] uptime=%lus phase=%s frames=%lu captured=%lu capturing=%d camera_err=%lu send_err=%lu stale=%lu age_ms=%lu capture_ms=%lu send_ms=%lu heap=%lu wifi=%d rssi_dbm=%d\n",
      (unsigned long)(millis() / 1000), phaseNames[phase.load()],
      (unsigned long)framesSent.load(), (unsigned long)framesCaptured.load(),
      (int)captureBusy.load(), (unsigned long)captureErrors.load(),
      (unsigned long)sendErrors.load(), (unsigned long)staleFrames.load(),
      (unsigned long)lastFrameAgeMs.load(), (unsigned long)lastCaptureMs.load(),
      (unsigned long)lastSendMs.load(), (unsigned long)ESP.getFreeHeap(),
      (int)wifiStatus, wifiStatus == WL_CONNECTED ? WiFi.RSSI() : 0);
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
  camera.xclk_freq_hz = 10000000;
  camera.pixel_format = PIXFORMAT_JPEG;
  const bool hasPsram = psramFound();
  camera.frame_size = FRAMESIZE_QVGA;
  camera.jpeg_quality = 16;
  camera.fb_count = 1;
  camera.fb_location = hasPsram ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
  camera.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  return camera;
}

static const char page[] = R"HTML(
<!doctype html>
<html lang="hu">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ESP32-S3 kamerateszt v10</title>
<h1>ESP32-S3 kamerakép</h1>
<p>Diagnosztika v10 · 320 × 240 · 1 kép/mp</p>
<p id="status" role="status">Első kép letöltése…</p>
<img id="camera" alt="Kamerakép" hidden>
<script>
  const camera = document.getElementById('camera');
  const statusLine = document.getElementById('status');
  let previousUrl;
  async function refresh() {
    const controller = new AbortController();
    const timeout = setTimeout(() => controller.abort(), 3000);
    const nextDelay = 1000;
    try {
      const response = await fetch('/kep?t=' + Date.now(), {
        cache: 'no-store', signal: controller.signal
      });
      if (!response.ok) throw new Error('HTTP ' + response.status);
      const url = URL.createObjectURL(await response.blob());
      camera.src = url;
      if (previousUrl) URL.revokeObjectURL(previousUrl);
      previousUrl = url;
      camera.hidden = false;
      statusLine.textContent = 'Utolsó letöltés: ' + new Date().toLocaleTimeString()
        + ' · Képkor küldéskor: ' + response.headers.get('X-Frame-Age-Ms') + ' ms';
    } catch (error) {
      camera.hidden = true;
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

esp_err_t servePing(httpd_req_t* request) {
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, "ok\n");
}

uint32_t frameAgeMs(int64_t timestampUs) {
  const int64_t ageUs = esp_timer_get_time() - timestampUs;
  return ageUs > 0 ? uint32_t(ageUs / 1000) : 0;
}

void captureSnapshots(void*) {
  // Retain the single driver buffer until the next sample. The camera driver
  // cannot continuously refill it while this task owns it.
  camera_fb_t* frame = nullptr;
  for (;;) {
    if (frame) esp_camera_fb_return(frame);
    captureBusy.store(true);
    const uint32_t started = millis();
    frame = esp_camera_fb_get();
    lastCaptureMs.store(millis() - started);
    captureBusy.store(false);

    if (frame == nullptr || frame->len == 0 || frame->len > jpegCapacity) {
      ++captureErrors;
    } else {
      const int64_t timestampUs = int64_t(frame->timestamp.tv_sec) * 1000000
                                + frame->timestamp.tv_usec;
      if (frameAgeMs(timestampUs) > maxFrameAgeMs) {
        ++staleFrames;
      } else {
        xSemaphoreTake(jpegLock, portMAX_DELAY);
        memcpy(latestJpeg, frame->buf, frame->len);
        latestLength = frame->len;
        latestTimestampUs = timestampUs;
        xSemaphoreGive(jpegLock);
        ++framesCaptured;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(captureIntervalMs));
  }
}

esp_err_t serveFrame(httpd_req_t* request) {
  size_t length = 0;
  uint32_t ageMs = 0;
  if (xSemaphoreTake(jpegLock, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (latestLength != 0) {
      ageMs = frameAgeMs(latestTimestampUs);
      if (ageMs <= maxFrameAgeMs) {
        length = latestLength;
        memcpy(outgoingJpeg, latestJpeg, length);
      }
    }
    xSemaphoreGive(jpegLock);
  }
  lastFrameAgeMs.store(ageMs);

  phase.store(SEND);
  const uint32_t sendStarted = millis();
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  esp_err_t result;
  if (length == 0) {
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_set_type(request, "text/plain");
    result = httpd_resp_sendstr(request, "No fresh camera frame");
  } else {
    char ageHeader[16];
    snprintf(ageHeader, sizeof(ageHeader), "%lu", (unsigned long)ageMs);
    httpd_resp_set_hdr(request, "X-Frame-Age-Ms", ageHeader);
    httpd_resp_set_type(request, "image/jpeg");
    result = httpd_resp_send(request, reinterpret_cast<const char*>(outgoingJpeg), length);
    if (result == ESP_OK) ++framesSent;
  }
  lastSendMs.store(millis() - sendStarted);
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

  httpd_uri_t ping = {};
  ping.uri = "/ping";
  ping.method = HTTP_GET;
  ping.handler = servePing;

  error = httpd_register_uri_handler(server, &root);
  if (error == ESP_OK) error = httpd_register_uri_handler(server, &image);
  if (error == ESP_OK) error = httpd_register_uri_handler(server, &ping);
  if (error != ESP_OK) httpd_stop(server);
  return error;
}

constexpr uint32_t pingIntervalMs = 2000;
constexpr uint32_t pingTimeoutMs = 1000;

void onPingSuccess(esp_ping_handle_t session, void*) {
  uint32_t roundTripMs = 0;
  esp_ping_get_profile(session, ESP_PING_PROF_TIMEGAP,
                       &roundTripMs, sizeof(roundTripMs));
  Serial.printf("[%lu ms] PING OK: %lu ms | RSSI: %ld dBm\n",
                (unsigned long)millis(), (unsigned long)roundTripMs,
                (long)WiFi.RSSI());
}

void onPingTimeout(esp_ping_handle_t, void*) {
  const auto status = WiFi.status();
  Serial.printf("[%lu ms] PING TIMEOUT: %lu ms | Wi-Fi status: %d",
                (unsigned long)millis(), (unsigned long)pingTimeoutMs, (int)status);
  if (status == WL_CONNECTED) {
    Serial.printf(" | RSSI: %ld dBm", (long)WiFi.RSSI());
  }
  Serial.println();
}

void startGatewayPing(const IPAddress& gateway) {
  const String gatewayText = gateway.toString();
  esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
  if (!ipaddr_aton(gatewayText.c_str(), &config.target_addr)) {
    Serial.println("Hibas atjarocim.");
    return;
  }
  config.count = ESP_PING_COUNT_INFINITE;
  config.interval_ms = pingIntervalMs;
  config.timeout_ms = pingTimeoutMs;

  esp_ping_callbacks_t callbacks = {};
  callbacks.on_ping_success = onPingSuccess;
  callbacks.on_ping_timeout = onPingTimeout;

  esp_ping_handle_t pingSession = nullptr;
  esp_err_t error = esp_ping_new_session(&config, &callbacks, &pingSession);
  if (error == ESP_OK) {
    error = esp_ping_start(pingSession);
    if (error == ESP_OK) {
      Serial.printf("Ping cel: %s\n", gatewayText.c_str());
      return;
    }
    esp_ping_delete_session(pingSession);
  }
  Serial.printf("Ping inditasi hiba: %s\n", esp_err_to_name(error));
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
  Serial.printf("[CAM] XCLK: %lu Hz\n", (unsigned long)camera.xclk_freq_hz);
  esp_err_t error = esp_camera_init(&camera);
  if (error != ESP_OK) {
    phase.store(CAMERA_ERROR);
    Serial.printf("[BOOT] Camera init failed: 0x%x\n", (unsigned)error);
    return;
  }

  phase.store(WIFI_CONNECT);
  IPAddress cameraAddress;
  if (directWifiTest) {
    WiFi.mode(WIFI_AP);
    char passphrase[17];
    snprintf(passphrase, sizeof(passphrase), "%08lx%08lx",
             (unsigned long)esp_random(), (unsigned long)esp_random());
    if (!WiFi.softAP("ESP32-CAM-teszt", passphrase, directWifiChannel)) {
      phase.store(SERVER_ERROR);
      Serial.println("[BOOT] Direct Wi-Fi start failed");
      return;
    }
    cameraAddress = WiFi.softAPIP();
    Serial.printf("[BOOT] diagnostics=v10 mode=AP channel=%u SSID=ESP32-CAM-teszt password=%s\n",
                  (unsigned)directWifiChannel, passphrase);
  } else {
    WiFi.mode(WIFI_STA);
    const bool sleepDisabled = WiFi.setSleep(false);
    Serial.printf("[BOOT] diagnostics=v10 mode=STA wifi_sleep_disabled=%s\n",
                  sleepDisabled ? "yes" : "no");
    WiFi.setAutoReconnect(true);
    WiFi.begin(wifiName, wifiPassword);
    while (WiFi.status() != WL_CONNECTED) delay(250);
    cameraAddress = WiFi.localIP();
    startGatewayPing(WiFi.gatewayIP());
  }

  jpegLock = xSemaphoreCreateMutex();
  if (jpegLock == nullptr ||
      xTaskCreate(captureSnapshots, "snapshots", 4096, nullptr, 1, nullptr) != pdPASS) {
    phase.store(CAMERA_ERROR);
    if (jpegLock != nullptr) {
      vSemaphoreDelete(jpegLock);
      jpegLock = nullptr;
    }
    esp_camera_deinit();
    Serial.println("[BOOT] Snapshot task or mutex creation failed");
    return;
  }

  phase.store(IDLE);
  error = startServer();
  if (error != ESP_OK) {
    phase.store(SERVER_ERROR);
    Serial.printf("[BOOT] HTTP server start failed: 0x%x\n", (unsigned)error);
    return;
  }
  Serial.print("Kamera címe: http://");
  Serial.println(cameraAddress);
}

void loop() {
  delay(1000);
}
