#include "input_port.h"

#include <Preferences.h>

#include "board.h"
#include "features.h"
#include "hw/hw.h"
#include "shell.h"

namespace os::input {

namespace {

constexpr uint8_t kLightOn = 160;  // keyboard light level (as features.cpp)

lv_indev_drv_t touchDrv, keyDrv;
lv_indev_t *touchIndev = nullptr;
lv_indev_t *keyIndev = nullptr;
lv_group_t *keyGroup = nullptr;  // the focus group keys go to
lv_obj_t *pressedOn = nullptr;  // what had the focus when the key went down

// Touch: the CST328 reports while a finger is down; a short gap between
// reports still counts as pressed.
int16_t lastX = 0, lastY = 0;
uint32_t lastTouchMs = 0;
int16_t offX = 0, offY = 0;
bool wasDown = false;
int rawX = 0, rawY = 0;  // first point of the last touch

void readTouch(lv_indev_drv_t *, lv_indev_data_t *data) {
    uint16_t x, y;
    if (hw::pollTouch(x, y)) {
        if (!wasDown) {
            rawX = x;
            rawY = y;
        }
        wasDown = true;
        lastX = constrain((int)x + offX, 0, 239);
        lastY = constrain((int)y + offY, 0, 319);
        lastTouchMs = millis();
    } else if (millis() - lastTouchMs >= 60) {
        wasDown = false;
    }
    data->point.x = lastX;
    data->point.y = lastY;
    data->state = millis() - lastTouchMs < 60 ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// Keyboard. A key stays pressed for LVGL while it is held, so LVGL repeats
// it (Space and Backspace move the focus again and again). Keys typed while
// the screen was busy are all handed over in one go (continue_reading), so
// the next refresh shows them together instead of one refresh per letter.
class NullPrint : public Print {
    size_t write(uint8_t) override { return 1; }
} quiet;

uint32_t pendingKey = 0;
bool keyDown = false;
char queued = 0;  // a key that came while another was still down

uint32_t translate(char c) {
    switch (c) {
        case hw::kKeyBackspace: return LV_KEY_BACKSPACE;
        case hw::kKeyEnter: return LV_KEY_ENTER;
        case hw::kKeyEsc: return LV_KEY_ESC;
        case hw::kKeyUp: return LV_KEY_UP;
        case hw::kKeyDown: return LV_KEY_DOWN;
        case hw::kKeyLeft: return LV_KEY_LEFT;
        case hw::kKeyRight: return LV_KEY_RIGHT;
        default: return c >= 0x20 && c < 0x7F ? c : 0;
    }
}

// Modifier feedback: a badge in the corner while one waits for its key (or
// arrow mode is on), and
// one short blink of the keyboard light on every press (the light itself
// stays as it was).
lv_obj_t *badge = nullptr;

void showModifiers() {
    const uint8_t m = hw::keyboardModifiers();
    if (!badge) {
        if (!m) return;
        badge = lv_label_create(lv_layer_top());
        lv_obj_set_style_text_font(badge, &lv_font_montserrat_14, 0);
        lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(badge, lv_color_black(), 0);
        lv_obj_set_style_text_color(badge, lv_color_white(), 0);
        lv_obj_set_style_pad_hor(badge, 6, 0);
        lv_obj_set_style_pad_ver(badge, 2, 0);
        lv_obj_set_style_radius(badge, 4, 0);
        lv_obj_align(badge, LV_ALIGN_BOTTOM_RIGHT, -2, -2);
    }
    if (!m) {
        lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const char *one = m & 2 ? "SYM" : m & 1 ? "SHIFT" : nullptr;  // waiting for one key
    if (m & 4) lv_label_set_text_fmt(badge, one ? "ARROWS  %s" : "ARROWS", one);  // Alt: arrow mode
    else lv_label_set_text(badge, one);
    lv_obj_clear_flag(badge, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(badge);
}

void endBlink(lv_timer_t *) {
    board::setKeyboardBacklight(features::enabled(features::KeyBacklight) ? kLightOn : 0);
}

void blink() {
    board::setKeyboardBacklight(features::enabled(features::KeyBacklight) ? 0 : kLightOn);
    lv_timer_t *t = lv_timer_create(endBlink, 150, nullptr);
    lv_timer_set_repeat_count(t, 1);
}

// A short message at the bottom of the screen (e.g. "Touch off").
lv_obj_t *toast = nullptr;

void endToast(lv_timer_t *) {
    if (toast) lv_obj_del(toast);
    toast = nullptr;
}

void showToast(const char *text) {
    if (!toast) {
        toast = lv_label_create(lv_layer_top());
        lv_obj_set_style_bg_opa(toast, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(toast, lv_color_white(), 0);
        lv_obj_set_style_border_width(toast, 2, 0);
        lv_obj_set_style_border_color(toast, lv_color_black(), 0);
        lv_obj_set_style_radius(toast, 6, 0);
        lv_obj_set_style_pad_hor(toast, 10, 0);
        lv_obj_set_style_pad_ver(toast, 4, 0);
        lv_obj_align(toast, LV_ALIGN_BOTTOM_MID, 0, -24);
        lv_timer_t *t = lv_timer_create(endToast, 1500, nullptr);
        lv_timer_set_repeat_count(t, 1);
    }
    lv_label_set_text(toast, text);
}

bool isTextarea(lv_obj_t *o) { return o && lv_obj_check_type(o, &lv_textarea_class); }
bool isOpenDropdown(lv_obj_t *o) {
    return o && lv_obj_check_type(o, &lv_dropdown_class) && lv_dropdown_is_open(o);
}

// The rule (KEYBOARD.md). Returns the LVGL key to press, or 0 when the key
// was used here.
uint32_t route(char c) {
    lv_group_t *g = keyGroup;
    lv_obj_t *focused = g ? lv_group_get_focused(g) : nullptr;
    const bool menuField = ui::isMenuField(focused);
    const bool typing = isTextarea(focused) && (!menuField || lv_group_get_editing(g));
    switch (c) {
        case hw::kKeyModifier:
            blink();
            return 0;
        case hw::kKeyOther:
            return 0;
        case hw::kKeyLight:  // as the Settings switch
            features::set(features::KeyBacklight, !features::enabled(features::KeyBacklight));
            return 0;
        case hw::kKeyTouch: {  // as the Settings switch
            const bool on = !features::enabled(features::Touch);
            features::set(features::Touch, on);
            showToast(on ? "Touch on" : "Touch off");
            return 0;
        }
        case hw::kKeyHelp:
            shell::help();
            return 0;
        case hw::kKeyCancel:
            if (isOpenDropdown(focused)) return LV_KEY_ESC;  // closes it unchanged
            if (menuField && typing) {
                lv_textarea_set_text(focused, "");
                lv_group_set_editing(g, false);
                return 0;
            }
            shell::cancel();
            return 0;
        case hw::kKeySave:
            if (shell::save()) return 0;
            c = hw::kKeyEnter;
            break;
        default:
            break;
    }
    if (typing) {
        if (menuField && c == hw::kKeyEnter) lv_group_set_editing(g, false);  // the field still gets Enter
        // Fields that take only some characters (digits for go to %): a
        // key that isn't accepted types its Sym-layer character instead,
        // so digits need no Sym.
        const char *accepted = lv_textarea_get_accepted_chars(focused);
        if (accepted && (c >= 0x20 || c == hw::kKeyMic) && !strchr(accepted, c)) {
            const char s = hw::symbolFor(c);
            if (s && strchr(accepted, s)) c = s;
        }
        return translate(c);
    }
    if (shell::key(c)) return 0;
    if (!focused && !ui::modalOpen() && (c == ' ' || c == hw::kKeyBackspace)) {  // nothing to select: turn the page
        shell::turnPage(c == ' ' ? 1 : -1);
        return 0;
    }
    const bool open = isOpenDropdown(focused);
    switch (c) {
        case ' ':
        case hw::kKeyDown:
            return open ? LV_KEY_DOWN : LV_KEY_NEXT;
        case hw::kKeyBackspace:
        case hw::kKeyUp:
            return open ? LV_KEY_UP : LV_KEY_PREV;
        case hw::kKeyEnter:
            if (menuField) {  // start typing in it
                lv_group_set_editing(g, true);
                return 0;
            }
            return LV_KEY_ENTER;
        default:
            return translate(c);
    }
}

void readKeys(lv_indev_drv_t *, lv_indev_data_t *data) {
    char c = queued ? queued : hw::pollKeyboard(quiet);
    queued = 0;
    if (keyDown) {
        if (!c && hw::keyHeld()) {  // still held: LVGL repeats it
            data->key = pendingKey;
            data->state = LV_INDEV_STATE_PRESSED;
            return;
        }
        queued = c;
        data->key = pendingKey;
        data->state = LV_INDEV_STATE_RELEASED;
        data->continue_reading = queued || hw::keysPending();
        keyDown = false;
        // The key changed the page (Enter saved a form): the focus moved to
        // something else, which must not get this release as a click.
        lv_group_t *g = keyGroup;
        if (!g || lv_group_get_focused(g) != pressedOn) lv_indev_wait_release(keyIndev);
        return;
    }
    uint32_t k = 0;
    if (c) {
        lv_disp_trig_activity(nullptr);  // modifiers too: they keep the screen awake
        k = route(c);
        showModifiers();
    }
    if (k) {
        lv_group_t *g = keyGroup;
        pressedOn = g ? lv_group_get_focused(g) : nullptr;
        pendingKey = k;
        keyDown = true;
        data->key = k;
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = hw::keysPending();  // its release (or the next key) is already here
        return;
    }
    data->key = pendingKey;
    data->state = LV_INDEV_STATE_RELEASED;
    data->continue_reading = c && hw::keysPending();  // a key used here (a modifier): on to the next
}

}  // namespace

void begin() {
    Preferences p;
    p.begin("touch", true);
    offX = p.getShort("dx", 0);
    offY = p.getShort("dy", 0);
    p.end();
    lv_indev_drv_init(&touchDrv);
    touchDrv.type = LV_INDEV_TYPE_POINTER;
    touchDrv.read_cb = readTouch;
    touchIndev = lv_indev_drv_register(&touchDrv);

    lv_indev_drv_init(&keyDrv);
    keyDrv.type = LV_INDEV_TYPE_KEYPAD;
    keyDrv.read_cb = readKeys;
    keyDrv.long_press_time = 500;         // held this long, a key starts repeating
    keyDrv.long_press_repeat_time = 250;  // e-paper can't show faster
    keyIndev = lv_indev_drv_register(&keyDrv);
    if (keyGroup) lv_indev_set_group(keyIndev, keyGroup);
}


void enableTouch(bool on) {
    if (touchIndev) lv_indev_enable(touchIndev, on);
    hw::setTouchPower(on);  // off: the chip itself sleeps (held in reset)
}

void setTouchOffset(int dx, int dy) {
    offX = dx;
    offY = dy;
    Preferences p;
    p.begin("touch", false);
    p.putShort("dx", dx);
    p.putShort("dy", dy);
    p.end();
}

void touchOffset(int &dx, int &dy) {
    dx = offX;
    dy = offY;
}

void lastRawTouch(int &x, int &y) {
    x = rawX;
    y = rawY;
}

void setGroup(lv_group_t *g) {
    keyGroup = g;
    lv_group_set_default(g);
    if (keyIndev) lv_indev_set_group(keyIndev, g);
}

lv_group_t *group() { return keyGroup; }

}  // namespace os::input
