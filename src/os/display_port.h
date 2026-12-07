// LVGL display driver on GxEPD2 (the panel's factory waveforms).
//
// LVGL renders into a 1-bit framebuffer; service() keeps the panel in step
// with it, one partial refresh at a time, without blocking the UI. A clean
// (full, flashing) refresh can be requested to clear ghosting.
#pragma once

#include <Arduino.h>

namespace os::display {

void begin();    // starts the panel and registers the LVGL display (after board::begin())
void service();  // call often from the main loop
// How long the CPU may nap before service() has work (0 = now). While
// refreshing() the BUSY line going high (refresh done) should wake it too.
uint32_t napMs();
bool refreshing();

// Full clean refresh of the current screen, done at the next opportunity
// (~1.7 s, the panel flashes). Clears ghosting and leftover charge.
void requestClean();

// Waits for a refresh in progress to finish, so the panel can be used
// directly (from the main loop, not from LVGL callbacks).
void waitIdle();

// Synchronous clean refresh, for sleep and power off: draw what LVGL has
// now and wait until the panel shows it.
void cleanNow();

// Turns the panel's drive voltages off (the image stays). Before sleeping.
void powerOff();

// Something else drew on the panel directly (console display commands):
// redraw everything and clean the panel.
void resume();

}  // namespace os::display
