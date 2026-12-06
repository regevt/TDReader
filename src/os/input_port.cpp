#include "input_port.h"

#include <Preferences.h>

#include "features.h"
#include "hw/hw.h"

namespace os::input {

namespace {

lv_indev_drv_t touchDrv, keyDrv;
lv_group_t *defaultGroup = nullptr;
lv_indev_t *keyIndev = nullptr;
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

// Keyboard: each key press is reported to LVGL as press, then release.
class NullPrint : public Print {
    size_t write(uint8_t) override { return 1; }
} quiet;

uint32_t pendingKey = 0;
bool keyDown = false;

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

void readKeys(lv_indev_drv_t *, lv_indev_data_t *data) {
    if (keyDown) {  // release the key reported last time
        data->key = pendingKey;
        data->state = LV_INDEV_STATE_RELEASED;
        keyDown = false;
        // The key changed the page (Enter saved a form): the focus moved to
        // something else, which must not get this release as a click.
        if (defaultGroup && lv_group_get_focused(defaultGroup) != pressedOn) lv_indev_wait_release(keyIndev);
        return;
    }
    char c = hw::pollKeyboard(quiet);
    if (c) lv_disp_trig_activity(nullptr);  // modifiers too: they keep the screen awake
    if (c == hw::kKeyLight) {  // Shift and Space together: the keyboard light, as the Settings switch
        features::set(features::KeyBacklight, !features::enabled(features::KeyBacklight));
        c = 0;
    }
    // Fields that take only some characters (digits for times, dates, phone
    // numbers): a key that isn't accepted types its Sym-layer character
    // instead, so digits need no Sym.
    lv_obj_t *focused = defaultGroup ? lv_group_get_focused(defaultGroup) : nullptr;
    if (c && focused && lv_obj_check_type(focused, &lv_textarea_class)) {
        const char *accepted = lv_textarea_get_accepted_chars(focused);
        if (accepted && (c >= 0x20 || c == hw::kKeyMic) && !strchr(accepted, c)) {
            const char s = hw::symbolFor(c);
            if (s && strchr(accepted, s)) c = s;
        }
    }
    uint32_t k = translate(c);
    // Keys go only to the page on screen: the Reader stays alive under Notes
    // and Settings, and its objects are in the same focus group.
    if (k && (!focused || (lv_obj_get_screen(focused) != lv_scr_act() &&
                           lv_obj_get_screen(focused) != lv_layer_top())))
        k = 0;
    if (k) {
        pressedOn = focused;
        pendingKey = k;
        keyDown = true;
        data->key = k;
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = false;
        return;
    }
    data->key = pendingKey;
    data->state = LV_INDEV_STATE_RELEASED;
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
    lv_indev_drv_register(&touchDrv);

    defaultGroup = lv_group_create();
    lv_group_set_default(defaultGroup);
    lv_indev_drv_init(&keyDrv);
    keyDrv.type = LV_INDEV_TYPE_KEYPAD;
    keyDrv.read_cb = readKeys;
    keyIndev = lv_indev_drv_register(&keyDrv);
    lv_indev_set_group(keyIndev, defaultGroup);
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

lv_group_t *group() { return defaultGroup; }

}  // namespace os::input
