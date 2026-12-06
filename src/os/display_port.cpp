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
    lv_disp_set_theme(disp, theme);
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
