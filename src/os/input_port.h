// LVGL input drivers: touch screen (pointer) and keyboard (keypad).
#pragma once

#include <lvgl.h>

namespace os::input {

// Registers both input devices. The keyboard feeds the default group, so
// focused text areas receive typed characters.
void begin();


// Touch calibration: offset added to every touch point (saved).
void setTouchOffset(int dx, int dy);
void touchOffset(int &dx, int &dy);
// Where the last touch started, before the offset (for calibration).
void lastRawTouch(int &x, int &y);

lv_group_t *group();

}  // namespace os::input
