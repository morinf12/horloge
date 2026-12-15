#pragma once
#include <Arduino.h>

// On-device firmware update from the latest GitHub release of
// morinf12/horloge. All HTTPS work runs in its own FreeRTOS task with a
// large stack: TLS in the loop task overflows its stack and boot-loops.

enum FwState : uint8_t {
  FW_IDLE = 0,       // nothing checked yet
  FW_CHECKING,       // querying the GitHub API
  FW_UP_TO_DATE,     // latest release == installed
  FW_AVAILABLE,      // a newer release with a .bin asset exists
  FW_DOWNLOADING,    // downloading + flashing (see fwupdate_progress)
  FW_DONE,           // flashed OK, reboot pending (handled by fwupdate_loop)
  FW_ERROR           // see fwupdate_message()
};

void        fwupdate_check();     // start a check (no-op while busy)
void        fwupdate_install();   // queue install + reboot (only when FW_AVAILABLE)
void        fwupdate_earlyReserve(); // call first in setup(): reserves the install stack if pending
void        fwupdate_bootInstall(); // call in setup() after WiFi, before MQTT
void        fwupdate_loop();      // call from loop(): reboots after FW_DONE
FwState     fwupdate_state();
uint8_t     fwupdate_progress();  // 0..100 while downloading
const char* fwupdate_latest();    // latest tag, "" if unknown
const char* fwupdate_message();   // short French status / error text
const char* fwupdate_debug();     // last install crash breadcrumb, "" if none
const char* fwupdate_installed(); // FW_RELEASE
