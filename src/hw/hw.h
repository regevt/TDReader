// Peripheral bring-up and polling. Each begin*() returns true when the part
// answered and was configured; poll*() functions are cheap and non-blocking.
#pragma once

#include <Arduino.h>

namespace hw {

// Power: BQ25896 charger + BQ27220 fuel gauge.
bool beginCharger();
bool beginGauge();
void printPower(Print &out);
int batteryPercent();  // 0..100, -1 if the gauge is missing
bool usbPowered();     // USB (VBUS) connected

struct BatteryInfo {
    bool gaugeOk;
    int percent;
    uint16_t millivolts;
    int16_t milliamps;  // + charging, - draining
    uint16_t remainingMah, fullMah;
    float tempC;
    bool usb;
    const char *charger;  // charger state, e.g. "Fast Charging"
};
BatteryInfo batteryInfo();
const char *chargerState();  // power.cpp

// Input.
bool beginKeyboard();
bool beginTouch();
// Returns the typed character (0 if no new press). Shift, Sym and Alt are
// sticky (press, then the key) and return kKeyModifier. Prints every event
// to `out`.
constexpr char kKeyModifier = 0x01;
constexpr char kKeyBackspace = '\b';
constexpr char kKeyEnter = '\n';
constexpr char kKeyEsc = 0x1B;  // Alt+Q
constexpr char kKeyUp = 0x11, kKeyDown = 0x12, kKeyLeft = 0x13, kKeyRight = 0x14;  // Alt+E/X/S/F
char pollKeyboard(Print &out);
constexpr char kKeyMic = 0x05;  // the microphone key (Sym + mic = '0')
constexpr char kKeyLight = 0x06;  // Shift and Space pressed together: keyboard light on/off
// The Sym-layer character of a key that typed `c` ('w' -> '1'); 0 if none.
char symbolFor(char c);
// Drops pending key events and releases the keyboard's INT line (GPIO 15),
// which goes low on the next key press: used to wake from sleep.
void clearKeyboard();
// Returns true and fills x/y when a finger is down.
bool pollTouch(uint16_t &x, uint16_t &y);

}  // namespace hw
