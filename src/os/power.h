// Power management: sleep after inactivity, lock screen, power menu, power off.
//
// Sleep: the lock screen (padlock, battery) is drawn once with a clean
// refresh and the display's booster turned off; e-paper keeps the image. On
// battery the CPU goes into light sleep until a key or BOOT wakes it (no
// clock: nothing to redraw). After 10 minutes asleep it goes into deep
// sleep; waking from that restarts the device. With "Sleep after: Never" it
// goes into deep sleep after 30 minutes idle instead. With USB connected the
// CPU stays awake (so the serial console keeps working) but the screen
// behaves the same.
//
// Awake, the CPU runs at 80 MHz when idle and 240 MHz on input, and naps in
// light sleep between keys (nap()).
#pragma once

#include <Arduino.h>

namespace os::power {

void begin();
void loop();  // call from the main loop: sleeps when idle long enough
// Call at the end of the main loop: light sleep until a key, a touch, BOOT,
// the end of a screen refresh or LVGL's next timer, when nothing else runs.
void nap();

void sleepNow();  // returns after waking up
void restart();
void powerOff();  // deep sleep; BOOT starts the device again
void showMenu();  // Sleep / Restart / Power off

// 0 = never.
uint32_t sleepAfterSeconds();
void setSleepAfterSeconds(uint32_t s);

// Heavy work (book conversion): full CPU speed for the next `ms`.
void keepFast(uint32_t ms = 1000);
// Full CPU speed from holdFast(true) until holdFast(false) (the Wi-Fi radio:
// the clock must not change while it runs).
void holdFast(bool on);

// Average battery draw measured on battery; -1 = not measured yet.
struct Usage {
    float awakeMa;
    uint32_t awakeMinutes;
    float asleepMa;
    uint32_t asleepMinutes;
};
Usage usage();

}  // namespace os::power
