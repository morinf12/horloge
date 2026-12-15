#pragma once
#include <Arduino.h>

void weather_begin();
void weather_update(bool force = false); // fetches if interval elapsed (or always if force)
float weather_temp();         // last known temperature in °C (NAN if unavailable)
const char* weather_desc();   // short description ("clair", "nuageux", etc.)
bool weather_valid();         // true if we have a recent reading
int  weather_lastCode();      // last HTTP code (-1=none, -2=no wifi, -3=no cfg, -4=parse err, -5=bad URL)
uint32_t weather_lastAttempt();// millis() of last attempt (0 = never)
// Active source: 0 = OpenWeatherMap, 1 = ESPHome sensor
enum { WEATHER_SRC_OWM = 0, WEATHER_SRC_ESPHOME = 1 };
int  weather_source();
