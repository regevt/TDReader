#include "power.h"

#include <Preferences.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <lvgl.h>
#include <time.h>

#include "board.h"
#include "display/epd.h"
#include "display_port.h"
#include "features.h"
#include "hw/hw.h"
#include "tdeck_pins.h"
#include "net.h"
#include "shell.h"
#include "webfiles.h"

namespace os::power {

namespace {

uint32_t sleepAfter = 60;  // seconds, 0 = never
Preferences prefs;
enum class Pending : uint8_t { None, Sleep, Off } pending = Pending::None;  // set by the menu

// ---------------------------------------------------------------- usage

// Measured on battery only (charging hides what the device draws).
// Awake: the gauge's current, sampled every 10 s. Asleep: the capacity used
// over sleeps of 15 minutes or more (the gauge counts in whole mAh), kept
// across deep sleep.
float awakeSum = 0;
uint32_t awakeSamples = 0;
RTC_DATA_ATTR uint32_t sleptMah = 0, sleptSeconds = 0;
RTC_DATA_ATTR uint16_t deepStartMah = 0;
RTC_DATA_ATTR time_t deepStartTime = 0;  // 0 = not in a measured deep sleep

void sampleAwake() {
    static uint32_t last = 0;
    if (millis() - last < 10000) return;
    last = millis();
    const hw::BatteryInfo b = hw::batteryInfo();
    if (!b.gaugeOk || b.usb) return;
    awakeSum += -b.milliamps;
    awakeSamples++;
}

void addSleep(uint16_t startMah, time_t start, const hw::BatteryInfo &end) {
    const time_t secs = time(nullptr) - start;
    if (!end.gaugeOk || end.usb || secs < 15 * 60 || end.remainingMah > startMah) return;
    sleptMah += startMah - end.remainingMah;
    sleptSeconds += secs;
}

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
// happens (a key or BOOT).
lv_obj_t *buildLockScreen() {
    lv_obj_t *scr = lv_obj_create(nullptr);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    drawPadlock(scr);

    lv_obj_t *hint = lv_label_create(scr);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
    lv_label_set_text(hint, "Press any key");
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 170);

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

class NullPrint : public Print {
    size_t write(uint8_t) override { return 1; }
} quiet;

uint32_t deepAfter = 3600;  // seconds asleep before deep sleep, 0 = never

// The deepest sleep: everything off but the wake-up logic; waking restarts
// the device. Output pins keep their level (rails, chip selects, keyboard
// light off) so nothing floats meanwhile.
[[noreturn]] void deepSleep(bool keyWakes) {
    display::waitIdle();
    epd::powerOff();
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
    const hw::BatteryInfo b = hw::batteryInfo();
    if (keyWakes && b.gaugeOk && !b.usb) {
        deepStartMah = b.remainingMah;
        deepStartTime = time(nullptr);
    }
    Serial.println("power: deep sleep");
    delay(20);  // let the log line go out (no Serial.flush(): it hangs without a reader)
    esp_deep_sleep_start();
}

// Waits until a key or BOOT wakes us. On battery the CPU is in light sleep;
// after `deepAfter` it goes into deep sleep instead.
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
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
        if (deepAfter) {  // the timer: time to go into deep sleep
            const uint32_t slept = time(nullptr) - asleepSince;
            esp_sleep_enable_timer_wakeup((uint64_t)(slept >= deepAfter ? 1 : deepAfter - slept) * 1000000ULL);
        }
        delay(5);  // let the last log line go out (no Serial.flush(): it hangs without a reader)
        esp_light_sleep_start();
        if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) return;  // key or BOOT
        if (deepAfter && (uint32_t)(time(nullptr) - asleepSince) >= deepAfter) deepSleep(true);
    }
}

}  // namespace

void begin() {
    prefs.begin("power", false);
    sleepAfter = prefs.getUInt("sleep", 60);
    deepAfter = prefs.getUInt("deep", 3600);
    if (deepAfter && deepAfter < 3600) deepAfter = 3600;  // the 5-minute test choice is gone: 1 hour
    // Back from a measured deep sleep: count it.
    const esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (deepStartTime && (cause == ESP_SLEEP_WAKEUP_EXT0 || cause == ESP_SLEEP_WAKEUP_EXT1 ||
                          cause == ESP_SLEEP_WAKEUP_TIMER)) {
        addSleep(deepStartMah, deepStartTime, hw::batteryInfo());
    }
    deepStartTime = 0;
}

void loop() {
    if (pending != Pending::None) {  // from the menu: run here, outside LVGL's handlers
        const Pending p = pending;
        pending = Pending::None;
        if (p == Pending::Sleep) sleepNow();
        if (p == Pending::Off) powerOff();
        return;
    }
    const uint32_t idle = lv_disp_get_inactive_time(nullptr);
    setFast(idle < 3000 || (int32_t)(fastUntil - millis()) > 0 || webfiles::active());
    sampleAwake();
    if (sleepAfter == 0) return;
    if (idle >= sleepAfter * 1000UL) sleepNow();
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
    lv_scr_load(lock);
    display::cleanNow();
    epd::powerOff();

    net::suspend(true);
    board::setKeyboardBacklight(0);
    const hw::BatteryInfo before = hw::batteryInfo();
    const time_t since = time(nullptr);
    setFast(false);

    sleepUntilKey();

    setFast(true);
    if (before.gaugeOk && !before.usb) addSleep(before.remainingMah, since, hw::batteryInfo());
    // Awake: don't let the key that woke us type anything.
    while (bootDown()) delay(10);
    delay(50);
    hw::clearKeyboard();
    Serial.println("power: awake");

    if (features::enabled(features::KeyBacklight)) board::setKeyboardBacklight(160);
    net::suspend(false);
    lv_scr_load(previous);
    lv_obj_del(lock);
    display::requestClean();
    lv_disp_trig_activity(nullptr);
}

void restart() {
    display::waitIdle();
    epd::powerOff();
    ESP.restart();
}

void powerOff() {
    Serial.println("power: off");
    setFast(true);
    lv_obj_t *scr = lv_obj_create(nullptr);
    lv_obj_t *l = lv_label_create(scr);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, LV_SYMBOL_POWER "\n\nPowered off\n\nPress BOOT to start");
    lv_obj_center(l);
    lv_scr_load(scr);
    display::cleanNow();
    board::setKeyboardBacklight(0);
    deepSleep(false);  // BOOT only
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

void setSleepAfterSeconds(uint32_t s) {
    sleepAfter = s;
    prefs.putUInt("sleep", s);
}

uint32_t deepSleepAfterSeconds() { return deepAfter; }

void setDeepSleepAfterSeconds(uint32_t s) {
    deepAfter = s;
    prefs.putUInt("deep", s);
}

Usage usage() {
    Usage u;
    u.awakeMa = awakeSamples ? awakeSum / awakeSamples : -1;
    u.awakeMinutes = awakeSamples * 10 / 60;
    u.asleepMa = sleptSeconds ? sleptMah * 3600.0f / sleptSeconds : -1;
    u.asleepMinutes = sleptSeconds / 60;
    return u;
}

}  // namespace os::power
