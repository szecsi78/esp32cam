#include <WiFi.h>
#include "img_converters.h"
#include "meter_ocr.h"
#include "esp32-hal-rgb-led.h"
#include <Preferences.h>
#include <ArduinoOTA.h>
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
#include "freertos/queue.h"
#include "halozat_or.h"

// Set false to use the saved router credentials on startup.
constexpr bool directWifi = false;
constexpr uint8_t rgbLedPin = 48;
constexpr uint8_t whiteLedLevel = 32;
constexpr char apSsid[] = "ESP32-CAM-teszt";
// Set false to observe Wi-Fi drops undisturbed (no forced reconnect/restart).
constexpr bool networkWatchdog = true;

// Network watchdog: the core's auto-reconnect alone does not recover from every
// disconnect reason, nor from a link that is up but passes no traffic.
// Traffic proof = a gateway ping reply (written by the ping task).
halozat::Beallitas watchdogConfig;
halozat::Allapot watchdogState;
bool watchdogEnabled = false;  // Only with saved router credentials and !directWifi.
bool apOn = false;
uint32_t forcedReconnects = 0;
portMUX_TYPE pingProofLock = portMUX_INITIALIZER_UNLOCKED;
esp_ping_handle_t proofSession = nullptr;
uint32_t lastPingReplyMs = 0;
bool anyPingReply = false;
esp_ping_handle_t gatewayPingSession = nullptr;
IPAddress pingGateway;
RTC_NOINIT_ATTR uint32_t rtcMagic;
RTC_NOINIT_ATTR uint8_t rtcBackoff;  // Consecutive watchdog restarts (survives soft reset).
constexpr uint32_t rtcMagicValue = 0x4B414D31;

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
bool otaStarted = false;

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
constexpr uint32_t fastCaptureIntervalMs = 1000;
constexpr uint32_t slowCaptureIntervalMs = 10000;
std::atomic<uint32_t> captureIntervalMs{fastCaptureIntervalMs};
TaskHandle_t captureTask = nullptr;
constexpr uint8_t testRunCount = 6;
constexpr uint8_t fastPingCount = 5;
constexpr uint32_t fastPingLimitMs = 30;
constexpr uint32_t testDeadlineMs = 240000;
constexpr uint32_t pingFailure = UINT32_MAX;

struct RunResult {
  uint32_t periodMs;
  uint32_t recoveryMs;
  uint16_t pings;
  uint16_t timeouts;
  bool badStart;
  bool recovered;
};
struct TestRun {
  bool active;
  uint8_t completed;
  RunResult results[testRunCount];
};
struct PingSample {
  uint32_t atMs;
  uint32_t rttMs;
};
TestRun testRun{};
RunResult currentRun{};
QueueHandle_t testPings = nullptr;
uint8_t fastStreak = 0;
constexpr size_t vgaJpegCapacity = 64 * 1024;
constexpr size_t qvgaJpegCapacity = 24 * 1024;
size_t jpegCapacity = 0;
SemaphoreHandle_t jpegLock = nullptr;
uint8_t* latestJpeg = nullptr;
uint8_t* outgoingJpeg = nullptr; // Used only by the single HTTP server task.
size_t latestLength = 0;
int latestWidth = 0;
int latestHeight = 0;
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
<title>ESP32-S3 kamerateszt v19</title>
<h1>ESP32-S3 kamerakép</h1>
<p><a href="/leolvasas">Vízóra leolvasása</a></p>
<p><a href="/config">Wi-Fi és hálózati feltöltés</a></p>
<p>Diagnosztika v19 · <span id="resolution">időzített mintavétel</span></p>
<p id="status" role="status">Első kép letöltése…</p>
<img id="camera" alt="Kamerakép" hidden>
<script>
  const camera = document.getElementById('camera');
  const statusLine = document.getElementById('status');
  camera.onload = () => {
    document.getElementById('resolution').textContent =
      camera.naturalWidth + ' × ' + camera.naturalHeight;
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
  // Retain the single driver buffer until the next sample.
  camera_fb_t* frame = nullptr;
  for (;;) {
    const uint32_t periodMs = captureIntervalMs.load();
    const int64_t startedUs = esp_timer_get_time();
    if (frame) esp_camera_fb_return(frame);

    captureBusy.store(true);
    const int64_t captureStartUs = esp_timer_get_time();
    frame = esp_camera_fb_get();
    const int64_t captureEndUs = esp_timer_get_time();
    const uint32_t captureUs = captureEndUs - captureStartUs;
    lastCaptureMs.store(captureUs / 1000);
    captureBusy.store(false);

    int64_t copyStartUs = 0;
    uint32_t copyUs = 0;
    const size_t size = frame ? frame->len : 0;
    const char* result = "ok";
    if (size == 0 || size > jpegCapacity) {
      ++captureErrors;
      result = "invalid";
    } else {
      const int64_t timestampUs = int64_t(frame->timestamp.tv_sec) * 1000000
                                + frame->timestamp.tv_usec;
      if (frameAgeMs(timestampUs) > maxFrameAgeMs) {
        ++staleFrames;
        result = "stale";
      } else {
        xSemaphoreTake(jpegLock, portMAX_DELAY);
        copyStartUs = esp_timer_get_time();
        memcpy(latestJpeg, frame->buf, size);
        copyUs = esp_timer_get_time() - copyStartUs;
        latestLength = size;
        latestWidth = frame->width;
        latestHeight = frame->height;
        latestTimestampUs = timestampUs;
        xSemaphoreGive(jpegLock);
        ++framesCaptured;
      }
    }
    Serial.printf("[CAM] period_ms=%lu capture_start_us=%lld capture_us=%lu "
                  "copy_start_us=%lld copy_us=%lu bytes=%u result=%s\n",
                  (unsigned long)periodMs, (long long)captureStartUs,
                  (unsigned long)captureUs, (long long)copyStartUs,
                  (unsigned long)copyUs, (unsigned)size, result);

    const uint32_t elapsedMs = (esp_timer_get_time() - startedUs) / 1000;
    const uint32_t waitMs = elapsedMs < periodMs ? periodMs - elapsedMs : 1;
    const TickType_t waitTicks = pdMS_TO_TICKS(waitMs);
    ulTaskNotifyTake(pdTRUE, waitTicks ? waitTicks : 1);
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
<p>Közvetlen módban a mentett hálózat akkor lesz aktív, ha a programban a directWifi beállítás false.</p>
<button id="scan">Hálózatok keresése</button>
<form id="wifi">
  <p><label>Elérhető hálózatok <select id="networks"><option value="">Indíts keresést</option></select></label></p>
  <p><label>Hálózat neve <input id="ssid" required></label></p>
  <p><label>Jelszó <input id="password" type="password" autocomplete="new-password"></label></p>
  <button>Mentés és újraindítás</button>
</form>
<h2>Hálózati feltöltés</h2>
<p>Az Arduino IDE Eszközök → Port menüjében válaszd az esp32-cam hálózati portot, majd kattints a Feltöltés gombra.</p>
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

static const char meterPage[] = R"HTML(
<!doctype html>
<html lang="hu">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Vízóra leolvasása v2</title>
<h1>Vízóra leolvasása v2</h1>
<p><a href="/">Kamerakép</a></p>
<p>Keretbe húzással jelöld ki az öt számjegyet. A m³ felirat és a számsor felső és alsó keretvonala maradjon a kijelölésen kívül.</p>
<p><label><input id="mirror" type="checkbox" checked> Tükrözött a kamerakép</label></p>
<p><button id="sample">Új minta</button> <button id="read" disabled>Friss kép leolvasása</button></p>
<style>
canvas { max-width: 100%; height: auto; touch-action: none; }
output { display: block; font-size: 1.4rem; margin-block: .6rem; }
</style>
<canvas id="view" width="640" height="480" aria-label="Kamerakép és kijelölés"></canvas>
<output id="result" aria-live="polite"></output>
<script>
  const byId = id => document.getElementById(id);
  const canvas = byId('view');
  const ctx = canvas.getContext('2d');
  const result = byId('result');
  const readButton = byId('read');
  let sample, start, roi, pending = false;
  function refreshSelection() {
    if (!sample) return;
    ctx.drawImage(sample, 0, 0);
    if (!roi) return;
    ctx.strokeStyle = '#ffcc00';
    ctx.lineWidth = 2;
    ctx.strokeRect(roi.x, roi.y, roi.w, roi.h);
  }
  function point(event) {
    const box = canvas.getBoundingClientRect();
    return {
      x: Math.max(0, Math.min(canvas.width, Math.round((event.clientX - box.left) * canvas.width / box.width))),
      y: Math.max(0, Math.min(canvas.height, Math.round((event.clientY - box.top) * canvas.height / box.height)))
    };
  }
  canvas.onpointerdown = event => {
    if (!sample || pending) return;
    canvas.setPointerCapture(event.pointerId);
    start = point(event);
    roi = null;
    readButton.disabled = true;
    refreshSelection();
  };
  canvas.onpointermove = event => {
    if (!start) return;
    const end = point(event);
    roi = {x:Math.min(start.x,end.x),y:Math.min(start.y,end.y),
           w:Math.abs(start.x-end.x),h:Math.abs(start.y-end.y)};
    refreshSelection();
  };
  canvas.onpointerup = event => {
    if (!start) return;
    canvas.onpointermove(event);
    start = null;
    readButton.disabled = roi.w < 40 || roi.h < 10;
  };
  canvas.onpointercancel = () => { start = null; roi = null; readButton.disabled = true; refreshSelection(); };
  async function loadSample() {
    start = null;
    pending = true;
    byId('sample').disabled = true;
    readButton.disabled = true;
    result.textContent = 'Képminta letöltése…';
    try {
      const response = await fetch('/kep', {cache:'no-store'});
      if (!response.ok) throw new Error('Nincs elérhető friss kép.');
      const bitmap = await createImageBitmap(await response.blob());
      if (sample) sample.close();
      sample = bitmap;
      if (canvas.width !== bitmap.width || canvas.height !== bitmap.height) roi = null;
      canvas.width = bitmap.width;
      canvas.height = bitmap.height;
      refreshSelection();
      result.textContent = '';
    } catch (error) {
      result.textContent = error.message;
    } finally {
      pending = false;
      byId('sample').disabled = false;
      readButton.disabled = !roi || roi.w < 40 || roi.h < 10;
    }
  }
  byId('sample').onclick = loadSample;
  readButton.onclick = async () => {
    pending = true;
    readButton.disabled = true;
    byId('sample').disabled = true;
    result.textContent = 'Leolvasás…';
    try {
      const query = new URLSearchParams({...roi, m: byId('mirror').checked ? 1 : 0});
      const response = await fetch('/meres?' + query, {cache:'no-store'});
      if (!response.ok) throw new Error(await response.text());
      const reading = await response.json();
      result.textContent = reading.certain
        ? reading.digits + ' m³'
        : 'Bizonytalan leolvasás: ' + reading.digits + '. Ellenőrizd a kijelölést és az élességet.';
    } catch (error) {
      result.textContent = error.message;
    } finally {
      pending = false;
      readButton.disabled = false;
      byId('sample').disabled = false;
    }
  };
  loadSample();
</script>
</html>
)HTML";

esp_err_t serveMeterPage(httpd_req_t* request) {
  httpd_resp_set_type(request, "text/html; charset=utf-8");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_send(request, meterPage, HTTPD_RESP_USE_STRLEN);
}

esp_err_t readMeter(httpd_req_t* request) {
  char query[80];
  meter_ocr::Rect roi{};
  int mirror = 0, consumed = 0;
  if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
      sscanf(query, "x=%3d&y=%3d&w=%3d&h=%3d&m=%1d%n",
             &roi.x, &roi.y, &roi.w, &roi.h, &mirror, &consumed) != 5 ||
      query[consumed] != '\0' || roi.x < 0 || roi.y < 0 || roi.w < 40 || roi.h < 10 ||
      (mirror != 0 && mirror != 1)) {
    return replyText(request, "400 Bad Request", "Jelöld ki az öt számjegyet.");
  }

  size_t length = 0;
  int width = 0, height = 0;
  if (jpegLock != nullptr && xSemaphoreTake(jpegLock, pdMS_TO_TICKS(20)) == pdTRUE) {
    if (latestLength && frameAgeMs(latestTimestampUs) <= maxFrameAgeMs) {
      length = latestLength;
      width = latestWidth;
      height = latestHeight;
      memcpy(outgoingJpeg, latestJpeg, length);
    }
    xSemaphoreGive(jpegLock);
  }
  if (!length) return replyText(request, "503 Service Unavailable", "Nincs friss kép. Próbáld újra.");
  if (width <= 0 || width > 640 || height <= 0 || height > 480 ||
      roi.x + roi.w > width || roi.y + roi.h > height) {
    return replyText(request, "400 Bad Request", "A kijelölés kívül esik a képen. Kérj új mintát.");
  }

  uint8_t* rgb = static_cast<uint8_t*>(
      heap_caps_malloc(size_t(width) * height * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (rgb == nullptr) return replyText(request, "503 Service Unavailable", "A leolvasáshoz elérhető PSRAM szükséges.");
  const int64_t started = esp_timer_get_time();
  if (!fmt2rgb888(outgoingJpeg, length, PIXFORMAT_JPEG, rgb)) {
    free(rgb);
    return replyText(request, "500 Internal Server Error", "A JPEG dekódolása sikertelen.");
  }
  meter_ocr::Match matches[5];
  const bool certain = meter_ocr::read(rgb, width, roi, mirror != 0, matches);
  free(rgb);

  char digits[6]{};
  for (int i = 0; i < 5; ++i) digits[i] = matches[i].digit;
  const unsigned long elapsedMs = (esp_timer_get_time() - started) / 1000;
  Serial.printf("[OCR] digits=%s certain=%d decode_and_read_ms=%lu\n", digits, (int)certain, elapsedMs);
  char response[96];
  snprintf(response, sizeof(response), "{\"digits\":\"%s\",\"certain\":%s,\"ms\":%lu}",
           digits, certain ? "true" : "false", elapsedMs);
  httpd_resp_set_type(request, "application/json");
  httpd_resp_set_hdr(request, "Cache-Control", "no-store");
  return httpd_resp_sendstr(request, response);
}

esp_err_t startServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.recv_wait_timeout = 2;
  config.send_wait_timeout = 2;
  config.lru_purge_enable = true;
  config.max_uri_handlers = 8;
  config.stack_size = 12288;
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
    {"/leolvasas", HTTP_GET, serveMeterPage, nullptr},
    {"/meres", HTTP_GET, readMeter, nullptr}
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

void printRunResults() {
  for (uint8_t i = 0; i < testRun.completed; ++i) {
    const RunResult& result = testRun.results[i];
    const char* initial = result.pings < fastPingCount ? "unknown" :
                          result.badStart ? "slow" : "fast";
    Serial.printf("[TEST] run=%u period_ms=%lu initial=%s pings=%u timeouts=%u "
                  "recovered=%s recovery_ms=%lu\n",
                  (unsigned)(i + 1), (unsigned long)result.periodMs, initial,
                  (unsigned)result.pings, (unsigned)result.timeouts,
                  result.recovered ? "yes" : "no", (unsigned long)result.recoveryMs);
  }
  Serial.printf("[TEST] completed=%u/%u active=%s\n", (unsigned)testRun.completed,
                (unsigned)testRunCount, testRun.active ? "yes" : "no");
}

bool saveRunResults() {
  if (settings.putBytes("ping-test", &testRun, sizeof(testRun)) == sizeof(testRun)) return true;
  testRun.active = false;
  Serial.println("[TEST] Results could not be saved.");
  return false;
}

void restoreDefaultCapturePeriod() {
  captureIntervalMs.store(fastCaptureIntervalMs);
  if (captureTask != nullptr) xTaskNotifyGive(captureTask);
}

void finishTestRun() {
  testRun.results[testRun.completed++] = currentRun;
  testRun.active = testRun.completed < testRunCount;
  const bool saved = saveRunResults();
  printRunResults();
  if (saved && testRun.active) scheduleRestart();
  else restoreDefaultCapturePeriod();
}

void recordPing(uint32_t rttMs, uint32_t atMs) {
  if (testPings == nullptr) return;
  const PingSample sample{atMs, rttMs};
  xQueueSend(testPings, &sample, 0);
}

void processTestPings() {
  if (!testRun.active || restartPending.load()) return;
  PingSample sample{};
  while (xQueueReceive(testPings, &sample, 0) == pdTRUE) {
    ++currentRun.pings;
    if (sample.rttMs == pingFailure) ++currentRun.timeouts;
    if (sample.rttMs < fastPingLimitMs) {
      ++fastStreak;
    } else {
      fastStreak = 0;
      if (currentRun.pings <= fastPingCount) currentRun.badStart = true;
    }
    if (fastStreak >= fastPingCount) {
      currentRun.recovered = true;
      currentRun.recoveryMs = sample.atMs;
      finishTestRun();
      return;
    }
  }
  if (millis() >= testDeadlineMs) finishTestRun();
}

void onPingSuccess(esp_ping_handle_t session, void*) {
  const long long replyUs = esp_timer_get_time();
  uint32_t roundTripMs = 0;
  esp_ping_get_profile(session, ESP_PING_PROF_TIMEGAP,
                       &roundTripMs, sizeof(roundTripMs));
  recordPing(roundTripMs, uint32_t(replyUs / 1000));
  portENTER_CRITICAL(&pingProofLock);
  if (proofSession == session) {
    lastPingReplyMs = uint32_t(replyUs / 1000);
    anyPingReply = true;
  }
  portEXIT_CRITICAL(&pingProofLock);
  Serial.printf("[PING] reply_us=%lld rtt_ms=%lu rssi_dbm=%ld\n",
                replyUs, (unsigned long)roundTripMs,
                (long)WiFi.RSSI());
}

void onPingTimeout(esp_ping_handle_t, void*) {
  const long long callbackUs = esp_timer_get_time();
  recordPing(pingFailure, uint32_t(callbackUs / 1000));
  const auto status = WiFi.status();
  Serial.printf("[PING] timeout_us=%lld limit_ms=%lu wifi=%d rssi_dbm=%ld\n",
                callbackUs, (unsigned long)pingTimeoutMs, (int)status,
                status == WL_CONNECTED ? (long)WiFi.RSSI() : 0L);
}

void resetPingProof(esp_ping_handle_t session) {
  portENTER_CRITICAL(&pingProofLock);
  proofSession = session;
  lastPingReplyMs = 0;
  anyPingReply = false;
  portEXIT_CRITICAL(&pingProofLock);
}

bool startGatewayPing(const IPAddress& gateway) {
  const String gatewayText = gateway.toString();
  esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
  if (!ipaddr_aton(gatewayText.c_str(), &config.target_addr)) {
    Serial.println("Hibas atjarocim.");
    return false;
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
    resetPingProof(pingSession);
    error = esp_ping_start(pingSession);
    if (error == ESP_OK) {
      gatewayPingSession = pingSession;
      pingGateway = gateway;
      Serial.printf("Ping cel: %s\n", gatewayText.c_str());
      return true;
    }
    resetPingProof(nullptr);
    esp_ping_delete_session(pingSession);
  }
  Serial.printf("Ping inditasi hiba: %s\n", esp_err_to_name(error));
  return false;
}

void updateGatewayPing(bool connected) {
  static uint32_t nextAttemptMs = 0;
  const IPAddress gateway = connected ? WiFi.gatewayIP() : IPAddress(0, 0, 0, 0);
  if (gatewayPingSession != nullptr) {
    if (gateway == pingGateway) return;
    resetPingProof(nullptr);
    esp_ping_stop(gatewayPingSession);
    esp_ping_delete_session(gatewayPingSession);
    gatewayPingSession = nullptr;
    nextAttemptMs = millis();
  }
  if (gateway == IPAddress(0, 0, 0, 0) || int32_t(millis() - nextAttemptMs) < 0) return;
  if (!startGatewayPing(gateway)) nextAttemptMs = millis() + 2000;
}

// Stops the core's own retries first: they hop channels and make the AP unusable.
bool startAccessPoint() {
  WiFi.setAutoReconnect(false);
  WiFi.disconnect();
  WiFi.mode(WIFI_AP_STA);
  apOn = WiFi.softAP(apSsid, adminPassword);
  return apOn;
}

void reconnectRouter() {
  WiFi.disconnect();
  WiFi.begin(wifiSettings.ssid, wifiSettings.password);
}

void runNetworkWatchdog() {
  static uint32_t lastStepMs = 0;
  if (!watchdogEnabled || testRun.active || restartPending.load()) return;
  if (millis() - lastStepMs < 1000) return;
  // Load the ping proof before millis(), so a reply in between cannot make
  // now - proofMs wrap around.
  portENTER_CRITICAL(&pingProofLock);
  const bool anyProof = anyPingReply;
  const uint32_t proofMs = lastPingReplyMs;
  portEXIT_CRITICAL(&pingProofLock);
  const uint32_t now = millis();
  lastStepMs = now;

  const bool up = WiFi.status() == WL_CONNECTED;
  const uint8_t apClients = apOn ? WiFi.softAPgetStationNum() : 0;
  watchdogConfig.visszalepes = rtcBackoff;
  const halozat::Teendo action = halozat::lepes(
    watchdogConfig, watchdogState,
    halozat::Bemenet{now, up, anyProof, proofMs, apClients, 0});
  if (halozat::joIdeje(watchdogState, now) > 600000) rtcBackoff = 0;
  if (action == halozat::SEMMI) return;

  if (action == halozat::UJRACSATLAKOZAS) ++forcedReconnects;
  Serial.printf("[NET] action=%s wifi=%d proof_age_s=%ld backoff=%u reconnects=%lu\n",
                halozat::nev(action), (int)up,
                anyProof ? (long)((now - proofMs) / 1000) : -1L, (unsigned)rtcBackoff,
                (unsigned long)forcedReconnects);
  switch (action) {
    case halozat::UJRACSATLAKOZAS:
      reconnectRouter();
      break;
    case halozat::AP_BE:
      if (startAccessPoint()) {
        Serial.printf("[NET] Setup AP: %s -> http://%s/config\n", apSsid,
                      WiFi.softAPIP().toString().c_str());
      } else {
        Serial.println("[NET] Access point start failed.");
      }
      // The watchdog keeps retrying the router while nobody is on the AP.
      break;
    case halozat::AP_KI:
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      WiFi.setAutoReconnect(true);
      apOn = false;
      break;
    case halozat::UJRAINDITAS_HALOZAT:
      if (rtcBackoff < 250) ++rtcBackoff;
      scheduleRestart();
      break;
    default:
      break;
  }
}

void setup() {
  Serial.begin(115200);
  rgbLedWrite(rgbLedPin, whiteLedLevel, whiteLedLevel, whiteLedLevel);
  delay(1000);
  const esp_reset_reason_t resetReason = esp_reset_reason();
  if (rtcMagic != rtcMagicValue || resetReason == ESP_RST_POWERON ||
      resetReason == ESP_RST_BROWNOUT) {
    rtcMagic = rtcMagicValue;
    rtcBackoff = 0;
  }
  Serial.printf("[BOOT] reset_reason=%d PSRAM=%lu bytes net_backoff=%u\n",
                (int)resetReason, (unsigned long)ESP.getPsramSize(), (unsigned)rtcBackoff);

  if (xTaskCreate(heartbeat, "heartbeat", 4096, nullptr, 2, nullptr) != pdPASS) {
    Serial.println("[BOOT] Heartbeat task creation failed");
  }

  WiFi.persistent(false);
  if (!settings.begin("esp-cam", false)) {
    Serial.println("[BOOT] Preferences open failed.");
    return;
  }
  if (settings.getBytesLength("ping-test") == sizeof(testRun)) {
    settings.getBytes("ping-test", &testRun, sizeof(testRun));
    if (testRun.completed >= testRunCount) testRun.active = false;
  }
  if (testRun.active) {
    currentRun.periodMs = (testRun.completed % 2 == 0) ?
                          fastCaptureIntervalMs : slowCaptureIntervalMs;
    captureIntervalMs.store(currentRun.periodMs);
    testPings = xQueueCreate(16, sizeof(PingSample));
    if (testPings == nullptr) {
      testRun.active = false;
      saveRunResults();
      Serial.println("[TEST] Ping queue allocation failed.");
    } else {
      Serial.printf("[TEST] starting run=%u/%u period_ms=%lu\n",
                    (unsigned)(testRun.completed + 1), (unsigned)testRunCount,
                    (unsigned long)currentRun.periodMs);
    }
  }
  Serial.println("[TEST] Send a to start, x to stop, r to print results.");
  if (settings.getBytesLength("wifi") == sizeof(wifiSettings)) {
    settings.getBytes("wifi", &wifiSettings, sizeof(wifiSettings));
    wifiSettings.ssid[32] = 0;
    wifiSettings.password[64] = 0;
  }
  String password = settings.getString("admin", "");
  if (password.length() != 16) {
    WiFi.mode(WIFI_STA);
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
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);

  constexpr uint32_t wifiConnectTimeoutMs = 30000;
  if (!directWifi && wifiSettings.ssid[0]) {
    const uint32_t started = millis();
    WiFi.begin(wifiSettings.ssid, wifiSettings.password);
    while (WiFi.status() != WL_CONNECTED && millis() - started < wifiConnectTimeoutMs) {
      delay(250);
    }
    Serial.printf("[Wi-Fi] STA startup: %lu ms | status=%d\n",
                  (unsigned long)(millis() - started), (int)WiFi.status());
  }

  // Without the watchdog a router that boots slower than the ESP (e.g. after a
  // power cut) would leave the setup AP running until a manual reset.
  watchdogEnabled = networkWatchdog && !directWifi && wifiSettings.ssid[0];
  if (!directWifi && WiFi.status() == WL_CONNECTED) {
    Serial.println("[BOOT] v19 | Wi-Fi mode=STA");
  } else {
    // Keep station support for scans, but stop the core's connection attempts in
    // setup mode; the watchdog retries the router while nobody is on the AP.
    if (!startAccessPoint()) {
      phase.store(SERVER_ERROR);
      Serial.println("[BOOT] Access point start failed.");
      return;
    }
    watchdogState.apBe = true;  // So the watchdog turns it off once the router works.
    Serial.printf("[BOOT] v19 | Wi-Fi mode=%s | SSID=%s | admin password: %s\n",
                  directWifi ? "direct AP" : "setup AP", apSsid, adminPassword);
    Serial.print("Konfiguráció: http://");
    Serial.print(WiFi.softAPIP());
    Serial.println("/config");
  }

  ArduinoOTA.setHostname("esp32-cam");
  ArduinoOTA.setPassword(adminPassword);
  ArduinoOTA.onStart([]() { Serial.println("[OTA] Upload started."); });
  ArduinoOTA.onEnd([]() { Serial.println("[OTA] Upload complete."); });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("[OTA] Error: %u\n", (unsigned)error);
  });
  ArduinoOTA.begin();
  otaStarted = true;
  Serial.println("[OTA] Arduino IDE network port: esp32-cam");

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
          xTaskCreate(captureSnapshots, "snapshots", 4096, nullptr, 1, &captureTask) == pdPASS) {
        Serial.printf("[CAM] Resolution: %s\n", useVga ? "640x480" : "320x240");
        Serial.println("[CAM] Send 1 for 1 s or 0 for 10 s between captures.");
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
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected && !wasConnected) {
    Serial.printf("[Wi-Fi] BSSID=%s channel=%ld RSSI=%ld dBm\n",
                  WiFi.BSSIDstr().c_str(), (long)WiFi.channel(), (long)WiFi.RSSI());
    Serial.print("Router felőli konfiguráció: http://");
    Serial.print(WiFi.localIP());
    Serial.println("/config");
  }
  wasConnected = connected;
  updateGatewayPing(connected);
  while (Serial.available()) {
    const int command = Serial.read();
    if (command == 'r') {
      printRunResults();
    } else if (command == 'x' && testRun.active) {
      testRun.active = false;
      if (saveRunResults()) restartPending.store(false);
      restoreDefaultCapturePeriod();
      printRunResults();
    } else if (command == 'a' && !testRun.active && !restartPending.load()) {
      if (captureTask == nullptr || !connected) {
        Serial.println("[TEST] Camera and router connection required.");
      } else {
        testRun = {};
        testRun.active = true;
        if (saveRunResults()) scheduleRestart();
      }
    } else if (!testRun.active && captureTask != nullptr && (command == '1' || command == '0')) {
      const uint32_t period = command == '1' ? fastCaptureIntervalMs : slowCaptureIntervalMs;
      captureIntervalMs.store(period);
      Serial.printf("[CAM] changed_us=%lld period_ms=%lu\n",
                    (long long)esp_timer_get_time(), (unsigned long)period);
      xTaskNotifyGive(captureTask);
    }
  }
  processTestPings();
  runNetworkWatchdog();
  if (restartPending.load() && int32_t(millis() - restartAt.load()) >= 0) ESP.restart();
  if (otaStarted && !restartPending.load()) ArduinoOTA.handle();
  delay(10);
}
