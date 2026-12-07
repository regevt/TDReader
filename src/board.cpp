#include "board.h"

#include <driver/gpio.h>

namespace board {

namespace {
constexpr uint8_t kBacklightChannel = 0;

// SX1262 SetSleep (0x84) with cold start: ~0.2 uA instead of ~0.6 mA in
// standby. Any later SPI select or the reset line wakes it.
void loraSleep() {
    pinMode(PIN_LORA_BUSY, INPUT);
    const uint32_t start = millis();
    while (digitalRead(PIN_LORA_BUSY) == HIGH && millis() - start < 100) delay(1);
    SPI.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(PIN_LORA_CS, LOW);
    SPI.transfer(0x84);
    SPI.transfer(0x00);
    digitalWrite(PIN_LORA_CS, HIGH);
    SPI.endTransaction();
}
// LTR-553ALS light/proximity sensor: not used. It starts in standby; this
// makes sure (ALS_CONTR 0x80 and PS_CONTR 0x81 = standby, a few uA).
void lightSensorStandby() {
    for (uint8_t reg : {0x80, 0x81}) {
        Wire.beginTransmission(I2C_ADDR_LTR553);
        Wire.write(reg);
        Wire.write(0x00);
        Wire.endTransmission();
    }
}
}  // namespace

void begin() {
    // Back from deep sleep: let go of the levels held while asleep.
    gpio_deep_sleep_hold_dis();
    for (int pin : kHeldPins) gpio_hold_dis((gpio_num_t)pin);
    // The e-paper, SD card and LoRa share one SPI bus: deselect all of them
    // before anything drives SCK/MOSI.
    for (int cs : {PIN_EPD_CS, PIN_SD_CS, PIN_LORA_CS}) {
        pinMode(cs, OUTPUT);
        digitalWrite(cs, HIGH);
    }
    pinMode(PIN_LORA_RST, OUTPUT);
    digitalWrite(PIN_LORA_RST, HIGH);

    pinMode(PIN_MOTOR, OUTPUT);  // vibration motor: not used, kept off
    digitalWrite(PIN_MOTOR, LOW);

    ledcSetup(kBacklightChannel, 5000, 8);
    ledcAttachPin(PIN_KB_BACKLIGHT, kBacklightChannel);
    ledcWrite(kBacklightChannel, 0);

    for (int en : {PIN_EN_GPS, PIN_EN_1V8, PIN_EN_LORA, PIN_EN_MODEM}) {
        pinMode(en, OUTPUT);
    }
    // GPS hangs off its own UART, so its rail can be cut (radiosOff below).
    // The 4G modem is not used: its supply stays off for good (and its power
    // key low), also through deep sleep (kHeldPins).
    digitalWrite(PIN_EN_MODEM, LOW);
    pinMode(PIN_MODEM_PWRKEY, OUTPUT);
    digitalWrite(PIN_MODEM_PWRKEY, LOW);
    // LoRa (shared SPI) and the IMU (shared I2C) stay powered but are never
    // initialised: cutting their supply while the shared bus lines are driven
    // would back-feed them through those lines. Without firmware the IMU
    // (BHI260AP) stays in its boot loader with the sensors suspended, which
    // its data sheet puts at about 8 uA.
    digitalWrite(PIN_EN_LORA, HIGH);
    digitalWrite(PIN_EN_1V8, HIGH);
    delay(50);  // let the rails settle before talking to the parts

    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI);
    radiosOff();
    lightSensorStandby();
}

void radiosOff() {
    digitalWrite(PIN_EN_GPS, LOW);
    loraSleep();
}

void setKeyboardBacklight(uint8_t level) { ledcWrite(kBacklightChannel, level); }

}  // namespace board
