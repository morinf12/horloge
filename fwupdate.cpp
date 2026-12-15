#include "fwupdate.h"
#include "prefs_cache.h"
#include "display.h"
#include <esp_heap_caps.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ArduinoJson.h>

#ifndef FW_RELEASE
#define FW_RELEASE "?"
#endif

static const char* GH_API =
  "https://api.github.com/repos/morinf12/horloge/releases/latest";

// mbedTLS keeps its record buffers (~16 KB in + 4 KB out) and handshake state
// on the heap; the stack only needs room for the call chain. 12 KB fits the
// handshake with margin (high-water mark is logged at task end).
static const uint32_t TASK_STACK = 12 * 1024;
// Below this much contiguous heap the TLS session will not fit (~17 KB record
// buffer + the 12 KB task stack). Measured: ~52 KB with the canvases freed.
static const uint32_t MIN_LARGEST_BLOCK = 32 * 1024;

static volatile FwState s_state    = FW_IDLE;
static volatile uint8_t s_progress = 0;
static volatile bool    s_busy     = false;
static char     s_latest[24]  = "";
static char     s_binUrl[256] = "";
static char     s_msg[40]     = "";
static uint32_t s_doneAt      = 0;

static void setMsg(const char* m) {
  strncpy(s_msg, m, sizeof(s_msg) - 1);
  s_msg[sizeof(s_msg) - 1] = '\0';
}

static void fail(const char* m) {
  setMsg(m);
  Serial.printf("[FWUPD] %s\n", m);
  s_state = FW_ERROR;
}

// "v1.17.2" -> 1017002 (major*1e6 + minor*1e3 + patch). -1 if unparsable.
static long parseVer(const char* s) {
  if (!s) return -1;
  if (*s == 'v' || *s == 'V') s++;
  int a = 0, b = 0, c = 0;
  if (sscanf(s, "%d.%d.%d", &a, &b, &c) < 2) return -1;
  return (long)a * 1000000L + (long)b * 1000L + c;
}

static bool wifiReady() {
  return WiFi.getMode() != WIFI_OFF && (WiFi.getMode() & WIFI_STA) &&
         WiFi.status() == WL_CONNECTED;
}

// ---- Check -------------------------------------------------------------------
static void doCheck() {
  WiFiClientSecure client;
  client.setInsecure();   // no CA bundle in this build; integrity relies on Update's checks
  HTTPClient http;
  http.useHTTP10(true);   // no chunked encoding -> stream-parse the JSON directly
  http.setTimeout(15000);
  if (!http.begin(client, GH_API)) { fail("URL GitHub invalide"); return; }
  http.setUserAgent("horloge-esp32");
  http.addHeader("Accept", "application/vnd.github+json");
  int code = http.GET();
  if (code != 200) {
    char m[40];
    snprintf(m, sizeof(m), "GitHub: code %d", code);
    http.end();
    fail(m);
    return;
  }

  JsonDocument filter;
  filter["tag_name"] = true;
  filter["assets"][0]["name"] = true;
  filter["assets"][0]["browser_download_url"] = true;
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getStream(),
                                             DeserializationOption::Filter(filter));
  http.end();
  if (err) { fail("Reponse GitHub illisible"); return; }

  const char* tag = doc["tag_name"] | "";
  strncpy(s_latest, tag, sizeof(s_latest) - 1);
  s_latest[sizeof(s_latest) - 1] = '\0';

  s_binUrl[0] = '\0';
  for (JsonObjectConst a : doc["assets"].as<JsonArrayConst>()) {
    const char* name = a["name"] | "";
    size_t n = strlen(name);
    if (n > 4 && strcmp(name + n - 4, ".bin") == 0) {
      strncpy(s_binUrl, a["browser_download_url"] | "", sizeof(s_binUrl) - 1);
      s_binUrl[sizeof(s_binUrl) - 1] = '\0';
      break;
    }
  }

  long cur = parseVer(FW_RELEASE), lat = parseVer(s_latest);
  bool newer = (lat >= 0 && cur >= 0) ? (lat > cur) : (strcmp(s_latest, FW_RELEASE) != 0);
  Serial.printf("[FWUPD] installed=%s latest=%s bin=%s\n", FW_RELEASE, s_latest, s_binUrl);

  if (!s_latest[0])        { fail("Aucune version trouvee"); return; }
  if (!newer)              { setMsg("A jour"); s_state = FW_UP_TO_DATE; return; }
  if (!s_binUrl[0])        { fail("Pas de .bin dans la version"); return; }
  setMsg("Nouvelle version!");
  s_state = FW_AVAILABLE;
}

// ---- Download + flash ----------------------------------------------------------
static void doInstall() {
  // GitHub asset URLs redirect to another host: follow by hand so each hop
  // gets a fresh connection.
  String url = s_binUrl;
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  int code = 0;
  for (int hop = 0; hop < 5; hop++) {
    http.useHTTP10(true);
    http.setTimeout(15000);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if (!http.begin(client, url)) { fail("URL firmware invalide"); return; }
    http.setUserAgent("horloge-esp32");
    const char* keys[] = { "Location" };
    http.collectHeaders(keys, 1);
    code = http.GET();
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
      url = http.header("Location");
      http.end();
      client.stop();
      if (!url.length()) { fail("Redirection vide"); return; }
      continue;
    }
    break;
  }
  if (code != 200) {
    char m[40];
    snprintf(m, sizeof(m), "Telechargement: code %d", code);
    http.end();
    fail(m);
    return;
  }

  int len = http.getSize();
  if (len <= 0) { http.end(); fail("Taille inconnue"); return; }
  if (!Update.begin(len)) {
    http.end();
    fail("Pas assez de place");
    return;
  }

  WiFiClient* stream = http.getStreamPtr();
  static uint8_t buf[2048];
  int written = 0;
  uint32_t lastData = millis();
  while (written < len) {
    size_t avail = stream->available();
    if (avail) {
      size_t n = stream->readBytes(buf, avail > sizeof(buf) ? sizeof(buf) : avail);
      if (n && Update.write(buf, n) != n) break;
      written += n;
      s_progress = (uint8_t)((uint64_t)written * 100 / len);
      lastData = millis();
    } else {
      if (!stream->connected() || millis() - lastData > 20000) break;
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  http.end();

  if (written != len) {
    Update.abort();
    fail("Telechargement interrompu");
    return;
  }
  if (!Update.end(true)) {
    fail(Update.errorString());
    return;
  }
  s_progress = 100;
  setMsg("Redemarrage...");
  s_doneAt = millis();
  s_state  = FW_DONE;
  Serial.printf("[FWUPD] flashed %d bytes\n", written);
}

static void fwTask(void* arg) {
  bool install = (arg != nullptr);
  Serial.printf("[FWUPD] task start (%s), heap=%u\n",
                install ? "install" : "check", ESP.getFreeHeap());
  if (install) doInstall(); else doCheck();
  Serial.printf("[FWUPD] task end, stack left=%u\n", uxTaskGetStackHighWaterMark(nullptr));
  s_busy = false;
  vTaskDelete(nullptr);
}

static bool startTask(bool install) {
  if (s_busy) return false;
  if (!wifiReady()) { fail("WiFi non connecte"); return false; }
  // The clock canvases (~68 KB) are only needed outside the menu, and the
  // menu redraws the whole screen anyway: hand that memory to TLS. The clock
  // re-allocates them when the menu closes (display_resetClock).
  display_releaseBuffers();
  uint32_t freeHeap = ESP.getFreeHeap();
  uint32_t largest  = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  Serial.printf("[FWUPD] heap free=%u largest=%u\n", freeHeap, largest);
  if (largest < MIN_LARGEST_BLOCK) {
    char m[40];
    snprintf(m, sizeof(m), "Memoire: %u ko", (unsigned)(largest / 1024));
    fail(m);
    return false;
  }
  s_busy = true;
  if (xTaskCreate(fwTask, "fwupd", TASK_STACK, install ? (void*)1 : nullptr,
                  1, nullptr) != pdPASS) {
    s_busy = false;
    char m[40];
    snprintf(m, sizeof(m), "Tache: memoire %u ko", (unsigned)(largest / 1024));
    fail(m);
    return false;
  }
  return true;
}

// ---- Public API ------------------------------------------------------------------
void fwupdate_check() {
  if (s_busy || s_state == FW_DONE) return;
  s_state = FW_CHECKING;
  setMsg("Verification...");
  startTask(false);
}

void fwupdate_install() {
  if (s_busy || s_state != FW_AVAILABLE) return;
  s_progress = 0;
  s_state = FW_DOWNLOADING;
  setMsg("Telechargement...");
  startTask(true);
}

void fwupdate_loop() {
  // Reboot from the loop task, not the worker, so the NVS flush is not racing.
  if (s_state == FW_DONE && millis() - s_doneAt > 2000) {
    prefs_flush();
    delay(100);
    ESP.restart();
  }
}

FwState     fwupdate_state()     { return s_state; }
uint8_t     fwupdate_progress()  { return s_progress; }
const char* fwupdate_latest()    { return s_latest; }
const char* fwupdate_message()   { return s_msg; }
const char* fwupdate_installed() { return FW_RELEASE; }
