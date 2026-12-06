#include "shell.h"

#include "apps/apps.h"
#include "display_port.h"

namespace os {

namespace {

// No status bar: the Reader is the home screen and stays alive underneath;
// Settings (and touch calibration) open on top of it as their own screens.
lv_obj_t *homeScreen = nullptr;
lv_obj_t *appScreen = nullptr;
bool (*backHandler)() = nullptr;           // the open screen's own "back"
bool (*swipeHandler)(lv_dir_t) = nullptr;  // the open screen's own swipes (e.g. page turns)
bool (*homeBack)() = nullptr;              // the Reader's handlers, restored on going home
bool (*homeSwipe)(lv_dir_t) = nullptr;

// E-paper can't follow a drag, so content turns in pages: a swipe moves
// it by one screen (keeping a little overlap) in a single redraw.
constexpr int16_t kPageOverlap = 30;

void onSwipe(lv_event_t *e) {
    lv_obj_t *content = (lv_obj_t *)lv_event_get_user_data(e);
    lv_indev_t *indev = lv_indev_get_act();
    const lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_indev_wait_release(indev);  // a swipe is not also a tap on what it started on
    if (swipeHandler && swipeHandler(dir)) return;
    if (dir == LV_DIR_RIGHT) {  // finger moved right: back, like on a phone
        shell::back();
        return;
    }
    const lv_coord_t page = lv_obj_get_content_height(content) - kPageOverlap;
    lv_coord_t dy = 0;
    if (dir == LV_DIR_TOP) {  // finger moved up: show what is below
        dy = -LV_MIN(page, lv_obj_get_scroll_bottom(content));
    } else if (dir == LV_DIR_BOTTOM) {
        dy = LV_MIN(page, lv_obj_get_scroll_top(content));
    }
    if (dy != 0) {
        lv_obj_scroll_by(content, 0, dy, LV_ANIM_OFF);
        display::requestClean();  // a whole new page: one clean refresh beats a smeared partial one
    }
}

// A full-screen page with the app built into it.
lv_obj_t *buildScreen(const App &app) {
    lv_obj_t *screen = lv_obj_create(nullptr);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *content = lv_obj_create(screen);
    lv_obj_remove_style_all(content);
    lv_obj_set_size(content, LV_PCT(100), LV_VER_RES);
    lv_obj_set_style_pad_all(content, 8, 0);
    lv_obj_set_style_pad_gap(content, 6, 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);  // no dragging: pages (see onSwipe)
    lv_obj_clear_flag(content, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(screen, onSwipe, LV_EVENT_GESTURE, content);

    backHandler = nullptr;
    swipeHandler = nullptr;
    app.build(content);  // may set back and swipe handlers
    return screen;
}

// A new screen always gets a clean (full) refresh: no ghosting.
void switchTo(lv_obj_t *screen) {
    lv_scr_load(screen);
    display::requestClean();
}

}  // namespace

namespace shell {

void begin() {
    homeScreen = buildScreen(apps::reader());
    homeBack = backHandler;
    homeSwipe = swipeHandler;
    lv_scr_load(homeScreen);
}

void open(const App &app) { showScreen(buildScreen(app)); }

void setBackHandler(bool (*handler)()) { backHandler = handler; }
void setSwipeHandler(bool (*handler)(lv_dir_t)) { swipeHandler = handler; }

void back() {
    if (backHandler && backHandler()) return;
    goHome();
}

void showScreen(lv_obj_t *screen) {
    lv_obj_t *old = appScreen;
    appScreen = screen;
    switchTo(screen);
    if (old) lv_obj_del_async(old);  // may be running one of its own event handlers
}

void goHome() {
    if (lv_scr_act() == homeScreen) return;
    backHandler = homeBack;
    swipeHandler = homeSwipe;
    switchTo(homeScreen);
    if (appScreen) {
        lv_obj_del_async(appScreen);  // called from its own back button
        appScreen = nullptr;
    }
}

}  // namespace shell

namespace ui {

lv_obj_t *section(lv_obj_t *parent, const char *title) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_pad_top(l, 6, 0);
    lv_label_set_text(l, title);
    return l;
}

lv_obj_t *infoRow(lv_obj_t *parent, const char *name, const char *value) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *n = lv_label_create(row);
    lv_label_set_text(n, name);
    lv_obj_align(n, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *v = lv_label_create(row);
    lv_label_set_text(v, value);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    return v;
}

lv_obj_t *note(lv_obj_t *parent, const char *text) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_label_set_text(l, text);
    return l;
}

namespace {
void onDropdownList(lv_event_t *) { display::requestClean(); }  // the list opened or closed over the page

// A finger that moves more than this between press and release was paging
// (a swipe too slow to count as a gesture), not tapping.
constexpr lv_coord_t kDragLimit = 10;
lv_point_t pressAt;
bool dragged = false;

void onDragGuard(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) return;  // keys: as usual
    const lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        pressAt = p;
        dragged = false;
    } else if (code == LV_EVENT_PRESSING) {
        if (LV_ABS(p.x - pressAt.x) > kDragLimit || LV_ABS(p.y - pressAt.y) > kDragLimit) dragged = true;
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_CLICKED) && dragged) {
        lv_event_stop_processing(e);  // runs before the widget's own handler: no open, no toggle
    }
}
}  // namespace

void ignoreDrags(lv_obj_t *obj) {
    lv_obj_add_event_cb(obj, onDragGuard, (lv_event_code_t)(LV_EVENT_ALL | LV_EVENT_PREPROCESS), nullptr);
}

lv_obj_t *dropdown(lv_obj_t *parent, const char *options) {
    lv_obj_t *dd = lv_dropdown_create(parent);
    ignoreDrags(dd);
    lv_obj_set_width(dd, LV_PCT(100));
    lv_dropdown_set_options(dd, options);
    lv_obj_add_event_cb(dd, onDropdownList, LV_EVENT_READY, nullptr);   // opened
    lv_obj_add_event_cb(dd, onDropdownList, LV_EVENT_CANCEL, nullptr);  // closed (also after a choice)
    return dd;
}

}  // namespace ui

}  // namespace os
