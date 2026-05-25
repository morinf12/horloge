#pragma once
#include <Arduino.h>

// MQTT client used to remotely control day/night mode (and publish current
// state) via Home Assistant or any MQTT broker.
//
// Subscribed payload (case-insensitive) on the configured command topic:
//   "night" / "ON" / "1"      -> force night mode
//   "day"   / "OFF" / "0"     -> force day mode
//   "auto"  / "" / "schedule" -> clear override (follow schedule)
//
// The current effective mode is published (retained) to the state topic
// as "day" or "night" whenever it changes.

void mqtt_begin();
void mqtt_loop();
// Reload settings from NVS and reconnect. Call after the web UI saves
// new configuration.
void mqtt_reload();

// Settings accessors used by the web UI.
struct MqttConfig {
  bool   enabled;
  String host;
  uint16_t port;
  String user;
  String pass;
  String clientId;
  String cmdTopic;
  String stateTopic;
  bool   discovery;        // publish Home Assistant MQTT discovery configs
  String discoveryPrefix;  // e.g. "homeassistant"
};

void mqtt_getConfig(MqttConfig& out);
void mqtt_setConfig(const MqttConfig& cfg);

// Status info for diagnostics.
bool mqtt_isConnected();
const char* mqtt_lastError();
