// Board bring-up: power rails, shared bus setup, small helpers.
#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>

#include "tdeck_pins.h"

namespace board {

// Power rails on, every SPI chip-select deselected, I2C and SPI started.
// Must run before any peripheral driver.
void begin();

// GPS off; LoRa radio into cold sleep (it stays powered: shared SPI bus).
// Neither is used; called at boot and before deep sleep.
void radiosOff();

// Pins that keep their level through deep sleep (power rails, chip selects,
// keyboard light, the unused modem's supply and power key, the touch chip's
// reset); begin() releases them.
constexpr int kHeldPins[] = {PIN_EN_GPS,  PIN_EN_1V8,   PIN_EN_LORA,      PIN_EN_MODEM,     PIN_EPD_CS,
                             PIN_SD_CS,   PIN_LORA_CS,  PIN_LORA_RST,     PIN_KB_BACKLIGHT, PIN_MODEM_PWRKEY,
                             PIN_TOUCH_RST};

void setKeyboardBacklight(uint8_t level);  // 0..255
constexpr uint8_t kKeyboardLightOn = 160;  // the level when the light is on

}  // namespace board
