#include <WiFi.h>
#include <Preferences.h>
#include <Update.h>
#include "esp_ota_ops.h"
#include "mbedtls/base64.h"
#include "esp_camera.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"
#include <atomic>
#include <cstring>
#include "freertos/semphr.h"

struct WifiSettings {
  char ssid[33];
  char password[65];
};
WifiSettings wifiSettings{};
Preferences settings;
char adminPassword[17];
char expectedAuthorization[64];
std::atomic<bool> restartPending{false};
std::atomic<uint32_t> restartAt{0};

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
constexpr size_t vgaJpegCapacity = 64 * 1024;
constexpr size_t qvgaJpegCapacity = 24 * 1024;
size_t jpegCapacity = 0;
SemaphoreHandle_t jpegLock = nullptr;
uint8_t* latestJpeg = nullptr;
uint8_t* outgoingJpeg = nullptr; // Used only by the single HTTP server task.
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

camera_config_t cameraConfig(bool useVga) {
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
  camera.frame_size = useVga ? FRAMESIZE_VGA : FRAMESIZE_QVGA;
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
<title>ESP32-S3 kamerateszt v12</title>
<h1>ESP32-S3 kamerakép</h1>
<p><a href="/config">Wi-Fi beállítások és firmware-frissítés</a></p>
<p>Diagnosztika v12 · <span id="resolution">1 kép/mp</span></p>
<p id="status" role="status">Első kép letöltése…</p>
<img id="camera" alt="Kamerakép" hidden>
<script>
  const camera = document.getElementById('camera');
  const statusLine = document.getElementById('status');
  camera.onload = () => {
    document.getElementById('resolution').textContent =
      camera.naturalWidth + ' × ' + camera.naturalHeight + ' · 1 kép/mp';
  };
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
  if (jpegLock == nullptr) {
    httpd_resp_set_status(request, "503 Service Unavailable");
    return httpd_resp_sendstr(request, "Camera unavailable");
  }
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

static const char configPage[] = R"HTML(
<!doctype html>
<html lang="hu">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ESP32-CAM beállítások</title>
<h1>ESP32-CAM beállítások</h1>
<p><a href="/">Kamerakép</a></p>
<h2>Wi-Fi</h2>
<button id="scan">Hálózatok keresése</button>
<form id="wifi">
  <p><label>Elérhető hálózatok <select id="networks"><option value="">Indíts keresést</option></select></label></p>
  <p><label>Hálózat neve <input id="ssid" required></label></p>
  <p><label>Jelszó <input id="password" type="password" autocomplete="new-password"></label></p>
  <button>Mentés és újraindítás</button>
</form>
<h2>Firmware-frissítés</h2>
<form id="ota">
  <p><label>Alkalmazásfájl (.bin) <input id="firmware" type="file" accept=".bin" required></label></p>
  <button>Feltöltés és újraindítás</button>
</form>
<p id="status" role="status"></p>
<script>
  const byId = id => document.getElementById(id);
  const statusLine = byId('status');
  async function run(button, action) {
    button.disabled = true;
    try { await action(); }
    catch (error) { statusLine.textContent = error.message; }
    finally { button.disabled = false; }
  }
  async function post(url, body) {
    const response = await fetch(url, {
      method: 'POST', body,
      headers: {'Content-Type': 'application/octet-stream', 'X-ESP-Config': '1'}
    });
    const message = await response.text();
    if (!response.ok) throw new Error(message || 'HTTP ' + response.status);
    statusLine.textContent = message;
  }
  byId('networks').onchange = event => {
    if (event.target.value) byId('ssid').value = event.target.value;
  };
  byId('scan').onclick = event => run(event.currentTarget, async () => {
    statusLine.textContent = 'Hálózatok keresése…';
    for (let attempt = 0; attempt < 20; ++attempt) {
      const response = await fetch('/config/scan', {cache: 'no-store'});
      if (response.status === 202) {
        await new Promise(resolve => setTimeout(resolve, 750));
        continue;
      }
      if (!response.ok) throw new Error(await response.text());
      const names = (await response.text()).split('\n').filter(Boolean);
      byId('networks').replaceChildren(...['', ...new Set(names)].map(name => {
        const option = document.createElement('option');
        option.value = name;
        option.textContent = name || 'Válassz hálózatot';
        return option;
      }));
      statusLine.textContent = names.length
        ? 'Válassz a listából, vagy írd be a hálózat nevét.'
        : 'Nem található hálózat. A nevet kézzel is beírhatod.';
      return;
    }
    throw new Error('A keresés időtúllépést ért el.');
  });
  byId('wifi').onsubmit = event => {
    event.preventDefault();
    run(event.submitter, async () => {
      const encoder = new TextEncoder();
      const ssid = encoder.encode(byId('ssid').value);
      const password = encoder.encode(byId('password').value);
      if (!ssid.length || ssid.length > 32 || password.length > 64)
        throw new Error('A hálózatnév legfeljebb 32, a jelszó 64 bájt lehet.');
      await post('/config/wifi', new Blob([Uint8Array.of(ssid.length), ssid, password]));
    });
  };
  byId('ota').onsubmit = event => {
    event.preventDefault();
    run(event.submitter, async () => {
      statusLine.textContent = 'Firmware feltöltése, ne kapcsold ki az ESP-t…';
      await post('/config/ota', byId('firmware').files[0]);
    });
  };
</script>
</html>
)HTML";

esp_err_t replyText(httpd_req_t* request, const char* status, const char* body) {
  httpd_resp_set_status(request, status);
  httpd_resp_set_type(request, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, body);
}

bool configAuthorized(httpd_req_t* request) {
  char auth[64];
  if (httpd_req_get_hdr_value_str(request, "Authorization", auth, sizeof(auth)) == ESP_OK &&
      strcmp(auth, expectedAuthorization) == 0) return true;
  httpd_resp_set_hdr(request, "WWW-Authenticate", "Basic realm=\"ESP32-CAM\"");
  replyText(request, "401 Unauthorized", "Bejelentkezés szükséges.");
  return false;
}

bool configWriteAllowed(httpd_req_t* request) {
  if (!configAuthorized(request)) return false;
  if (restartPending.load()) {
    replyText(request, "409 Conflict", "Az ESP újraindítása folyamatban van.");
    return false;
  }
  char header[4];
  if (httpd_req_get_hdr_value_str(request, "X-ESP-Config", header, sizeof(header)) == ESP_OK &&
      strcmp(header, "1") == 0) return true;
  replyText(request, "403 Forbidden", "A művelet a konfigurációs oldalról indítható.");
  return false;
}

esp_err_t serveConfig(httpd_req_t* request) {
  if (!configAuthorized(request)) return ESP_OK;
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, configPage, HTTPD_RESP_USE_STRLEN);
}

esp_err_t scanWifi(httpd_req_t* request) {
  if (!configAuthorized(request)) return ESP_OK;
  int16_t count = WiFi.scanComplete();
  if (count == WIFI_SCAN_FAILED) count = WiFi.scanNetworks(true);
  if (count == WIFI_SCAN_RUNNING) return replyText(request, "202 Accepted", "");
  if (count < 0) return replyText(request, "503 Service Unavailable", "A keresés nem indult el.");

  String names;
  for (int16_t i = 0; i < count; ++i) {
    const String name = WiFi.SSID(i);
    if (name.length() && name.indexOf('\n') < 0 && name.indexOf('\r') < 0) {
      names += name;
      names += '\n';
    }
  }
  WiFi.scanDelete();
  return replyText(request, "200 OK", names.c_str());
}

void scheduleRestart() {
  restartAt.store(millis() + 1500);
  restartPending.store(true);
}

esp_err_t saveWifi(httpd_req_t* request) {
  if (!configWriteAllowed(request)) return ESP_FAIL;
  uint8_t body[97];
  const size_t size = request->content_len;
  if (size < 2 || size > sizeof(body)) {
    replyText(request, "400 Bad Request", "Érvénytelen Wi-Fi-adatok.");
    return ESP_FAIL;
  }
  size_t received = 0;
  while (received < size) {
    const int n = httpd_req_recv(request, reinterpret_cast<char*>(body + received), size - received);
    if (n <= 0) return ESP_FAIL;
    received += n;
  }
  const size_t ssidLength = body[0];
  if (!ssidLength || ssidLength > 32 || ssidLength > size - 1 ||
      size - 1 - ssidLength > 64 || memchr(body + 1, 0, size - 1)) {
    return replyText(request, "400 Bad Request", "Érvénytelen hálózatnév vagy jelszó.");
  }
  const size_t passwordLength = size - 1 - ssidLength;
  if (passwordLength > 0 && passwordLength < 8) {
    return replyText(request, "400 Bad Request", "A Wi-Fi-jelszó legyen legalább 8 bájt.");
  }
  WifiSettings next{};
  memcpy(next.ssid, body + 1, ssidLength);
  memcpy(next.password, body + 1 + ssidLength, passwordLength);
  if (settings.putBytes("wifi", &next, sizeof(next)) != sizeof(next)) {
    return replyText(request, "500 Internal Server Error", "A mentés nem sikerült.");
  }
  const esp_err_t result = replyText(request, "200 OK", "Mentve. Az ESP újraindul.");
  scheduleRestart();
  return result;
}

esp_err_t uploadFirmware(httpd_req_t* request) {
  if (!configWriteAllowed(request)) return ESP_FAIL;
  const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
  const size_t size = request->content_len;
  if (partition == nullptr || size == 0 || size > partition->size) {
    replyText(request, "400 Bad Request", "Nincs megfelelő méretű OTA-partíció, vagy hibás a fájlméret.");
    return ESP_FAIL;
  }
  if (!Update.begin(size, U_FLASH)) {
    replyText(request, "500 Internal Server Error", "Az OTA-frissítés nem indult el.");
    return ESP_FAIL;
  }
  uint8_t chunk[1024];
  size_t remaining = size;
  while (remaining > 0) {
    const size_t limit = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
    const int n = httpd_req_recv(request, reinterpret_cast<char*>(chunk), limit);
    if (n <= 0 || Update.write(chunk, n) != static_cast<size_t>(n)) {
      Update.abort();
      replyText(request, "500 Internal Server Error", "A feltöltés megszakadt. Az eredeti firmware fut tovább.");
      return ESP_FAIL;
    }
    remaining -= n;
  }
  if (!Update.end()) {
    Update.abort();
    return replyText(request, "400 Bad Request", "A firmware ellenőrzése vagy aktiválása sikertelen.");
  }
  const esp_err_t result = replyText(request, "200 OK", "Frissítés kész. Az ESP újraindul.");
  scheduleRestart();
  return result;
}

esp_err_t startServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.recv_wait_timeout = 2;
  config.send_wait_timeout = 2;
  config.lru_purge_enable = true;
  config.max_uri_handlers = 8;
  config.stack_size = 8192;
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
  const httpd_uri_t configRoutes[] = {
    {"/config", HTTP_GET, serveConfig, nullptr},
    {"/config/scan", HTTP_GET, scanWifi, nullptr},
    {"/config/wifi", HTTP_POST, saveWifi, nullptr},
    {"/config/ota", HTTP_POST, uploadFirmware, nullptr}
  };
  for (const auto& route : configRoutes) {
    if (error != ESP_OK) break;
    error = httpd_register_uri_handler(server, &route);
  }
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

  WiFi.persistent(false);
  if (!settings.begin("esp-cam", false)) {
    Serial.println("[BOOT] Preferences open failed.");
    return;
  }
  if (settings.getBytesLength("wifi") == sizeof(wifiSettings)) {
    settings.getBytes("wifi", &wifiSettings, sizeof(wifiSettings));
    wifiSettings.ssid[32] = 0;
    wifiSettings.password[64] = 0;
  }
  String password = settings.getString("admin", "");
  if (password.length() != 16) {
    WiFi.mode(WIFI_AP_STA);
    snprintf(adminPassword, sizeof(adminPassword), "%08lx%08lx",
             (unsigned long)esp_random(), (unsigned long)esp_random());
    if (settings.putString("admin", adminPassword) != 16) {
      Serial.println("[BOOT] Cannot save AP/admin password.");
      return;
    }
  } else {
    password.toCharArray(adminPassword, sizeof(adminPassword));
  }
  const String userPass = String("admin:") + adminPassword;
  unsigned char encoded[48] = {};
  size_t encodedLength = 0;
  if (mbedtls_base64_encode(encoded, sizeof(encoded), &encodedLength,
      reinterpret_cast<const unsigned char*>(userPass.c_str()), userPass.length()) != 0) return;
  snprintf(expectedAuthorization, sizeof(expectedAuthorization), "Basic %s",
           reinterpret_cast<const char*>(encoded));

  phase.store(WIFI_CONNECT);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  if (!WiFi.softAP("ESP32-CAM-teszt", adminPassword)) {
    phase.store(SERVER_ERROR);
    Serial.println("[BOOT] Access point start failed.");
    return;
  }
  Serial.printf("[BOOT] v12 | AP: ESP32-CAM-teszt | admin password: %s\n", adminPassword);
  Serial.print("Konfiguráció: http://");
  Serial.print(WiFi.softAPIP());
  Serial.println("/config");
  if (wifiSettings.ssid[0]) WiFi.begin(wifiSettings.ssid, wifiSettings.password);

  phase.store(CAMERA_INIT);
  bool useVga = psramFound();
  if (useVga) {
    jpegCapacity = vgaJpegCapacity;
    latestJpeg = static_cast<uint8_t*>(heap_caps_malloc(jpegCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    outgoingJpeg = static_cast<uint8_t*>(heap_caps_malloc(jpegCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (latestJpeg == nullptr || outgoingJpeg == nullptr) {
      free(latestJpeg);
      free(outgoingJpeg);
      useVga = false;
    }
  }
  if (!useVga) {
    jpegCapacity = qvgaJpegCapacity;
    latestJpeg = static_cast<uint8_t*>(malloc(jpegCapacity));
    outgoingJpeg = static_cast<uint8_t*>(malloc(jpegCapacity));
  }
  if (latestJpeg != nullptr && outgoingJpeg != nullptr) {
    camera_config_t camera = cameraConfig(useVga);
    const esp_err_t cameraError = esp_camera_init(&camera);
    if (cameraError == ESP_OK) {
      jpegLock = xSemaphoreCreateMutex();
      if (jpegLock != nullptr &&
          xTaskCreate(captureSnapshots, "snapshots", 4096, nullptr, 1, nullptr) == pdPASS) {
        Serial.printf("[CAM] Resolution: %s\n", useVga ? "640x480" : "320x240");
      } else {
        if (jpegLock != nullptr) vSemaphoreDelete(jpegLock);
        jpegLock = nullptr;
        esp_camera_deinit();
        Serial.println("[BOOT] Snapshot task or mutex creation failed.");
      }
    } else {
      Serial.printf("[BOOT] Camera init failed: 0x%x\n", (unsigned)cameraError);
    }
  } else {
    Serial.println("[BOOT] JPEG buffer allocation failed.");
  }
  if (jpegLock == nullptr) {
    free(latestJpeg);
    free(outgoingJpeg);
    latestJpeg = nullptr;
    outgoingJpeg = nullptr;
  }

  phase.store(jpegLock ? IDLE : CAMERA_ERROR);
  const esp_err_t error = startServer();
  if (error != ESP_OK) {
    phase.store(SERVER_ERROR);
    Serial.printf("[BOOT] HTTP server start failed: 0x%x\n", (unsigned)error);
  }
}

void loop() {
  static bool wasConnected = false;
  static bool pingStarted = false;
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !wasConnected) {
    Serial.print("Router felőli konfiguráció: http://");
    Serial.print(WiFi.localIP());
    Serial.println("/config");
    if (!pingStarted) {
      startGatewayPing(WiFi.gatewayIP());
      pingStarted = true;
    }
  }
  wasConnected = connected;
  if (restartPending.load() && int32_t(millis() - restartAt.load()) >= 0) ESP.restart();
  delay(100);
}
