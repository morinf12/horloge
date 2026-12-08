#pragma once
#include <Arduino.h>

void webui_begin();
void webui_loop();

// Apply the saved static IP (if enabled) to the STA interface. Call after
// WiFi.mode(WIFI_STA) and before WiFi.begin(). Returns false when using DHCP.
bool webui_applyStaticIp();
