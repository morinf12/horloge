#pragma once
#include <Arduino.h>

void display_begin();
void display_showBoot(const char* hostname);
void display_showIP(const char* ip);
void display_showClock();
void display_resetClock();
// Free the clock/seconds off-screen canvases (~68 KB) to make heap room for
// TLS during a firmware update. display_showClock() re-allocates them on its
// next full redraw (e.g. after the menu closes).
void display_releaseBuffers();
void display_setSchedule(uint16_t dayMin, uint16_t nightMin);
void display_setColors(uint16_t dayFg, uint16_t nightFg);
void display_setBacklight(uint8_t dayPct, uint8_t nightPct);

// Getters for menu
uint16_t display_getDayMin();
uint16_t display_getNightMin();
uint16_t display_getDayFg();
uint16_t display_getNightFg();
uint8_t  display_getDayBl();
uint8_t  display_getNightBl();
bool     display_getShowIcons();
void     display_setShowIcons(bool show);
bool     display_getRainbow();
void     display_setRainbow(bool on);
uint8_t  display_getRainbowSpeed();
void     display_setRainbowSpeed(uint8_t v);
bool     display_getItalic();
void     display_setItalic(bool on);
void     display_toggleNightOverride();
bool     display_isNightOverrideActive();
// Explicitly set day/night override: mode -1 = auto (clear override),
// 0 = force day, 1 = force night. Override still auto-clears at the next
// natural day/night transition, matching the button behavior.
void     display_setNightOverride(int mode);
// Current override mode: -1 = auto, 0 = force day, 1 = force night.
int      display_getNightOverrideMode();
// Returns current effective night state (true=night, false=day).
bool     display_isNightNow();
bool     display_getEcoMode();
void     display_setEcoMode(bool on);
uint8_t  display_getDimLevel();
void     display_setDimLevel(uint8_t pct);
bool     display_getRotation180();
void     display_setRotation180(bool on);
bool     display_getShowSeconds();
void     display_setShowSeconds(bool on);
bool     display_getShowWeather();
void     display_setShowWeather(bool on);
bool     display_get12h();
void     display_set12h(bool on);
void     display_sleep(bool on);
void     display_showTemp(float tempC);  // show external temperature on TFT
void     display_showBattery(uint8_t pct, float volts);  // top-right battery indicator
bool     display_getShowBattery();
void     display_setShowBattery(bool on);

// Direct TFT access for menu drawing
#include <Adafruit_ST7789.h>
Adafruit_ST7789& display_getTft();
