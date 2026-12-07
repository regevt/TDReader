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
// Returns the typed character (0 if no new press). Shift and Sym are sticky
// for one key (press, then the key); Alt turns arrow mode on and off. All
// three return kKeyModifier. Sym acts when it is released, and held for
// 2 s it gives kKeyLight instead. Sym can also be
// held down while pressing the key. Prints every event to `out`.
constexpr char kKeyModifier = 0x01;
constexpr char kKeyMic = 0x05;    // the microphone key (Sym + mic = '0')
constexpr char kKeyLight = 0x06;  // Sym held: keyboard light on/off
constexpr char kKeyBackspace = '\b';
constexpr char kKeyEnter = '\n';
constexpr char kKeySave = 0x0E;    // Sym + Enter
constexpr char kKeyCancel = 0x0F;  // Sym + Backspace
constexpr char kKeyHelp = 0x10;    // both Shift keys held together
constexpr char kKeyEsc = 0x1B;     // Alt+Q
constexpr char kKeyUp = 0x11, kKeyDown = 0x12, kKeyLeft = 0x13, kKeyRight = 0x14;  // arrow mode E/X/S/F
constexpr char kKeyOther = 0x15;   // a key with nothing on this layer (still wakes the screen)
constexpr char kKeyTouch = 0x16;   // Alt + T: touch screen on/off (ends arrow mode)
char pollKeyboard(Print &out);
// Moves waiting key events from the keyboard chip into a buffer, so none
// are lost while the main loop is blocked (an e-paper refresh). Cheap when
// nothing changed.
void serviceKeyboard();
// Key events are buffered and not handled yet.
bool keysPending();
// The last key returned is still held down (for repeats).
bool keyHeld();
// Any key is physically down (Shift, Sym and held keys included).
bool keysDown();
// Modifiers waiting for their key: bit 0 Shift, 1 Sym; bit 2 arrow mode (Alt).
uint8_t keyboardModifiers();
// The Sym-layer character of a key that typed `c` ('w' -> '1'); 0 if none.
char symbolFor(char c);
// Drops pending key events and releases the keyboard's INT line (GPIO 15),
// which goes low on the next key press: used to wake from sleep.
void clearKeyboard();
// Touch off: the touch chip is held in reset (it stops scanning); on: it is
// started again (~0.1 s).
void setTouchPower(bool on);
// Light sleep naps (os::power): true before napping lets a touch wake the
// CPU, false after restores the touch interrupt.
void napWake(bool on);
// Returns true and fills x/y when a finger is down.
bool pollTouch(uint16_t &x, uint16_t &y);

}  // namespace hw
