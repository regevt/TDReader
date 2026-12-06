// Touch calibration: tap three crosshairs; the average difference between
// where they are drawn and where the touch chip reports the taps becomes the
// saved touch offset.
#include "apps.h"
#include "os/display_port.h"
#include "os/input_port.h"

namespace os::apps {

namespace {

struct Target {
    int16_t x, y;
};
const Target kTargets[] = {{40, 90}, {200, 180}, {120, 290}};
constexpr int kCount = sizeof(kTargets) / sizeof(kTargets[0]);

lv_obj_t *calScreen = nullptr;
lv_obj_t *cross = nullptr;
lv_obj_t *info = nullptr;
int step = 0;
long sumDx = 0, sumDy = 0;

void placeCross() {
    lv_obj_set_pos(cross, kTargets[step].x - 15, kTargets[step].y - 15);
    lv_label_set_text_fmt(info, "Tap the center of the cross (%d of %d)", step + 1, kCount);
}

void onTap(lv_event_t *) {
    if (step >= kCount) {  // result shown: any tap leaves
        shell::goHome();
        return;
    }
    int rx, ry;
    input::lastRawTouch(rx, ry);
    sumDx += kTargets[step].x - rx;
    sumDy += kTargets[step].y - ry;
    step++;
    if (step < kCount) {
        placeCross();
        return;
    }
    const int dx = sumDx / kCount, dy = sumDy / kCount;
    input::setTouchOffset(dx, dy);
    lv_obj_add_flag(cross, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(info, "Saved: offset %d, %d px.\n\nTap anywhere to finish.", dx, dy);
    display::requestClean();  // the cross is gone: a layout change, not just text
}

void drawCross(lv_obj_t *parent) {
    cross = lv_obj_create(parent);
    lv_obj_remove_style_all(cross);
    lv_obj_set_size(cross, 31, 31);
    lv_obj_clear_flag(cross, LV_OBJ_FLAG_CLICKABLE);
    static lv_point_t h[] = {{0, 15}, {30, 15}};
    static lv_point_t v[] = {{15, 0}, {15, 30}};
    lv_point_t *both[] = {h, v};
    for (lv_point_t *pts : both) {
        lv_obj_t *line = lv_line_create(cross);
        lv_line_set_points(line, pts, 2);
        lv_obj_set_style_line_width(line, 3, 0);
        lv_obj_set_style_line_color(line, lv_color_black(), 0);
    }
    lv_obj_t *ring = lv_obj_create(cross);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 15, 15);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_color(ring, lv_color_black(), 0);
}

}  // namespace

void startTouchCalibration() {
    step = 0;
    sumDx = sumDy = 0;
    calScreen = lv_obj_create(nullptr);
    lv_obj_clear_flag(calScreen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(calScreen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(calScreen, onTap, LV_EVENT_CLICKED, nullptr);

    info = lv_label_create(calScreen);
    lv_obj_set_width(info, 220);
    lv_label_set_long_mode(info, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(info, LV_ALIGN_TOP_MID, 0, 30);

    drawCross(calScreen);
    placeCross();
    shell::showScreen(calScreen);
}

}  // namespace os::apps
