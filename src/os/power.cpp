#include "power.h"

#include <Preferences.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <lvgl.h>
#include <time.h>

#include "board.h"
#include "display_port.h"
#include "features.h"
#include "hw/hw.h"
#include "tdeck_pins.h"
#include "net.h"
#include "shell.h"
#include "webfiles.h"

extern "C" {
LV_FONT_DECLARE(book_serif_18)
}

namespace os::power {

namespace {

uint32_t sleepAfter = 60;  // seconds, 0 = never
constexpr uint32_t kDeepAfterLockS = 10 * 60;  // deep sleep this long after locking
constexpr uint32_t kDeepAfterIdleS = 30 * 60;  // or this long idle when the lock is off ("Never")
Preferences prefs;
enum class Pending : uint8_t { None, Sleep, Off } pending = Pending::None;  // set by the menu

// ---------------------------------------------------------------- CPU speed

// 80 MHz while nothing happens (about a third of the power of 240 MHz),
// full speed on any input and for heavy work (keepFast()). Never changed
// while the Wi-Fi radio runs: switching the clock under Wi-Fi crashes the
// chip (interrupt watchdog), so Wi-Fi holds full speed (holdFast()).
uint32_t fastUntil = 0;
bool fast = true;
int holds = 0;

void setFast(bool on) {
    if (holds > 0) on = true;
    if (on == fast) return;
    fast = on;
    setCpuFrequencyMhz(on ? 240 : 80);
}

// ---------------------------------------------------------------- lock screen

lv_obj_t *lockBattery = nullptr;
String readingTitle;  // the book open in the Reader ("" = none), for the lock screen
int readingPercent = -1;
constexpr int kLowPercent = 10;   // a warning
constexpr int kEmptyPercent = 3;  // powers off before the battery runs flat

// A padlock drawn from shapes (the fonts have no lock glyph).
void drawPadlock(lv_obj_t *parent) {
    lv_obj_t *lock = lv_obj_create(parent);
    lv_obj_remove_style_all(lock);
    lv_obj_set_size(lock, 60, 64);
    lv_obj_align(lock, LV_ALIGN_TOP_MID, 0, 80);
    lv_obj_clear_flag(lock, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *shackle = lv_arc_create(lock);
    lv_obj_remove_style_all(shackle);
    lv_obj_clear_flag(shackle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(shackle, 36, 36);
    lv_obj_set_pos(shackle, 12, 0);
    lv_arc_set_bg_angles(shackle, 180, 0);
    lv_obj_set_style_arc_width(shackle, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(shackle, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(shackle, false, LV_PART_MAIN);

    lv_obj_t *body = lv_obj_create(lock);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, 52, 40);
    lv_obj_set_pos(body, 4, 18);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(body, lv_color_black(), 0);
    lv_obj_set_style_radius(body, 6, 0);

    lv_obj_t *hole = lv_obj_create(body);
    lv_obj_remove_style_all(hole);
    lv_obj_set_size(hole, 10, 10);
    lv_obj_center(hole);
    lv_obj_set_style_bg_opa(hole, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(hole, lv_color_white(), 0);
    lv_obj_set_style_radius(hole, LV_RADIUS_CIRCLE, 0);
}

// No clock: the screen is drawn once and the CPU sleeps until something
// happens (a key or BOOT). With a book open, its title and progress too.
lv_obj_t *buildLockScreen() {
    lv_obj_t *scr = lv_obj_create(nullptr);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    drawPadlock(scr);
    lv_obj_t *lock = lv_obj_get_child(scr, 0);

    lv_obj_t *hint = lv_label_create(scr);
    lv_label_set_text(hint, "Press any key");
    if (readingTitle.isEmpty()) {
        lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
        lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 170);
    } else {
        lv_obj_align(lock, LV_ALIGN_TOP_MID, 0, 40);
        lv_obj_t *title = lv_label_create(scr);
        lv_obj_set_style_text_font(title, &book_serif_18, 0);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_width(title, 220);
        lv_obj_set_height(title, 3 * lv_font_get_line_height(&book_serif_18));  // at most 3 lines
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_label_set_text(title, readingTitle.c_str());
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 128);
        lv_obj_t *pct = lv_label_create(scr);
        lv_obj_set_style_text_font(pct, &lv_font_montserrat_16, 0);
        lv_label_set_text_fmt(pct, "%d%% read", readingPercent);
        lv_obj_align(pct, LV_ALIGN_TOP_MID, 0, 128 + 3 * lv_font_get_line_height(&book_serif_18) + 6);
        lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, 0);
        lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -48);
    }

    lockBattery = lv_label_create(scr);
    lv_obj_set_style_text_font(lockBattery, &lv_font_montserrat_14, 0);
    lv_obj_align(lockBattery, LV_ALIGN_BOTTOM_MID, 0, -20);
    return scr;
}

void updateLockScreen() {
    const int pct = hw::batteryPercent();
    if (pct >= 0) {
        lv_label_set_text_fmt(lockBattery, "Battery %d%%%s", pct, hw::usbPowered() ? "  " LV_SYMBOL_CHARGE : "");
    } else {
        lv_label_set_text(lockBattery, "");
    }
}

bool bootDown() { return digitalRead(PIN_BOOT) == LOW; }

// USB power, read from the charger at most once a second.
bool usbNow() {
    static bool usb = false;
    static uint32_t checked = 0;
    if (!checked || millis() - checked > 1000) {
        usb = hw::usbPowered();
        checked = millis() | 1;
    }
    return usb;
}

void off(const char *text);

// Loads `scr` with nothing over it: menus and dialogs (on the top layer)
// stay hidden until sleepNow() wakes up.
void showOnly(lv_obj_t *scr) {
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    lv_scr_load(scr);
}

// Once a minute on battery: a warning at kLowPercent, and at kEmptyPercent
// a clean power-off (a message on screen) before the battery runs flat.
void checkBattery() {
    static uint32_t last = 0;
    static bool warned = false;
    if (last && millis() - last < 60000) return;
    last = millis() | 1;
    const int pct = hw::batteryPercent();
    if (pct < 0 || usbNow()) {
        warned = false;
        return;
    }
    if (pct <= kEmptyPercent) {
        Serial.println("power: battery empty");
        off(LV_SYMBOL_BATTERY_EMPTY "\n\nBattery empty\n\nCharge it, then\npress BOOT to start");
    }
    if (pct > kLowPercent) {
        warned = false;
    } else if (!warned) {
        warned = true;
        static char text[48];
        snprintf(text, sizeof text, "Battery low (%d%%).\nCharge it soon.", pct);
        ui::message(text);
    }
}

void touchOff() { hw::setTouchPower(false); }
void touchBack() { hw::setTouchPower(features::enabled(features::Touch)); }

class NullPrint : public Print {
    size_t write(uint8_t) override { return 1; }
} quiet;

// The deepest sleep: everything off but the wake-up logic; waking restarts
// the device. Output pins keep their level (rails, chip selects, keyboard
// light off) so nothing floats meanwhile.
[[noreturn]] void deepSleep(bool keyWakes) {
    display::waitIdle();
    display::powerOff();
    net::suspend(true);
    touchOff();  // its reset line is held low through deep sleep (kHeldPins)
    board::radiosOff();
    ledcDetachPin(PIN_KB_BACKLIGHT);
    pinMode(PIN_KB_BACKLIGHT, OUTPUT);
    digitalWrite(PIN_KB_BACKLIGHT, LOW);
    for (int pin : board::kHeldPins) gpio_hold_en((gpio_num_t)pin);
    gpio_deep_sleep_hold_en();

    while (bootDown()) delay(10);
    delay(50);
    rtc_gpio_pullup_en(GPIO_NUM_0);
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);  // BOOT pressed
    if (keyWakes) {
        hw::clearKeyboard();  // INT high again, low on the next key
        rtc_gpio_pullup_en((gpio_num_t)PIN_KB_INT);
        esp_sleep_enable_ext1_wakeup(1ULL << PIN_KB_INT, ESP_EXT1_WAKEUP_ANY_LOW);
    }
    Serial.println("power: deep sleep");
    delay(20);  // let the log line go out (no Serial.flush(): it hangs without a reader)
    esp_deep_sleep_start();
}

// Waits until a key or BOOT wakes us. On battery the CPU is in light sleep;
// after kDeepAfterLockS it goes into deep sleep instead.
void sleepUntilKey() {
    const time_t asleepSince = time(nullptr);
    while (true) {
        hw::clearKeyboard();
        if (bootDown()) return;
        if (hw::usbPowered()) {
            // Stay awake so USB keeps working; poll like the sleeping CPU would wake.
            while (hw::usbPowered()) {
                if (bootDown() || hw::pollKeyboard(quiet)) return;
                if (Serial.available()) return;  // a console command: wake to run it
                delay(30);
            }
            continue;  // unplugged: sleep properly
        }

        gpio_wakeup_enable(GPIO_NUM_15, GPIO_INTR_LOW_LEVEL);  // keyboard INT
        gpio_wakeup_enable(GPIO_NUM_0, GPIO_INTR_LOW_LEVEL);   // BOOT
        esp_sleep_enable_gpio_wakeup();
        // The timer: time to go into deep sleep.
        const uint32_t slept = time(nullptr) - asleepSince;
        esp_sleep_enable_timer_wakeup((uint64_t)(slept >= kDeepAfterLockS ? 1 : kDeepAfterLockS - slept) * 1000000ULL);
        delay(5);  // let the last log line go out (no Serial.flush(): it hangs without a reader)
        esp_light_sleep_start();
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
        if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) return;  // key or BOOT
        if ((uint32_t)(time(nullptr) - asleepSince) >= kDeepAfterLockS) deepSleep(true);
    }
}

}  // namespace

void begin() {
    prefs.begin("power", false);
    sleepAfter = prefs.getUInt("sleep", 60);
    if (prefs.isKey("deep")) prefs.remove("deep");  // the deep sleep time is fixed now
}

void loop() {
    if (pending != Pending::None) {  // from the menu: run here, outside LVGL's handlers
        const Pending p = pending;
        pending = Pending::None;
        if (p == Pending::Sleep) sleepNow();
        if (p == Pending::Off) powerOff();
        return;
    }
    checkBattery();
    const uint32_t idle = lv_disp_get_inactive_time(nullptr);
    setFast(idle < 3000 || (int32_t)(fastUntil - millis()) > 0 || webfiles::active());
    if (sleepAfter == 0) {  // no lock: deep sleep after a long time idle (not on USB)
        if (idle >= kDeepAfterIdleS * 1000UL && !usbNow() && !webfiles::active()) {
            Serial.println("power: idle, deep sleep");
            setFast(true);
            showOnly(buildLockScreen());
            updateLockScreen();
            display::cleanNow();
            deepSleep(true);
        }
        return;
    }
    if (idle >= sleepAfter * 1000UL) sleepNow();
}

// ---------------------------------------------------------------- naps

namespace {

constexpr uint32_t kNapAfterInputMs = 500;  // awake and responsive right after input
constexpr uint32_t kNapMaxMs = 1000;
constexpr uint32_t kNapMinMs = 10;          // shorter is not worth the trip

bool isInputTimer(const lv_timer_t *t) {
    for (lv_indev_t *i = lv_indev_get_next(nullptr); i; i = lv_indev_get_next(i))
        if (i->driver && i->driver->read_timer == t) return true;
    return false;
}

// Until LVGL's next timer is due, leaving out the input and screen refresh
// timers (input wakes the CPU; the screen is redrawn only after a change).
uint32_t lvglWaitMs() {
    lv_disp_t *disp = lv_disp_get_default();
    if (!disp || disp->inv_p) return 0;  // something to draw
    uint32_t wait = kNapMaxMs;
    for (lv_timer_t *t = lv_timer_get_next(nullptr); t; t = lv_timer_get_next(t)) {
        if (t->paused || t == disp->refr_timer || isInputTimer(t)) continue;
        const uint32_t elapsed = lv_tick_elaps(t->last_run);
        if (elapsed >= t->period) return 0;
        wait = LV_MIN(wait, t->period - elapsed);
    }
    return wait;
}

}  // namespace

void nap() {
    // Not with Wi-Fi (it needs the CPU), USB (the console) or the keyboard
    // light on (its PWM stops in light sleep), and not while typing.
    if (holds > 0 || webfiles::active() || usbNow()) return;
    if (features::enabled(features::KeyBacklight)) return;
    if (lv_disp_get_inactive_time(nullptr) < kNapAfterInputMs) return;
    if (hw::keysPending() || hw::keysDown() || bootDown()) return;
    const uint32_t ms = LV_MIN(lvglWaitMs(), display::napMs());
    if (ms < kNapMinMs) return;

    const bool refreshing = display::refreshing();
    gpio_wakeup_enable((gpio_num_t)PIN_KB_INT, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable(GPIO_NUM_0, GPIO_INTR_LOW_LEVEL);  // BOOT
    if (refreshing) gpio_wakeup_enable((gpio_num_t)PIN_EPD_BUSY, GPIO_INTR_HIGH_LEVEL);  // refresh done
    hw::napWake(true);
    esp_sleep_enable_gpio_wakeup();
    esp_sleep_enable_timer_wakeup((uint64_t)ms * 1000ULL);
    esp_light_sleep_start();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    hw::napWake(false);
    if (refreshing) gpio_wakeup_disable((gpio_num_t)PIN_EPD_BUSY);
}

void holdFast(bool on) {
    if (on) {
        holds++;
        setFast(true);  // before the radio starts
    } else if (holds > 0) {
        holds--;  // power::loop() slows down later, with the radio off
    }
}

void keepFast(uint32_t ms) {
    fastUntil = millis() + ms;
    setFast(true);
}

void sleepNow() {
    Serial.println("power: sleeping");
    setFast(true);  // draw the lock screen quickly
    lv_obj_t *previous = lv_scr_act();
    lv_obj_t *lock = buildLockScreen();
    updateLockScreen();
    showOnly(lock);
    display::cleanNow();
    display::powerOff();

    net::suspend(true);
    touchOff();
    board::setKeyboardBacklight(0);
    setFast(false);

    // Holding BOOT puts us to sleep: only a new press of it wakes us.
    while (bootDown()) delay(10);
    delay(50);
    sleepUntilKey();

    setFast(true);
    // Awake: don't let the key that woke us type anything.
    while (bootDown()) delay(10);
    delay(50);
    hw::clearKeyboard();
    Serial.println("power: awake");

    if (features::enabled(features::KeyBacklight)) board::setKeyboardBacklight(board::kKeyboardLightOn);
    touchBack();
    net::suspend(false);
    lv_scr_load(previous);
    lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);  // open menus and dialogs back
    lv_obj_del(lock);
    display::requestClean();
    lv_disp_trig_activity(nullptr);
}

void restart() {
    display::waitIdle();
    display::powerOff();
    ESP.restart();
}

namespace {

// Shows `text` and goes into deep sleep until BOOT.
[[noreturn]] void off(const char *text) {
    setFast(true);
    lv_obj_t *scr = lv_obj_create(nullptr);
    lv_obj_t *l = lv_label_create(scr);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    showOnly(scr);
    display::cleanNow();
    board::setKeyboardBacklight(0);
    deepSleep(false);  // BOOT only
}

}  // namespace

void powerOff() {
    Serial.println("power: off");
    off(LV_SYMBOL_POWER "\n\nPowered off\n\nPress BOOT to start");
}

namespace {

lv_obj_t *menu = nullptr;

void closeMenu() {
    if (!menu) return;
    ui::closeModal(menu);
    menu = nullptr;
    display::requestClean();  // overlay gone: redraw what was under it cleanly
}

void onSleep(lv_event_t *) {
    closeMenu();
    pending = Pending::Sleep;
}
void onRestart(lv_event_t *) { restart(); }
void onOff(lv_event_t *) {
    closeMenu();
    pending = Pending::Off;
}
void onCancel(lv_event_t *) { closeMenu(); }

lv_obj_t *menuButton(lv_obj_t *parent, const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, LV_PCT(100), 46);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

}  // namespace

void showMenu() {
    if (menu) return;
    // A panel on the top layer, over whatever is on screen.
    menu = lv_obj_create(lv_layer_top());
    lv_obj_set_size(menu, 200, LV_SIZE_CONTENT);
    lv_obj_center(menu);
    lv_obj_set_style_border_width(menu, 3, 0);
    lv_obj_set_style_radius(menu, 12, 0);
    lv_obj_set_style_pad_all(menu, 10, 0);
    lv_obj_set_style_pad_gap(menu, 8, 0);
    lv_obj_set_flex_flow(menu, LV_FLEX_FLOW_COLUMN);
    ui::pushModal(menu, closeMenu);  // keys: Space moves, Enter picks, Sym + Backspace cancels
    menuButton(menu, LV_SYMBOL_EYE_CLOSE "  Sleep", onSleep);
    menuButton(menu, LV_SYMBOL_REFRESH "  Restart", onRestart);
    menuButton(menu, LV_SYMBOL_POWER "  Power off", onOff);
    lv_group_focus_obj(menuButton(menu, "Cancel", onCancel));  // nothing happens by mistake
    display::requestClean();  // an overlay over the whole screen: one clean refresh
}

uint32_t sleepAfterSeconds() { return sleepAfter; }

void setReading(const String &title, int percent) {
    readingTitle = title;
    readingPercent = percent;
}

void setSleepAfterSeconds(uint32_t s) {
    sleepAfter = s;
    prefs.putUInt("sleep", s);
}

}  // namespace os::power
