#include "mqtt.h"
#include "display.h"
#include "prefs_cache.h"
#include <WiFi.h>
#include <WiFiClient.h>
#include <PubSubClient.h>
#include <Preferences.h>

// NVS keys (kept short for NVS' 15-char limit)
static const char* K_EN    = "mq_en";
static const char* K_HOST  = "mq_host";
static const char* K_PORT  = "mq_port";
static const char* K_USER  = "mq_user";
static const char* K_PASS  = "mq_pass";
static const char* K_CID   = "mq_cid";
static const char* K_CMD   = "mq_cmd";
static const char* K_STATE = "mq_state";
static const char* K_DISC  = "mq_disc";
static const char* K_DPFX  = "mq_dpfx";

static WiFiClient   s_net;
static PubSubClient s_client(s_net);
static MqttConfig   s_cfg;
static bool         s_initialized = false;
static uint32_t     s_lastTry     = 0;
static uint32_t     s_lastPubMs   = 0;
static int          s_lastModePub  = -2;    // last published override mode
static int          s_lastNightPub = -1;    // last published effective night (0/1)
static char         s_err[64] = "";

#ifndef FW_VERSION
#define FW_VERSION "?"
#endif
#ifndef FW_RELEASE
#define FW_RELEASE "?"
#endif

static String nightStateTopic() { return s_cfg.stateTopic + "/night"; }

static void loadConfig() {
  Preferences p;
  p.begin("wifi", true);
  s_cfg.enabled         = p.getBool(K_EN, false);
  s_cfg.host            = p.getString(K_HOST, "");
  s_cfg.port            = p.getUShort(K_PORT, 1883);
  s_cfg.user            = p.getString(K_USER, "");
  s_cfg.pass            = p.getString(K_PASS, "");
  s_cfg.clientId        = p.getString(K_CID, "");
  s_cfg.cmdTopic        = p.getString(K_CMD, "horloge/mode/set");
  s_cfg.stateTopic      = p.getString(K_STATE, "horloge/mode");
  s_cfg.discovery       = p.getBool(K_DISC, false);
  s_cfg.discoveryPrefix = p.getString(K_DPFX, "homeassistant");
  p.end();
  if (s_cfg.clientId.length() == 0) {
    uint64_t mac = ESP.getEfuseMac();
    char buf[24];
    snprintf(buf, sizeof(buf), "horloge-%04X%08X",
             (uint16_t)(mac >> 32), (uint32_t)mac);
    s_cfg.clientId = buf;
  }
}

static void onMessage(char* topic, uint8_t* payload, unsigned int len) {
  String p;
  p.reserve(len);
  for (unsigned int i = 0; i < len; ++i) p += (char)payload[i];
  p.trim();
  String l = p; l.toLowerCase();
  Serial.printf("[MQTT] rx %s = %s\n", topic, p.c_str());
  int mode = -2;
  if (l == "night" || l == "on"  || l == "1" || l == "true") mode = 1;
  else if (l == "day" || l == "off" || l == "0" || l == "false") mode = 0;
  else if (l == "auto" || l == "" || l == "schedule" || l == "clear") mode = -1;
  if (mode == -2) {
    Serial.printf("[MQTT] unknown payload: %s\n", p.c_str());
    return;
  }
  display_setNightOverride(mode);
  // Force re-publication of new state.
  s_lastModePub  = -2;
  s_lastNightPub = -1;
}

static const char* modeStr(int m) {
  return m == 1 ? "night" : (m == 0 ? "day" : "auto");
}

static void publishState(bool force) {
  if (!s_client.connected() || s_cfg.stateTopic.length() == 0) return;
  int mode  = display_getNightOverrideMode();
  int night = display_isNightNow() ? 1 : 0;
  if (force || mode != s_lastModePub) {
    s_client.publish(s_cfg.stateTopic.c_str(), modeStr(mode), true);
    s_lastModePub = mode;
  }
  if (force || night != s_lastNightPub) {
    String t = nightStateTopic();
    s_client.publish(t.c_str(), night ? "ON" : "OFF", true);
    s_lastNightPub = night;
  }
}

// Build a sanitized identifier for HA (alnum + underscore).
static String sanitizeId(const String& in) {
  String o; o.reserve(in.length());
  for (size_t i = 0; i < in.length(); ++i) {
    char c = in[i];
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
        (c >= 'A' && c <= 'Z')) o += c;
    else o += '_';
  }
  return o;
}

static void publishDiscovery() {
  if (!s_cfg.discovery || s_cfg.discoveryPrefix.length() == 0) return;
  if (s_cfg.stateTopic.length() == 0 || s_cfg.cmdTopic.length() == 0) return;
  String devId = sanitizeId(s_cfg.clientId);
  const String& prefix = s_cfg.discoveryPrefix;
  // Common device block reused in both configs. Use the configured Client ID
  // as the HA device name so multiple clocks on the same broker can be told
  // apart.
  String dev = String("\"dev\":{\"ids\":[\"") + devId + "\"],"
               "\"name\":\"" + s_cfg.clientId + "\","
               "\"mf\":\"DIY\","
               "\"mdl\":\"ESP32-S2\","
               "\"sw\":\"" + FW_RELEASE + " " + FW_VERSION + "\"}";

  // --- select: mode (auto/day/night) ---
  {
    String topic = prefix + "/select/" + devId + "/mode/config";
    String payload = String("{")
      + "\"name\":\"Mode\","
      + "\"uniq_id\":\"" + devId + "_mode\","
      + "\"cmd_t\":\"" + s_cfg.cmdTopic + "\","
      + "\"stat_t\":\"" + s_cfg.stateTopic + "\","
      + "\"options\":[\"auto\",\"day\",\"night\"],"
      + "\"icon\":\"mdi:theme-light-dark\","
      + dev + "}";
    bool ok = s_client.publish(topic.c_str(), payload.c_str(), true);
    Serial.printf("[MQTT] discovery select (%u B) %s -> %s\n",
                  (unsigned)payload.length(), topic.c_str(), ok ? "ok" : "FAIL");
  }

  // --- binary_sensor: effective night ---
  {
    String topic = prefix + "/binary_sensor/" + devId + "/night/config";
    String payload = String("{")
      + "\"name\":\"Mode nuit\","
      + "\"uniq_id\":\"" + devId + "_night\","
      + "\"stat_t\":\"" + nightStateTopic() + "\","
      + "\"pl_on\":\"ON\",\"pl_off\":\"OFF\","
      + "\"icon\":\"mdi:weather-night\","
      + dev + "}";
    bool ok = s_client.publish(topic.c_str(), payload.c_str(), true);
    Serial.printf("[MQTT] discovery night  (%u B) %s -> %s\n",
                  (unsigned)payload.length(), topic.c_str(), ok ? "ok" : "FAIL");
  }
}

static bool tryConnect() {
  if (!WiFi.isConnected()) {
    snprintf(s_err, sizeof(s_err), "WiFi not connected");
    return false;
  }
  if (s_cfg.host.length() == 0) {
    snprintf(s_err, sizeof(s_err), "host not configured");
    return false;
  }
  s_client.setServer(s_cfg.host.c_str(), s_cfg.port);
  s_client.setCallback(onMessage);
  s_client.setKeepAlive(30);
  // Discovery payloads can exceed the 256-byte default buffer.
  s_client.setBufferSize(1024);
  bool ok;
  const char* user = s_cfg.user.length() ? s_cfg.user.c_str() : nullptr;
  const char* pass = s_cfg.pass.length() ? s_cfg.pass.c_str() : nullptr;
  if (user) ok = s_client.connect(s_cfg.clientId.c_str(), user, pass);
  else      ok = s_client.connect(s_cfg.clientId.c_str());
  if (!ok) {
    snprintf(s_err, sizeof(s_err), "connect failed, rc=%d", s_client.state());
    Serial.printf("[MQTT] %s\n", s_err);
    return false;
  }
  Serial.printf("[MQTT] connected to %s:%u as %s\n",
                s_cfg.host.c_str(), s_cfg.port, s_cfg.clientId.c_str());
  if (s_cfg.cmdTopic.length()) {
    s_client.subscribe(s_cfg.cmdTopic.c_str());
    Serial.printf("[MQTT] subscribed to %s\n", s_cfg.cmdTopic.c_str());
  }
  s_err[0] = '\0';
  publishDiscovery();
  s_lastModePub  = -2;       // force re-publish on (re)connect
  s_lastNightPub = -1;
  publishState(true);
  return true;
}

void mqtt_begin() {
  loadConfig();
  s_initialized = true;
  s_lastTry = 0;  // try immediately on first loop
}

void mqtt_reload() {
  if (s_client.connected()) s_client.disconnect();
  loadConfig();
  s_lastTry = 0;
}

void mqtt_loop() {
  if (!s_initialized || !s_cfg.enabled) return;
  if (s_client.connected()) {
    s_client.loop();
    uint32_t now = millis();
    if (now - s_lastPubMs >= 1000) {
      s_lastPubMs = now;
      publishState(false);
    }
    return;
  }
  uint32_t now = millis();
  if (now - s_lastTry < 5000 && s_lastTry != 0) return;
  s_lastTry = now ? now : 1;
  tryConnect();
}

void mqtt_getConfig(MqttConfig& out) {
  if (!s_initialized) loadConfig();
  out = s_cfg;
}

void mqtt_setConfig(const MqttConfig& cfg) {
  prefs_putBool   (K_EN,    cfg.enabled);
  prefs_putString (K_HOST,  cfg.host.c_str());
  prefs_putUShort (K_PORT,  cfg.port ? cfg.port : 1883);
  prefs_putString (K_USER,  cfg.user.c_str());
  prefs_putString (K_PASS,  cfg.pass.c_str());
  prefs_putString (K_CID,   cfg.clientId.c_str());
  prefs_putString (K_CMD,   cfg.cmdTopic.c_str());
  prefs_putString (K_STATE, cfg.stateTopic.c_str());
  prefs_putBool   (K_DISC,  cfg.discovery);
  prefs_putString (K_DPFX,  cfg.discoveryPrefix.c_str());
  mqtt_reload();
}

bool mqtt_isConnected() { return s_client.connected(); }
const char* mqtt_lastError() { return s_err; }
