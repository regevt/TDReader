#include "display_port.h"

#include <lvgl.h>

#include "display/epd.h"

namespace os::display {

namespace {

uint8_t framebuffer[epd::kFrameBytes];  // 1 bit per pixel, bit 1 = white
constexpr int kBufLines = 40;
lv_color_t drawBuf[epd::kWidth * kBufLines];
lv_disp_draw_buf_t drawBufDesc;
lv_disp_drv_t driver;

bool cleanPending = true;  // first screen is shown with a clean refresh
bool inFlight = false;
bool framePending = false;  // LVGL changed the framebuffer since the last refresh
epd::FrameTiming timing;

// The mono theme plus the keyboard focus: the focused button or dropdown
// gets a thick black frame, a focused switch or text box a thick ring. (Not
// inverted: a fast refresh leaves a large black area gray, and a ghost where
// it was; thin lines come out as crisp as text.) Nothing
// scrolls on focus (the shell turns pages instead).
lv_theme_t keyTheme;
lv_style_t focusFrame, focusRing, listChoice;

// The mono theme's own focus outline is set for LV_STATE_FOCUS_KEY, which
// outranks FOCUSED: these styles are added for both.
void addFocusStyle(lv_obj_t *obj, lv_style_t *style) {
    lv_obj_add_style(obj, style, LV_STATE_FOCUSED);
    lv_obj_add_style(obj, style, LV_STATE_FOCUS_KEY);
}

void applyKeyTheme(lv_theme_t *, lv_obj_t *obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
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
        uint8_t *row = framebuffer + y * epd::kStride;
        for (int x = area->x1; x <= area->x2; x++) {
            const uint8_t mask = 0x80 >> (x & 7);
            if (lv_color_brightness(*pixels++) < kBlackBelow) {
                row[x >> 3] &= ~mask;
            } else {
                row[x >> 3] |= mask;
            }
        }
    }
    framePending = true;
    lv_disp_flush_ready(drv);
}

}  // namespace

void begin() {
    memset(framebuffer, 0xFF, sizeof(framebuffer));
    lv_disp_draw_buf_init(&drawBufDesc, drawBuf, nullptr, epd::kWidth * kBufLines);
    lv_disp_drv_init(&driver);
    driver.hor_res = epd::kWidth;
    driver.ver_res = epd::kHeight;
    driver.flush_cb = flush;
    driver.draw_buf = &drawBufDesc;
    lv_disp_t *disp = lv_disp_drv_register(&driver);
    lv_theme_t *theme = lv_theme_mono_init(disp, false, LV_FONT_DEFAULT);
    lv_style_init(&focusFrame);
    lv_style_set_border_width(&focusFrame, 4);
    lv_style_set_border_color(&focusFrame, lv_color_black());
    lv_style_set_border_opa(&focusFrame, LV_OPA_COVER);
    lv_style_set_outline_width(&focusFrame, 0);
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
    if (inFlight) {
        if (epd::busy()) return;
        epd::finishFrame(timing);
        inFlight = false;
    }
    if (cleanPending) {
        // Make sure LVGL has drawn everything first.
        lv_refr_now(nullptr);
        cleanPending = false;
        framePending = false;
        epd::clear();
        epd::pushFrameFactory(framebuffer);
        return;
    }
    // Send a refresh when something changed, or while changed pixels still
    // need drive (Active mode); beginFrame() sends nothing when idle.
    epd::beginFrame(framebuffer, timing);
    framePending = false;
    inFlight = !timing.skipped;
    if (!inFlight) epd::powerOffIfIdle(3000);  // the image stays without the booster
}

void requestClean() { cleanPending = true; }

void touchUp() { epd::touchUpAll(); }

void waitIdle() {
    if (!inFlight) return;
    epd::finishFrame(timing);
    inFlight = false;
}

void cleanNow() {
    waitIdle();
    lv_refr_now(nullptr);
    cleanPending = false;
    framePending = false;
    epd::clear();
    epd::pushFrameFactory(framebuffer);
}

void resume() {
    lv_obj_invalidate(lv_scr_act());
    lv_obj_invalidate(lv_layer_top());
    cleanPending = true;
}

}  // namespace os::display
