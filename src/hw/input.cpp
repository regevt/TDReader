#include <Adafruit_TCA8418.h>
#include <CST328.h>
#include <Wire.h>
#include <driver/gpio.h>

#include "hw.h"
#include "tdeck_pins.h"

namespace hw {

// Keymap. Rows/columns as read below (columns wired right-to-left). Layers
// follow the keycaps (and Meshtastic's T-Deck Pro driver): normal, Shift,
// Sym. Alt gives arrows (e/s/f/x) and Esc (q). Modifier codes: 1 Shift,
// 2 Sym, 3 Alt; letters, space, backspace (r1 c9) and enter (r2 c9) checked
// on the device.
enum : char { kShift = 1, kSym = 2, kAlt = 3, kMic = 4 };
static const char kNormal[KB_ROWS][KB_COLS] = {
    {'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p'},
    {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', kKeyBackspace},
    {kAlt, 'z', 'x', 'c', 'v', 'b', 'n', 'm', '$', kKeyEnter},
    {0, 0, 0, 0, 0, kShift, kMic, ' ', kSym, kShift},
};
static const char kShifted[KB_ROWS][KB_COLS] = {
    {'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P'},
    {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', kKeyBackspace},
    {kAlt, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '$', kKeyEnter},
    {0, 0, 0, 0, 0, kShift, kMic, ' ', kSym, kShift},
};
static const char kSymbols[KB_ROWS][KB_COLS] = {
    {'#', '1', '2', '3', '(', ')', '_', '-', '+', '@'},
    {'*', '4', '5', '6', '/', ':', ';', '\'', '"', kKeyBackspace},
    {kAlt, '7', '8', '9', '?', '!', ',', '.', '$', kKeyEnter},
    {0, 0, 0, 0, 0, kShift, '0', ' ', kSym, kShift},
};

// Shift and Sym are sticky for one key: press one, then the key. Pressing
// it again cancels. Alt is a mode: E/S/F/X are arrows until Alt is pressed
// again or a letter is typed (Space, Backspace and Enter keep it on).
// Alt + T switches touch on or off.
static uint8_t modifiers = 0;  // bit 0 Shift, 1 Sym, 2 Alt
static uint8_t shiftsHeld = 0;  // Shift keys physically down (there are two)
// Sym acts on release: a long hold is the keyboard light instead, and a key
// pressed while Sym is down gets Sym (and Sym isn't left on afterwards).
constexpr uint32_t kSymHoldMs = 2000;
static bool symDown = false, symUsed = false;
static uint32_t symDownAt = 0;
static int heldKey = -1;  // the last non-modifier key, while it is down

static char altKey(char normal) {
    switch (normal) {
        case 'e': return kKeyUp;
        case 'x': return kKeyDown;
        case 's': return kKeyLeft;
        case 'f': return kKeyRight;
        case 'q': return kKeyEsc;
        case 't': return kKeyTouch;
        default: return 0;
    }
}

static Adafruit_TCA8418 keypad;
static bool keypadOk = false;

static CST328 touch;
static bool touchOk = false;

bool beginKeyboard() {
    keypadOk = keypad.begin(I2C_ADDR_KEYBOARD, &Wire);
    if (!keypadOk) return false;
    keypad.matrix(KB_ROWS, KB_COLS);
    keypad.flush();
    keypad.enableInterrupts();  // INT (GPIO 15) goes low on key events: wakes from sleep
    keypad.writeRegister(TCA8418_REG_INT_STAT, 0x1F);
    pinMode(PIN_KB_INT, INPUT_PULLUP);
    return true;
}

// Key events (TCA8418 format) waiting to be handled.
constexpr uint8_t kRingSize = 64;
static uint8_t ring[kRingSize];
static uint8_t ringHead = 0, ringTail = 0;

void serviceKeyboard() {
    if (!keypadOk) return;
    // Interrupt driven: the TCA8418 pulls INT (GPIO 15) low while events wait
    // in its FIFO, so the bus is only used when a key changed. A check once a
    // second regardless is a safety net (costs one read).
    static uint32_t lastCheck = 0;
    if (digitalRead(PIN_KB_INT) == HIGH && millis() - lastCheck < 1000) return;
    lastCheck = millis();
    while (keypad.available() > 0) {
        const uint8_t ev = keypad.getEvent();
        const uint8_t next = (ringHead + 1) % kRingSize;
        if (next != ringTail) {  // full: drop (64 events is a lot of typing)
            ring[ringHead] = ev;
            ringHead = next;
        }
    }
    keypad.writeRegister(TCA8418_REG_INT_STAT, 0x1F);  // release INT (every cause, so it can't stay low)
}

char pollKeyboard(Print &out) {
    if (!keypadOk) return 0;
    serviceKeyboard();  // first: a release still waiting in the chip is not a hold
    if (ringHead == ringTail && symDown && !symUsed && millis() - symDownAt >= kSymHoldMs) {
        symUsed = true;  // fires while Sym is still held
        return kKeyLight;
    }
    char pressed = 0;
    while (!pressed && ringHead != ringTail) {  // one key per call: the rest stay buffered
        const uint8_t ev = ring[ringTail];
        ringTail = (ringTail + 1) % kRingSize;
        bool down = ev & 0x80;
        uint8_t key = (ev & 0x7F);  // 1-based key number from the TCA8418
        if (key < 1 || key > KB_ROWS * KB_COLS) continue;
        uint8_t idx = key - 1;
        uint8_t row = idx / KB_COLS;
        uint8_t col = (KB_COLS - 1) - idx % KB_COLS;  // columns are wired right-to-left
        const char base = kNormal[row][col];
        out.printf("key %s r%u c%u\n", down ? "down" : "up  ", row, col);
        if (base == kShift) {
            if (!down) {
                if (shiftsHeld) shiftsHeld--;
            } else if (++shiftsHeld == 2) {  // both Shift keys: the cheat sheet
                modifiers = 0;
                pressed = kKeyHelp;
            } else {
                modifiers ^= 1;
                pressed = kKeyModifier;  // still counts as a key (wakes the screen)
            }
            continue;
        }
        if (base == kSym) {
            if (down) {
                symDown = true;
                symUsed = false;
                symDownAt = millis();
            } else if (symDown) {
                symDown = false;
                if (!symUsed) {
                    modifiers ^= 2;
                    pressed = kKeyModifier;
                }
            }
            continue;
        }
        if (!down) {
            if (idx == heldKey) heldKey = -1;
            continue;
        }
        if (base == kAlt) {
            modifiers ^= 4;
            pressed = kKeyModifier;
            continue;
        }
        heldKey = idx;
        const bool sym = (modifiers & 2) || symDown;
        if (symDown) symUsed = true;
        char c = 0;
        if (modifiers & 4) {
            c = altKey(base);
            if (!c && base != ' ' && base != kKeyBackspace && base != kKeyEnter) modifiers &= ~4;  // typing again
            if (c == kKeyTouch) modifiers &= ~4;  // a one-off, not navigation
        }
        if (c) {
        } else if (sym) {
            c = base == kKeyEnter ? kKeySave : base == kKeyBackspace ? kKeyCancel : kSymbols[row][col];
        } else if (modifiers & 1) {
            c = kShifted[row][col];
        } else {
            c = base;
        }
        if (c == kMic) c = kKeyMic;
        modifiers &= 4;  // Shift and Sym last one key; Alt stays
        pressed = c ? c : kKeyOther;
    }
    return pressed;
}

bool keyHeld() { return heldKey >= 0; }

bool keysDown() { return heldKey >= 0 || symDown || shiftsHeld > 0; }

bool keysPending() { return ringHead != ringTail; }

uint8_t keyboardModifiers() { return modifiers; }

char symbolFor(char c) {
    if (c == kKeyMic) return '0';
    for (int r = 0; r < KB_ROWS; r++)
        for (int col = 0; col < KB_COLS; col++)
            if (kNormal[r][col] == c || kShifted[r][col] == c) {
                const char s = kSymbols[r][col];
                return s >= 0x20 ? s : 0;
            }
    return 0;
}

void clearKeyboard() {
    modifiers = 0;
    shiftsHeld = 0;
    symDown = false;
    heldKey = -1;
    ringHead = ringTail = 0;
    if (!keypadOk) return;
    keypad.flush();
    keypad.writeRegister(TCA8418_REG_INT_STAT, 0x1F);
}

static volatile bool touchIrq = false;
static void IRAM_ATTR onTouchIrq() { touchIrq = true; }

bool beginTouch() {
    touchOk = touch.begin(Wire, PIN_TOUCH_RST, PIN_TOUCH_INT, I2C_ADDR_TOUCH);
    if (touchOk) attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), onTouchIrq, FALLING);
    return touchOk;
}

static bool touchAsleep = false;

void setTouchPower(bool on) {
    if (!touchOk || on == !touchAsleep) return;
    if (!on) {
        detachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT));
        pinMode(PIN_TOUCH_RST, OUTPUT);
        digitalWrite(PIN_TOUCH_RST, LOW);  // held in reset: no scanning
        touchAsleep = true;
        return;
    }
    touch.begin(Wire, PIN_TOUCH_RST, PIN_TOUCH_INT, I2C_ADDR_TOUCH);  // reset, boot, reporting mode
    touchIrq = false;
    attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), onTouchIrq, FALLING);
    touchAsleep = false;
}

void napWake(bool on) {
    if (!touchOk || touchAsleep) return;
    if (on) {
        // A level wake-up replaces the edge interrupt while napping.
        detachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT));
        gpio_wakeup_enable((gpio_num_t)PIN_TOUCH_INT, GPIO_INTR_LOW_LEVEL);
        return;
    }
    gpio_wakeup_disable((gpio_num_t)PIN_TOUCH_INT);
    if (digitalRead(PIN_TOUCH_INT) == LOW) touchIrq = true;  // a touch woke us
    attachInterrupt(digitalPinToInterrupt(PIN_TOUCH_INT), onTouchIrq, FALLING);
}

bool pollTouch(uint16_t &x, uint16_t &y) {
    // The INT line only signals the start of a touch: read on it, then keep
    // reading while the finger is down (and a moment after) so movement and
    // scrolling still work. Otherwise the bus stays quiet, apart from a check
    // once a second in case an edge was missed.
    if (!touchOk || touchAsleep) return false;
    static bool down = false;
    static uint32_t lastRead = 0, lastDown = 0;
    const uint32_t now = millis();
    if (!touchIrq && !down && now - lastDown > 300 && now - lastRead < 1000) return false;
    touchIrq = false;
    lastRead = now;
    CST328Point p;
    if (touch.read(&p, 1) == 0) {
        down = false;
        return false;
    }
    down = true;
    lastDown = now;
    x = p.x;
    y = p.y;
    return true;
}

}  // namespace hw
