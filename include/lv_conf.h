// LVGL 8.3 configuration for the T-Deck Pro OS (240x320 black/white e-paper).
// Only the options that differ from LVGL's defaults are set here.
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

// LVGL renders in 16-bit colour; the display port turns it into 1 bit.
#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

// Heap: the system allocator (large blocks go to PSRAM on this board).
#define LV_MEM_CUSTOM 1
#define LV_MEM_CUSTOM_INCLUDE <stdlib.h>
#define LV_MEM_CUSTOM_ALLOC malloc
#define LV_MEM_CUSTOM_FREE free
#define LV_MEM_CUSTOM_REALLOC realloc

#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "Arduino.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (millis())

#define LV_DISP_DEF_REFR_PERIOD 30
#define LV_INDEV_DEF_READ_PERIOD 20
#define LV_DPI_DEF 130

#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR 0

// Fonts (Montserrat includes the LV_SYMBOL_* icons).
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_40 1
#define LV_FONT_DEFAULT &lv_font_montserrat_16

// E-paper: no colour theme, no transitions.
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_BASIC 0
#define LV_USE_THEME_MONO 1
#define LV_THEME_DEFAULT_TRANSITION_TIME 0

/* No image decoders: nothing shows images. */
#define LV_USE_PNG 0

#endif  // LV_CONF_H
