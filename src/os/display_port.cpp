#include "display_port.h"

#include <GxEPD2_BW.h>
#include <lvgl.h>

#include "hw/hw.h"
#include "tdeck_pins.h"

namespace os::display {

namespace {

// GxEPD2's driver for the panel, used directly: LVGL draws into our own
// framebuffer, which is sent whole and refreshed where it changed (the
// panel's factory partial waveform, ~0.7 s), or everywhere with the factory
// full waveform (~1.1 s, flashes) for a clean screen.
//
// GxEPD2 waits for every refresh to finish. This subclass sends the same
// commands as its refresh() but returns at once, so the UI keeps running
// (keys, focus, drawing the next change) while the panel works; service()
// watches the BUSY line.
class Panel : public GxEPD2_310_GDEQ031T10 {
public:
    using GxEPD2_310_GDEQ031T10::GxEPD2_310_GDEQ031T10;

    // As refresh(x, y, w, h) (the factory partial waveform, in a window).
    void startPartial(int16_t x, int16_t y, int16_t w, int16_t h) {
        x = LV_MAX(x, 0);
        y = LV_MAX(y, 0);
        w = LV_MIN(w, (int16_t)WIDTH - x);
        h = LV_MIN(h, (int16_t)HEIGHT - y);
        if (w <= 0 || h <= 0) return;
        w += x % 8;  // whole bytes
        if (w % 8) w += 8 - w % 8;
        x -= x % 8;
        _writeCommand(0xE0);  // CCSET: TSFIX
        _writeData(0x02);
        _writeCommand(0xE5);  // force 121 C: the fast partial table
        _writeData(0x79);
        _writeCommand(0x50);
        _writeData(0xD7);
        powerOn();
        _writeCommand(0x91);  // partial in
        _writeCommand(0x90);  // window
        const uint16_t xe = (x + w - 1) | 7, ye = y + h - 1;
        _writeData(x);
        _writeData(xe);
        _writeData(y / 256);
        _writeData(y % 256);
        _writeData(ye / 256);
        _writeData(ye % 256);
        _writeData(0x01);
        start();
        partial = true;
    }

    // As refresh(false) (the factory full waveform, forced to its fast table).
    void startFull() {
        _writeCommand(0xE0);
        _writeData(0x02);
        _writeCommand(0xE5);  // force 90 C
        _writeData(0x5A);
        _writeCommand(0x50);
        _writeData(0x97);
        powerOn();
        start();
        partial = false;
    }

    bool running() const { return active; }
    bool poweredOn() const { return _power_is_on; }

    // True once the refresh started last has finished (and is tidied up).
    bool done() {
        if (!active) return true;
        if (digitalRead(_busy) == _busy_level && millis() - startedMs < 5000) return false;
        if (partial) _writeCommand(0x92);  // partial out
        _init_display_done = false;        // as GxEPD2 does after every refresh
        active = false;
        return true;
    }

private:
    bool active = false, partial = false;
    uint32_t startedMs = 0;

    void powerOn() {
        if (!_power_is_on) {
            _writeCommand(0x04);
            _waitWhileBusy(nullptr, power_on_time);  // ~50 ms
        }
        _power_is_on = true;
    }

    void start() {
        _writeCommand(0x12);  // display refresh
        delay(1);             // BUSY takes a moment to go low
        startedMs = millis();
        active = true;
    }
};

Panel epd(PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY);
constexpr int16_t kWidth = GxEPD2_310_GDEQ031T10::WIDTH;
constexpr int16_t kHeight = GxEPD2_310_GDEQ031T10::HEIGHT;
constexpr int16_t kStride = kWidth / 8;

uint8_t framebuffer[kStride * kHeight];  // 1 bit per pixel, bit 1 = white (GxEPD2's format)
uint8_t shown[kStride * kHeight];        // the frame the panel is showing (or refreshing to)
constexpr int kBufLines = 40;
lv_color_t drawBuf[kWidth * kBufLines];
lv_disp_draw_buf_t drawBufDesc;
lv_disp_drv_t driver;

bool cleanPending = true;  // first screen is shown with a clean refresh
lv_area_t dirty;           // what LVGL redrew since the last refresh
bool framePending = false;
uint32_t lastRefreshMs = 0;

void onBusy(const void *) { hw::serviceKeyboard(); }  // while GxEPD2 waits (power on/off)

// The mono theme plus the keyboard focus: the focused button or dropdown
// gets a thick black frame, a focused switch or text box a thick ring.
// Nothing scrolls on focus (the shell turns pages instead).
lv_theme_t keyTheme;
lv_style_t focusFrame, focusRing, listChoice, noAnim;

// The mono theme's own focus outline is set for LV_STATE_FOCUS_KEY, which
// outranks FOCUSED: these styles are added for both.
void addFocusStyle(lv_obj_t *obj, lv_style_t *style) {
    lv_obj_add_style(obj, style, LV_STATE_FOCUSED);
    lv_obj_add_style(obj, style, LV_STATE_FOCUS_KEY);
}

void applyKeyTheme(lv_theme_t *, lv_obj_t *obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    // No animations: on e-paper each step is a refresh of its own (a switch
    // knob sliding, a blinking cursor). Changes show in one redraw.
    lv_obj_add_style(obj, &noAnim, 0);
    lv_obj_add_style(obj, &noAnim, LV_PART_CURSOR);
    if (lv_obj_check_type(obj, &lv_btn_class) || lv_obj_check_type(obj, &lv_dropdown_class)) {
        addFocusStyle(obj, &focusFrame);
    } else if (lv_obj_check_type(obj, &lv_switch_class) || lv_obj_check_type(obj, &lv_textarea_class)) {
        addFocusStyle(obj, &focusRing);
    } else if (lv_obj_check_type(obj, &lv_dropdownlist_class)) {  // the open list: the choice framed too
        lv_obj_add_style(obj, &listChoice, LV_PART_SELECTED | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &listChoice, LV_PART_SELECTED | LV_STATE_PRESSED);
    }
}

// Anti-aliased edges darker than this become black. A little above mid-gray
// keeps thin text strokes solid.
constexpr uint8_t kBlackBelow = 160;

void flush(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *pixels) {
    for (int y = area->y1; y <= area->y2; y++) {
        uint8_t *row = framebuffer + y * kStride;
        for (int x = area->x1; x <= area->x2; x++) {
            const uint8_t mask = 0x80 >> (x & 7);
            if (lv_color_brightness(*pixels++) < kBlackBelow) {
                row[x >> 3] &= ~mask;
            } else {
                row[x >> 3] |= mask;
            }
        }
    }
    if (!framePending) dirty = *area;
    else _lv_area_join(&dirty, &dirty, area);
    framePending = true;
    lv_disp_flush_ready(drv);
}

void startClean() {
    lv_refr_now(nullptr);  // everything LVGL has to draw, first
    framePending = false;
    cleanPending = false;
    memcpy(shown, framebuffer, sizeof(shown));  // LVGL may draw on while the panel works
    epd.writeImageForFullRefresh(shown, 0, 0, kWidth, kHeight);
    epd.startFull();
}

void startPartial() {
    framePending = false;
    memcpy(shown, framebuffer, sizeof(shown));
    epd.writeImage(shown, 0, 0, kWidth, kHeight);  // the new image
    epd.startPartial(dirty.x1, dirty.y1, lv_area_get_width(&dirty), lv_area_get_height(&dirty));
}

// Finishes a refresh that is done. Returns false while one is running.
bool idle() {
    if (!epd.running()) return true;
    if (!epd.done()) return false;
    // The panel compares each new image with the "old" one: now that is this one.
    epd.writeImageAgain(shown, 0, 0, kWidth, kHeight);
    lastRefreshMs = millis();
    return true;
}

void waitUntilIdle() {
    while (!idle()) {
        hw::serviceKeyboard();
        delay(1);
    }
}

}  // namespace

void begin() {
    memset(framebuffer, 0xFF, sizeof(framebuffer));
    epd.selectSPI(SPI, SPISettings(10000000, MSBFIRST, SPI_MODE0));  // bus started by board::begin()
    epd.init(0, true, 10, false);
    epd.setBusyCallback(onBusy);

    lv_disp_draw_buf_init(&drawBufDesc, drawBuf, nullptr, kWidth * kBufLines);
    lv_disp_drv_init(&driver);
    driver.hor_res = kWidth;
    driver.ver_res = kHeight;
    driver.flush_cb = flush;
    driver.draw_buf = &drawBufDesc;
    lv_disp_t *disp = lv_disp_drv_register(&driver);
    lv_theme_t *theme = lv_theme_mono_init(disp, false, LV_FONT_DEFAULT);
    lv_style_init(&focusFrame);
    lv_style_set_border_width(&focusFrame, 4);
    lv_style_set_border_color(&focusFrame, lv_color_black());
    lv_style_set_border_opa(&focusFrame, LV_OPA_COVER);
    lv_style_set_outline_width(&focusFrame, 0);
    lv_style_init(&noAnim);
    lv_style_set_anim_time(&noAnim, 0);
    lv_style_init(&listChoice);
    lv_style_set_bg_opa(&listChoice, LV_OPA_COVER);
    lv_style_set_bg_color(&listChoice, lv_color_white());
    lv_style_set_text_color(&listChoice, lv_color_black());
    lv_style_set_border_width(&listChoice, 3);
    lv_style_set_border_color(&listChoice, lv_color_black());
    lv_style_set_border_opa(&listChoice, LV_OPA_COVER);
    lv_style_init(&focusRing);
    lv_style_set_outline_width(&focusRing, 3);
    lv_style_set_outline_pad(&focusRing, 3);
    lv_style_set_outline_color(&focusRing, lv_color_black());
    lv_style_set_outline_opa(&focusRing, LV_OPA_COVER);
    keyTheme = *theme;
    lv_theme_set_parent(&keyTheme, theme);
    lv_theme_set_apply_cb(&keyTheme, applyKeyTheme);
    lv_disp_set_theme(disp, &keyTheme);
}

void service() {
    if (!idle()) return;  // the panel is busy: LVGL keeps drawing into the framebuffer
    if (cleanPending) startClean();
    else if (framePending) startPartial();
    else if (millis() - lastRefreshMs > 3000) epd.powerOff();  // the image stays without the booster
}

uint32_t napMs() {
    if (cleanPending || framePending) return 0;
    if (epd.running()) return 1000;  // BUSY going high wakes earlier (refreshing())
    if (!epd.poweredOn()) return UINT32_MAX;
    const uint32_t since = millis() - lastRefreshMs;
    return since > 3000 ? 0 : 3001 - since;  // then service() turns the booster off
}

bool refreshing() { return epd.running(); }

void requestClean() { cleanPending = true; }

void waitIdle() { waitUntilIdle(); }

void cleanNow() {
    waitUntilIdle();
    startClean();
    waitUntilIdle();
}

void powerOff() {
    waitUntilIdle();
    epd.powerOff();
}

void resume() {
    lv_obj_invalidate(lv_scr_act());
    lv_obj_invalidate(lv_layer_top());
    cleanPending = true;
}

}  // namespace os::display
