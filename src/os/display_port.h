// LVGL display driver on top of the e-paper driver (src/display/epd.*).
//
// LVGL renders into a 1-bit framebuffer; service() keeps the panel in step
// with it, one partial refresh at a time, without blocking the UI. A clean
// (full, flashing) refresh can be requested to clear ghosting.
#pragma once

#include <Arduino.h>

namespace os::display {

void begin();    // registers the LVGL display; epd::begin() must have run
void service();  // call often from the main loop

// Full clean refresh of the current screen, done at the next opportunity
// (~1.7 s, the panel flashes). Clears ghosting and leftover charge.
void requestClean();

// Drives the whole panel once more toward what it shows, without a flash
// (~0.6 s): clears traces of moved highlights.
void touchUp();

// Waits for a refresh in progress to finish, so the panel can be used
// directly (from the main loop, not from LVGL callbacks).
void waitIdle();

// Synchronous clean refresh, for sleep and power off: draw what LVGL has
// now and wait until the panel shows it.
void cleanNow();

// Something else drew on the panel directly (console display commands):
// redraw everything and clean the panel.
void resume();

}  // namespace os::display
