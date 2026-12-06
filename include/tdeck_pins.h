// T-Deck Pro (hardware v1.0, 24-05-16) pin and bus map.
// Source: LilyGO/T-Deck-Pro examples/factory/utilities.h (commit 53bcfa5),
// cross-check against docs/hardware/schematic.
#pragma once

#include <stdint.h>

// ---------------------------------------------------------------- I2C bus
// One shared bus for touch, keyboard, sensors, charger and fuel gauge.
#define PIN_I2C_SDA 13
#define PIN_I2C_SCL 14

#define I2C_ADDR_TOUCH    0x1A  // CST328 capacitive touch
#define I2C_ADDR_LTR553   0x23  // LTR-553ALS light/proximity
#define I2C_ADDR_BHI260AP 0x28  // BHI260AP IMU (smart sensor hub)
#define I2C_ADDR_KEYBOARD 0x34  // TCA8418 keyboard matrix controller
#define I2C_ADDR_BQ27220  0x55  // BQ27220 fuel gauge
#define I2C_ADDR_BQ25896  0x6B  // BQ25896 charger / power path

// ---------------------------------------------------------------- SPI bus
// One shared bus for e-paper, SD card and LoRa. Every CS must be held high
// before any device on the bus is touched.
#define PIN_SPI_SCK  36
#define PIN_SPI_MOSI 33
#define PIN_SPI_MISO 47

// ---------------------------------------------------------------- E-paper
// GDEQ031T10, 3.1", 240x320, 1bpp, UC8253 controller. No reset line wired.
#define EPD_WIDTH  240
#define EPD_HEIGHT 320
#define PIN_EPD_CS   34
#define PIN_EPD_DC   35
#define PIN_EPD_BUSY 37
#define PIN_EPD_RST  -1

// ---------------------------------------------------------------- SD card
#define PIN_SD_CS 48

// ---------------------------------------------------------------- LoRa (SX1262)
#define PIN_LORA_CS   3
#define PIN_LORA_RST  4
#define PIN_LORA_DIO1 5
#define PIN_LORA_BUSY 6

// ---------------------------------------------------------------- Touch (CST328)
#define PIN_TOUCH_INT 12
#define PIN_TOUCH_RST 45

// ---------------------------------------------------------------- Keyboard (TCA8418)
#define PIN_KB_INT       15
#define PIN_KB_BACKLIGHT 42
#define KB_ROWS 4
#define KB_COLS 10

// ---------------------------------------------------------------- Sensors
#define PIN_LTR553_INT 16
#define PIN_IMU_INT    21
#define PIN_IMU_RST    -1

// ---------------------------------------------------------------- GPS (u-blox MIA-M10Q)
#define PIN_GPS_RX  44  // ESP32 RX  <- GPS TX
#define PIN_GPS_TX  43  // ESP32 TX  -> GPS RX
#define PIN_GPS_PPS 1

// ---------------------------------------------------------------- A7682E LTE modem (4G variant)
#define PIN_MODEM_RI     7
#define PIN_MODEM_DTR    8
#define PIN_MODEM_RST    9
#define PIN_MODEM_RX     11  // ESP32 RX  <- modem TXD (LilyGO: BOARD_A7682E_TXD)
#define PIN_MODEM_TX     10  // ESP32 TX  -> modem RXD (LilyGO: BOARD_A7682E_RXD)
#define PIN_MODEM_PWRKEY 40

// ---------------------------------------------------------------- PDM microphone
#define PIN_MIC_DATA  17
#define PIN_MIC_CLOCK 18

// ---------------------------------------------------------------- Misc
#define PIN_BOOT  0
#define PIN_MOTOR 2  // vibration motor, active high

// ---------------------------------------------------------------- Power enables (active high)
#define PIN_EN_GPS   39  // GPS module
#define PIN_EN_1V8   38  // 1.8 V rail for the BHI260AP
#define PIN_EN_MODEM 41  // A7682E supply (SGM6609 boost)
#define PIN_EN_LORA  46  // LoRa module
