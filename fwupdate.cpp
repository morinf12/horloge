#include "fwupdate.h"
#include "prefs_cache.h"
#include "display.h"
#include <esp_heap_caps.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ArduinoJson.h>
#include <memory>
#include <Preferences.h>
#include <new>

#ifndef FW_RELEASE
#define FW_RELEASE "?"
#endif

static const char* GH_API =
  "https://api.github.com/repos/morinf12/horloge/releases/latest";

// mbedTLS keeps its record buffers (~16 KB in + 4 KB out) and handshake state
// on the heap; the stack only needs room for the call chain. 12 KB fits the
// handshake with margin (high-water mark is logged at task end). 16 KB: a
// PANIC was seen on the 12 KB build during a menu install attempt.
static const uint32_t TASK_STACK = 16 * 1024;
// Below this much contiguous heap the TLS session will not fit (~17 KB record
// buffer + the 12 KB task stack). Measured: ~52 KB with the canvases freed.
static const uint32_t MIN_LARGEST_BLOCK = 32 * 1024;

static volatile FwState s_state    = FW_IDLE;
static volatile uint8_t s_progress = 0;
static volatile bool    s_busy     = false;
static char     s_latest[24]  = "";
static char     s_binUrl[256] = "";
static String   s_dlUrl;          // final (redirected) asset URL, ~900 chars
static char     s_msg[40]     = "";
static uint32_t s_doneAt      = 0;
static bool     s_rebootToInstall = false;   // Installer pressed: reboot first

// Crash breadcrumb: survives a panic / software reset (not a power cut), so
// after an install that resets the clock we can see where it died without a
// serial cable. Shown in the menu message and in /api/version (fw_dbg).
struct FwCrumb { uint32_t magic; uint8_t stage; uint32_t bytes; uint32_t heap; uint32_t largest; uint32_t stackFree; };
static const uint32_t CRUMB_MAGIC = 0xF1A5C0DE;
RTC_NOINIT_ATTR static FwCrumb s_crumb;
static char s_dbg[72] = "";

static void crumb(uint8_t stage, uint32_t bytes = 0) {
  s_crumb.magic   = CRUMB_MAGIC;
  s_crumb.stage   = stage;
  s_crumb.bytes   = bytes;
  s_crumb.heap    = ESP.getFreeHeap();
  s_crumb.largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  s_crumb.stackFree = uxTaskGetStackHighWaterMark(nullptr);   // bytes left (min so far)
}

// Boot-time install: a big task stack reserved at the very start of setup(),
// before WiFi/web/MQTT fragment the heap. The TLS handshake with the GitHub
// asset host (RSA-2048 + longer chain) panicked on the 16 KB stack.
static const uint32_t BOOT_TASK_STACK = 32 * 1024;
static uint8_t*      s_bootStack = nullptr;
static StaticTask_t  s_bootTcb;   // must outlive the task (idle task cleanup)

static void setMsg(const char* m) {
  strncpy(s_msg, m, sizeof(s_msg) - 1);
  s_msg[sizeof(s_msg) - 1] = '\0';
}

static void fail(const char* m) {
  setMsg(m);
  Serial.printf("[FWUPD] %s\n", m);
  s_state = FW_ERROR;
}

static void failCode(const char* what, int code) {
  char m[40];
  snprintf(m, sizeof(m), "%s %d", what, code);
  fail(m);
}

static unsigned lastLargestKb() {
  return (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024);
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
    if (code < 0) snprintf(m, sizeof(m), "GitHub %d (%uko)", code, lastLargestKb());
    else          snprintf(m, sizeof(m), "GitHub code %d", code);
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
  if (err) { fail("JSON GitHub illisible"); return; }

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
  if (!s_binUrl[0])        { fail("Pas de .bin"); return; }
  setMsg("Nouvelle version!");
  s_state = FW_AVAILABLE;
}

// ---- Download + flash ----------------------------------------------------------
// Resolve the release asset's redirect from the running clock (github.com,
// ECDSA, works), so the boot-time install needs one single TLS connection to
// the file host. The signed URL stays valid about an hour.
static void doResolve() {
  std::unique_ptr<WiFiClientSecure> client(new (std::nothrow) WiFiClientSecure);
  if (!client) { failCode("Lien mem", lastLargestKb()); return; }
  client->setInsecure();
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  crumb(10);
  if (!http.begin(*client, s_binUrl)) { fail("URL firmware invalide"); return; }
  http.setUserAgent("horloge-esp32");
  const char* keys[] = { "Location" };
  http.collectHeaders(keys, 1);
  int code = http.GET();
  crumb(11);
  Serial.printf("[FWUPD] resolve code=%d\n", code);
  if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
    s_dlUrl = http.header("Location");
  } else if (code == 200) {
    s_dlUrl = s_binUrl;
  } else {
    http.end();
    if (code < 0) {
      char m[40];
      snprintf(m, sizeof(m), "Lien %d (%uko)", code, lastLargestKb());
      fail(m);
    } else failCode("Lien code", code);
    return;
  }
  http.end();
  client->stop();
  if (!s_dlUrl.length()) { fail("Redirection vide"); return; }
  Serial.printf("[FWUPD] final url len=%u\n", s_dlUrl.length());
  prefs_putString("fw_url", s_dlUrl.c_str());
  prefs_putString("fw_tag", s_latest);
  prefs_flush();
  s_crumb.magic = 0;   // resolve went fine: no crash to report
  setMsg("Redemarrage...");
  s_doneAt = millis();
  s_rebootToInstall = true;   // fwupdate_loop() reboots
}

// Boot-time download + flash: one TLS connection to the pre-resolved URL.
// Breadcrumb stages 20/21 = connecting / answered (same meaning as the old
// second hop, so results stay comparable).
static void doInstall() {
  std::unique_ptr<WiFiClientSecure> client(new (std::nothrow) WiFiClientSecure);
  if (!client) { failCode("DL mem", lastLargestKb()); return; }
  client->setInsecure();
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  Serial.printf("[FWUPD] dl heap=%u largest=%u url_len=%u\n", ESP.getFreeHeap(),
                heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), s_dlUrl.length());
  crumb(20);
  if (!http.begin(*client, s_dlUrl)) { fail("URL firmware invalide"); return; }
  http.setUserAgent("horloge-esp32");
  int code = http.GET();
  crumb(21);
  Serial.printf("[FWUPD] dl code=%d\n", code);
  if (code != 200) {
    http.end();
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308)
      failCode("DL redir", code);
    else if (code == 403) fail("Lien expire");
    else if (code < 0) {
      char m[40];
      snprintf(m, sizeof(m), "DL code %d (%uko)", code, lastLargestKb());
      fail(m);
    } else failCode("DL code", code);
    return;
  }

  int len = http.getSize();
  if (len <= 0) { http.end(); fail("Taille inconnue"); return; }
  if (!Update.begin(len)) {
    http.end();
    fail("Pas assez de place");
    return;
  }

  crumb(80);                              // flash partition opened
  WiFiClient* stream = http.getStreamPtr();
  static uint8_t buf[2048];
  int written = 0;
  int tlsErr = 0;        // mbedTLS error that ended the stream, if any
  bool writeErr = false;
  uint32_t lastData = millis();
  // No connected(): on WiFiClientSecure it does a 0-byte read that can tear
  // the session down. available() < 0 is the real TLS error (the client has
  // already stopped itself); otherwise wait up to 20 s for more data.
  while (written < len) {
    int avail = stream->available();
    if (avail < 0) { tlsErr = avail; break; }
    if (avail > 0) {
      int n = stream->read(buf, avail > (int)sizeof(buf) ? sizeof(buf) : avail);
      if (n < 0) { tlsErr = n; break; }
      if (n > 0) {
        if (Update.write(buf, n) != (size_t)n) { writeErr = true; break; }
        written += n;
        s_progress = (uint8_t)((uint64_t)written * 100 / len);
        lastData = millis();
        crumb(81, written);                 // writing
      }
      vTaskDelay(1);   // let the idle task run (task watchdog) on this single core
    } else {
      if (millis() - lastData > 20000) break;
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  http.end();
  client->stop();

  if (written != len) {
    Update.abort();
    char m[40];
    if (writeErr)    snprintf(m, sizeof(m), "Flash: erreur %u", (unsigned)Update.getError());
    else if (tlsErr) snprintf(m, sizeof(m), "TLS -0x%04X @%dk", (unsigned)(-tlsErr), written / 1024);
    else             snprintf(m, sizeof(m), "DL arret @%dk", written / 1024);
    Serial.printf("[FWUPD] download stopped: %s (written %d/%d)\n", m, written, len);
    fail(m);
    return;
  }
  if (!Update.end(true)) {
    fail(Update.errorString());
    return;
  }
  crumb(90, written);                     // flashed OK
  s_progress = 100;
  setMsg("Redemarrage...");
  s_doneAt = millis();
  s_state  = FW_DONE;
  Serial.printf("[FWUPD] flashed %d bytes\n", written);
}

// Task modes: 0 = check, 1 = boot install, 2 = resolve the download URL.
static void fwTask(void* arg) {
  int mode = (int)(intptr_t)arg;
  Serial.printf("[FWUPD] task start (mode %d), heap=%u\n", mode, ESP.getFreeHeap());
  if (mode == 1) doInstall(); else if (mode == 2) doResolve(); else doCheck();
  // Install ended without flashing: mark it, so a later crash is not blamed on
  // the last download step (the serial log showed "DL interrompu", task end,
  // then a PANIC with the crumb still at 81).
  if (mode == 1 && s_state != FW_DONE) crumb(99, s_crumb.bytes);
  Serial.printf("[FWUPD] task end, stack left=%u\n", uxTaskGetStackHighWaterMark(nullptr));
  s_busy = false;
  vTaskDelete(nullptr);
}

static bool startTask(int mode) {
  if (s_busy) return false;
  if (!wifiReady()) { fail("WiFi non connecte"); return false; }
  // The clock canvases (~68 KB) are only needed outside the menu, and the
  // menu redraws the whole screen anyway: hand that memory to TLS. The clock
  // re-allocates them when the menu closes (display_resetClock).
  display_releaseBuffers();
  uint32_t freeHeap = ESP.getFreeHeap();
  uint32_t largest  = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
  Serial.printf("[FWUPD] heap free=%u largest=%u\n", freeHeap, largest);
  // With the boot stack already reserved, only TLS (~17 KB record buffer +
  // certificates) still needs a large block.
  if (largest < (s_bootStack ? 24 * 1024 : MIN_LARGEST_BLOCK)) {
    char m[40];
    snprintf(m, sizeof(m), "Memoire: %u ko", (unsigned)(largest / 1024));
    fail(m);
    return false;
  }
  s_busy = true;
  if (s_bootStack) {
    // ESP-IDF FreeRTOS: stack depth in bytes.
    if (xTaskCreateStatic(fwTask, "fwupd", BOOT_TASK_STACK,
                          (void*)(intptr_t)mode, 1,
                          (StackType_t*)s_bootStack, &s_bootTcb) != nullptr)
      return true;
  } else if (xTaskCreate(fwTask, "fwupd", TASK_STACK, (void*)(intptr_t)mode,
                         1, nullptr) == pdPASS) {
    return true;
  }
  {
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
  startTask(0);
}

// The heap is too fragmented after the clock has run for a while (largest
// free block ~32 KB) for two TLS handshakes in a row. So "Installer" only
// records the request and reboots; fwupdate_bootInstall() then downloads with
// a clean heap, before the clock canvases and MQTT allocate.
void fwupdate_install() {
  if (s_busy || s_state != FW_AVAILABLE || s_rebootToInstall) return;
  s_progress = 0;
  s_state = FW_DOWNLOADING;
  setMsg("Preparation...");
  Serial.printf("[FWUPD] install %s: resolving download URL\n", s_latest);
  startTask(2);   // doResolve() stores the final URL, then we reboot
}

static void bootScreen(const char* line1, const char* line2) {
  Adafruit_ST7789& tft = display_getTft();
  tft.fillScreen(ST77XX_BLACK);
  tft.setFont(nullptr);
  tft.setTextSize(2);
  tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
  tft.setCursor(10, 80);
  tft.print(F("Mise a jour "));
  tft.print(s_latest);
  tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
  tft.setCursor(10, 120);
  tft.print(line1);
  tft.print(F("          "));   // erase the previous, longer text
  if (line2) {
    tft.setCursor(10, 150);
    tft.print(line2);
  }
}

// Call once early in setup(): report where a previous install died, if it did.
static void readCrumb() {
  if (s_crumb.magic != CRUMB_MAGIC) return;
  snprintf(s_dbg, sizeof(s_dbg), "stage=%u bytes=%u heap=%u largest=%u stack=%u",
           s_crumb.stage, (unsigned)s_crumb.bytes, (unsigned)s_crumb.heap,
           (unsigned)s_crumb.largest, (unsigned)s_crumb.stackFree);
  Serial.printf("[FWUPD] previous install crumb: %s\n", s_dbg);
  esp_reset_reason_t r = esp_reset_reason();
  bool crashed = (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT ||
                  r == ESP_RST_TASK_WDT || r == ESP_RST_WDT);
  if (s_crumb.stage != 90 && crashed) {
    char m[40];
    snprintf(m, sizeof(m), "Plante etape %u", s_crumb.stage);
    setMsg(m);
    s_state = FW_ERROR;
  }
  s_crumb.magic = 0;   // report once
}

void fwupdate_earlyReserve() {
  Preferences p;
  if (!p.begin("wifi", true)) return;
  bool pending = p.isKey("fw_url");
  p.end();
  if (!pending) return;
  s_bootStack = (uint8_t*)heap_caps_malloc(BOOT_TASK_STACK, MALLOC_CAP_8BIT);
  Serial.printf("[FWUPD] boot stack %s\n", s_bootStack ? "reserved" : "FAILED");
}

static void releaseBootStack() {
  if (!s_bootStack) return;
  delay(500);   // the task has deleted itself; let the idle task clean its TCB
  heap_caps_free(s_bootStack);
  s_bootStack = nullptr;
}

void fwupdate_bootInstall() {
  readCrumb();
  String url, tag;
  {
    Preferences p;
    if (!p.begin("wifi", true)) return;
    url = p.getString("fw_url", "");
    tag = p.getString("fw_tag", "");
    p.end();
  }
  if (!url.length()) return;
  // Forget the request BEFORE trying anything, so a crash during the
  // download can never turn into a reboot loop.
  prefs_remove("fw_url");
  prefs_remove("fw_tag");
  prefs_flush();

  s_dlUrl = url;
  strncpy(s_latest, tag.c_str(), sizeof(s_latest) - 1);
  s_latest[sizeof(s_latest) - 1] = '\0';
  Serial.printf("[FWUPD] boot install %s\n", s_latest);

  // webui_begin() has already waited for the station link; give it a little
  // more in case DHCP is slow.
  for (int i = 0; i < 40 && !wifiReady(); i++) delay(500);

  s_progress = 0;
  s_state = FW_DOWNLOADING;
  setMsg("Telechargement...");
  bootScreen("Connexion...", nullptr);
  if (!startTask(1)) {
    releaseBootStack();
    crumb(98, s_crumb.bytes);
    bootScreen(s_msg, nullptr);
    delay(3000);
    crumb(97, s_crumb.bytes);
    return;   // s_state = FW_ERROR: the Mise a jour screen shows s_msg
  }
  int lastPct = -1;
  while (s_busy) {
    if (s_progress != lastPct) {
      lastPct = s_progress;
      char b[16];
      snprintf(b, sizeof(b), "%u %%", (unsigned)lastPct);
      bootScreen(lastPct ? "Telechargement" : "Connexion...", b);
    }
    delay(250);
  }
  if (s_state == FW_DONE) {
    bootScreen("Redemarrage...", nullptr);
    prefs_flush();
    delay(500);
    ESP.restart();
  }
  releaseBootStack();
  crumb(98, s_crumb.bytes);       // boot stack freed
  bootScreen(s_msg, nullptr);   // failure: show it, then boot normally
  delay(3000);
  crumb(97, s_crumb.bytes);       // error shown, normal boot continues
}

void fwupdate_loop() {
  // Reboot from the loop task, not the worker, so the NVS flush is not racing.
  if ((s_state == FW_DONE || s_rebootToInstall) && millis() - s_doneAt > 1500) {
    prefs_flush();
    delay(100);
    ESP.restart();
  }
}

FwState     fwupdate_state()     { return s_state; }
uint8_t     fwupdate_progress()  { return s_progress; }
const char* fwupdate_latest()    { return s_latest; }
const char* fwupdate_message()   { return s_msg; }
const char* fwupdate_debug()     { return s_dbg; }
const char* fwupdate_installed() { return FW_RELEASE; }
