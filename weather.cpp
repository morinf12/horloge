#include "weather.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include "prefs_cache.h"

// Two temperature sources, in priority order:
//  - ESPHome sensor (preferred): plain HTTP GET <esp_url> (ESPHome web_server
//    REST API, e.g. http://10.0.1.40/sensor/t), reads the numeric "value".
//  - OpenWeatherMap (fallback): used when no ESPHome URL is set.

static String urlEncode(const String& s) {
  String out; out.reserve(s.length() * 3);
  const char* hex = "0123456789ABCDEF";
  for (size_t i = 0; i < s.length(); ++i) {
    uint8_t c = (uint8_t)s[i];
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
        (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 0x0F];
    }
  }
  return out;
}

static float    s_temp = NAN;
static char     s_desc[32] = "";
static bool     s_valid = false;
static uint32_t s_lastFetch = 0;
static int      s_lastCode = -1;
static uint32_t s_lastAttempt = 0;
static const uint32_t FETCH_INTERVAL    = 600000; // OpenWeather: 10 minutes
static const uint32_t ESP_FETCH_INTERVAL = 60000; // ESPHome (local): 1 minute

static String s_apiKey;
static String s_city;
static String s_espUrl;

static int currentSource() {
  return s_espUrl.isEmpty() ? WEATHER_SRC_OWM : WEATHER_SRC_ESPHOME;
}

void weather_begin() {
  Preferences prefs;
  prefs.begin("wifi", true);
  s_apiKey   = prefs.getString("w_key", "");
  s_city     = prefs.getString("w_city", "");
  s_espUrl   = prefs.getString("esp_url", "");
  prefs.end();
  s_espUrl.trim();
  // Drop keys left by an earlier build (no-op once they are gone).
  prefs_remove("ha_url");
  prefs_remove("ha_token");
  prefs_remove("ha_entity");
  // Config may have changed: force a fresh fetch on the next update.
  s_lastFetch = 0;
  s_valid = false;
  s_lastCode = -1;   // stale code from the old config would be misleading
}

static void fetchEspHome(uint32_t now) {
  WiFiClient client;
  HTTPClient http;
  if (!http.begin(client, s_espUrl)) { s_lastCode = -5; return; }  // bad URL
  http.setTimeout(5000);
  int code = http.GET();
  s_lastCode = code;

  if (code == 200) {
    String payload = http.getString();
    // Only keep the "value" field: tiny document whatever the device sends.
    JsonDocument filter;
    filter["value"] = true;
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload,
                                               DeserializationOption::Filter(filter));
    JsonVariantConst v = doc["value"];
    float t = (!err && v.is<float>()) ? v.as<float>() : NAN;
    if (!isnan(t)) {                         // rejects null / missing value
      s_temp = t;
      strncpy(s_desc, "Sonde ESPHome", sizeof(s_desc) - 1);
      s_desc[sizeof(s_desc) - 1] = '\0';
      s_valid = true;
      s_lastFetch = now;
    } else {
      s_lastCode = -4;
    }
  }
  http.end();
}

static void fetchOpenWeather(uint32_t now) {
  HTTPClient http;
  String url = "http://api.openweathermap.org/data/2.5/weather?q="
             + urlEncode(s_city) + "&appid=" + urlEncode(s_apiKey) + "&units=metric&lang=fr";

  http.begin(url);
  http.setTimeout(5000);
  int code = http.GET();
  s_lastCode = code;

  if (code == 200) {
    String payload = http.getString();
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload);
    if (!err) {
      s_temp = doc["main"]["temp"].as<float>();
      const char* desc = doc["weather"][0]["description"];
      if (desc) {
        strncpy(s_desc, desc, sizeof(s_desc) - 1);
        s_desc[sizeof(s_desc) - 1] = '\0';
      }
      s_valid = true;
      s_lastFetch = now;
    } else {
      s_lastCode = -4;
    }
  }
  http.end();
}

void weather_update(bool force) {
  s_lastAttempt = millis();
  // Only fetch if WiFi connected in STA mode and we have config
  if (WiFi.status() != WL_CONNECTED) { s_lastCode = -2; return; }
  int src = currentSource();
  if (src == WEATHER_SRC_OWM && (s_apiKey.isEmpty() || s_city.isEmpty())) { s_lastCode = -3; return; }

  uint32_t now = millis();
  uint32_t interval = (src == WEATHER_SRC_OWM) ? FETCH_INTERVAL : ESP_FETCH_INTERVAL;
  if (!force && s_valid && (now - s_lastFetch < interval)) return;

  if (src == WEATHER_SRC_ESPHOME) fetchEspHome(now);
  else                            fetchOpenWeather(now);
}

int weather_lastCode() { return s_lastCode; }
uint32_t weather_lastAttempt() { return s_lastAttempt; }

float weather_temp()       { return s_temp; }
const char* weather_desc() { return s_desc; }
bool weather_valid()       { return s_valid; }
int  weather_source()      { return currentSource(); }
