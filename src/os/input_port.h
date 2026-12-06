// LVGL input drivers: touch screen (pointer) and keyboard (keypad).
#pragma once

#include <lvgl.h>

namespace os::input {

// Registers both input devices. Keys follow KEYBOARD.md: the shell gets
// the special ones, the rest go to the focus group.
void begin();


// Touch on or off (the Settings switch); off, the touch chip is held in
// reset, so it neither scans nor is read.
void enableTouch(bool on);

// Touch calibration: offset added to every touch point (saved).
void setTouchOffset(int dx, int dy);
void touchOffset(int &dx, int &dy);
// Where the last touch started, before the offset (for calibration).
void lastRawTouch(int &x, int &y);

// The keyboard's focus group (also made LVGL's default group, which new
// objects join). The shell sets it per screen and dialog.
void setGroup(lv_group_t *g);
lv_group_t *group();

}  // namespace os::input
