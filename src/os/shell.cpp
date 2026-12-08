#include "shell.h"

#include "apps/apps.h"
#include "display_port.h"
#include "input_port.h"

namespace os {

namespace {

// No status bar: the Reader is the home screen and stays alive underneath;
// Settings (and touch calibration) open on top of it as their own screens.
lv_obj_t *homeScreen = nullptr;
lv_obj_t *appScreen = nullptr;
bool (*backHandler)() = nullptr;           // the open screen's own "back"
bool (*swipeHandler)(lv_dir_t) = nullptr;  // the open screen's own swipes (e.g. page turns)
bool (*keyHandler)(char) = nullptr;
bool (*saveHandler)() = nullptr;
bool (*cancelHandler)() = nullptr;
const char *(*helpText)() = nullptr;
struct Handlers {  // the Reader's, restored on going home
    bool (*back)();
    bool (*swipe)(lv_dir_t);
    bool (*key)(char);
    bool (*save)();
    bool (*cancel)();
    const char *(*help)();
} home;

// Focus: each screen has its own group (so keys never reach a screen that
// isn't showing), and each dialog on top of it another.
struct Modal {
    lv_obj_t *root;
    lv_group_t *group;
    void (*cancel)();
    bool (*key)(char);
};
constexpr int kMaxModals = 4;
Modal modals[kMaxModals];
int modalCount = 0;
lv_group_t *screenGroup = nullptr;

void toggleSheet();  // the cheat sheet, below

void useTopGroup() { input::setGroup(modalCount ? modals[modalCount - 1].group : screenGroup); }

// Content turns in pages (see onSwipe), so the focus moving off the page
// turns it: down puts the focused item at the top, up at the bottom.
void pageToFocus(lv_group_t *g) {
    lv_obj_t *obj = lv_group_get_focused(g);
    if (!obj) return;
    for (lv_obj_t *p = lv_obj_get_parent(obj); p; p = lv_obj_get_parent(p)) {
        const lv_coord_t below = lv_obj_get_scroll_bottom(p), above = lv_obj_get_scroll_top(p);
        if (below <= 0 && above <= 0) continue;
        lv_area_t o, c;
        lv_obj_get_coords(obj, &o);
        lv_obj_get_content_coords(p, &c);
        lv_coord_t dy = 0;
        if (o.y2 > c.y2) dy = -LV_MIN(o.y1 - c.y1, below);
        else if (o.y1 < c.y1) dy = LV_MIN(c.y2 - o.y2, above);
        if (dy) {
            lv_obj_scroll_by(p, 0, dy, LV_ANIM_OFF);
            display::requestClean();
        }
        return;
    }
}

lv_group_t *newGroup() {
    lv_group_t *g = lv_group_create();
    lv_group_set_focus_cb(g, pageToFocus);
    return g;
}

void onScreenDeleted(lv_event_t *e) { lv_group_del((lv_group_t *)lv_event_get_user_data(e)); }

lv_group_t *groupOf(lv_obj_t *screen) {
    lv_group_t *g = (lv_group_t *)lv_obj_get_user_data(screen);
    if (!g) {  // a screen built elsewhere (touch calibration)
        g = newGroup();
        lv_obj_set_user_data(screen, g);
        lv_obj_add_event_cb(screen, onScreenDeleted, LV_EVENT_DELETE, g);
    }
    return g;
}

// E-paper can't follow a drag, so content turns in pages: a swipe moves
// it by one screen (keeping a little overlap) in a single redraw.
constexpr int16_t kPageOverlap = 30;

// Shows the next (by 1) or previous (-1) page of `content`.
void turnContent(lv_obj_t *content, int by) {
    const lv_coord_t page = lv_obj_get_content_height(content) - kPageOverlap;
    lv_coord_t dy = 0;
    if (by > 0) dy = -LV_MIN(page, lv_obj_get_scroll_bottom(content));
    else if (by < 0) dy = LV_MIN(page, lv_obj_get_scroll_top(content));
    if (dy != 0) {
        lv_obj_scroll_by(content, 0, dy, LV_ANIM_OFF);
        display::requestClean();  // a whole new page: one clean refresh beats a smeared partial one
    }
}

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
    turnContent(content, dir == LV_DIR_TOP ? 1 : dir == LV_DIR_BOTTOM ? -1 : 0);
}

// A full-screen page with the app built into it.
lv_obj_t *buildScreen(const App &app) {
    lv_obj_t *screen = lv_obj_create(nullptr);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *content = lv_obj_create(screen);
    lv_obj_remove_style_all(content);
    lv_obj_set_size(content, LV_PCT(100), LV_VER_RES);
    lv_obj_set_style_pad_all(content, 8, 0);
    lv_obj_set_style_pad_top(content, 1, 0);  // the top bar right at the top edge
    lv_obj_set_style_pad_hor(content, 2, 0);  // and the whole width
    lv_obj_set_style_pad_gap(content, 6, 0);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);  // no dragging: pages (see onSwipe)
    lv_obj_clear_flag(content, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(content, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(screen, onSwipe, LV_EVENT_GESTURE, content);

    lv_group_t *saved = lv_group_get_default();
    lv_group_set_default(groupOf(screen));  // the app's objects join the screen's group
    backHandler = nullptr;
    swipeHandler = nullptr;
    keyHandler = nullptr;
    saveHandler = nullptr;
    cancelHandler = nullptr;
    helpText = nullptr;
    app.build(content);  // may set the handlers
    lv_group_set_default(saved);
    return screen;
}

// A new screen always gets a clean (full) refresh: no ghosting.
void switchTo(lv_obj_t *screen) {
    screenGroup = groupOf(screen);
    useTopGroup();
    lv_scr_load(screen);
    display::requestClean();
}

}  // namespace

namespace shell {

void begin() {
    homeScreen = buildScreen(apps::reader());
    home = {backHandler, swipeHandler, keyHandler, saveHandler, cancelHandler, helpText};
    screenGroup = groupOf(homeScreen);
    useTopGroup();
    lv_scr_load(homeScreen);
}

void open(const App &app) { showScreen(buildScreen(app)); }

void setBackHandler(bool (*handler)()) { backHandler = handler; }
void setSwipeHandler(bool (*handler)(lv_dir_t)) { swipeHandler = handler; }
void setKeyHandler(bool (*handler)(char)) { keyHandler = handler; }
void setSaveHandler(bool (*handler)()) { saveHandler = handler; }
void setCancelHandler(bool (*handler)()) { cancelHandler = handler; }
void setHelp(const char *(*provider)()) { helpText = provider; }

bool key(char c) {
    if (modalCount) return modals[modalCount - 1].key && modals[modalCount - 1].key(c);
    return keyHandler && keyHandler(c);
}
bool save() { return saveHandler && saveHandler(); }

void cancel() {
    if (modalCount && modals[modalCount - 1].cancel) {
        modals[modalCount - 1].cancel();
        return;
    }
    if (cancelHandler && cancelHandler()) return;
    back();
}

void help() { toggleSheet(); }

void turnPage(int by) {
    lv_obj_t *content = lv_obj_get_child(lv_scr_act(), 0);  // see buildScreen()
    if (content) turnContent(content, by);
}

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
    backHandler = home.back;
    swipeHandler = home.swipe;
    keyHandler = home.key;
    saveHandler = home.save;
    cancelHandler = home.cancel;
    helpText = home.help;
    switchTo(homeScreen);
    if (appScreen) {
        lv_obj_del_async(appScreen);  // called from its own back button
        appScreen = nullptr;
    }
}

}  // namespace shell

namespace ui {

namespace {
void removeModal(lv_obj_t *root) {
    for (int i = 0; i < modalCount; i++) {
        if (modals[i].root != root) continue;
        lv_group_del(modals[i].group);
        for (int j = i; j < modalCount - 1; j++) modals[j] = modals[j + 1];
        modalCount--;
        useTopGroup();
        return;
    }
}

void onModalDeleted(lv_event_t *e) { removeModal(lv_event_get_target(e)); }
}  // namespace

void pushModal(lv_obj_t *root, void (*onCancel)(), bool (*onKey)(char)) {
    if (modalCount == kMaxModals) return;
    lv_group_t *g = newGroup();
    modals[modalCount++] = {root, g, onCancel, onKey};
    lv_group_set_default(g);  // the children created next join it
    input::setGroup(g);
    lv_obj_add_event_cb(root, onModalDeleted, LV_EVENT_DELETE, nullptr);
}

void closeModal(lv_obj_t *root) {
    if (!root) return;
    removeModal(root);
    lv_obj_del_async(root);  // may be running one of its own handlers
}

bool modalOpen() { return modalCount > 0; }

namespace {
void onMenuFieldTap(lv_event_t *e) {  // tapped: typing starts at once
    lv_indev_t *indev = lv_indev_get_act();
    lv_group_t *g = (lv_group_t *)lv_obj_get_group(lv_event_get_target(e));
    if (g && indev && lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) lv_group_set_editing(g, true);
}
}  // namespace

void menuField(lv_obj_t *textarea) {
    lv_obj_add_flag(textarea, LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(textarea, onMenuFieldTap, LV_EVENT_CLICKED, nullptr);
}
bool isMenuField(lv_obj_t *obj) {
    return obj && lv_obj_check_type(obj, &lv_textarea_class) && lv_obj_has_flag(obj, LV_OBJ_FLAG_USER_1);
}

namespace {
lv_obj_t *question = nullptr;
void (*questionYes)() = nullptr;

void closeQuestion() {
    closeModal(question);
    question = nullptr;
    display::requestClean();
}
void onQuestionNo(lv_event_t *) { closeQuestion(); }
void onQuestionYes(lv_event_t *) {
    closeQuestion();
    if (questionYes) questionYes();
}

lv_obj_t *questionButton(lv_obj_t *row, const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(row);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}
}  // namespace

// A Yes/No question, or with `message` one OK button.
static void ask(const char *text, void (*onYes)(), bool message) {
    if (question) return;
    questionYes = onYes;
    question = lv_obj_create(lv_layer_top());  // a backdrop: touches outside do nothing
    lv_obj_remove_style_all(question);
    lv_obj_set_size(question, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(question, LV_OBJ_FLAG_CLICKABLE);
    pushModal(question, closeQuestion);
    lv_obj_t *box = lv_obj_create(question);
    lv_obj_set_size(box, 210, LV_SIZE_CONTENT);
    lv_obj_center(box);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 12, 0);
    lv_obj_set_style_pad_gap(box, 12, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *l = lv_label_create(box);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, text);
    lv_obj_t *row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 10, 0);
    if (message) {
        lv_group_focus_obj(questionButton(row, "OK", onQuestionNo));
    } else {
        questionButton(row, "Yes", onQuestionYes);
        lv_group_focus_obj(questionButton(row, "No", onQuestionNo));
    }
    display::requestClean();
}

void confirm(const char *text, void (*onYes)()) { ask(text, onYes, false); }
void message(const char *text) { ask(text, nullptr, true); }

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

// ---------------------------------------------------------------- cheat sheet

namespace {

// Shift + Shift: this screen's keys, then the ones that work everywhere.
// Space turns its page; any other key closes it.
lv_obj_t *sheet = nullptr;

const char *const kGlobalKeys =
    "Space\tDown, next (page)\n"
    "Backspace\tUp, previous (page)\n"
    "Enter\tOK, select, switch\n"
    "Sym + Enter\tSave and close\n"
    "Sym + Backspace\tBack, cancel, No\n"
    "Hold Sym 2 s\tKeyboard light\n"
    "Alt\tArrow mode on/off: E S F X move; a letter ends it\n"
    "Alt + T\tTouch screen on/off\n"
    "Shift + Shift\tThis sheet";

void closeSheet() {
    ui::closeModal(sheet);
    sheet = nullptr;
    display::requestClean();
}

bool onSheetKey(char c) {
    if (c == ' ' && lv_obj_get_scroll_bottom(sheet) > 0) turnContent(sheet, 1);
    else closeSheet();
    return true;
}

void sheetHeading(const char *text) {
    lv_obj_t *l = lv_label_create(sheet);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_pad_top(l, 4, 0);
    lv_label_set_text(l, text);
}

// Rows of "keys\twhat" lines; a line starting with a tab continues the one above.
void sheetRows(const char *text) {
    while (text && *text) {
        const char *end = strchr(text, '\n');
        const String line = end ? String(text).substring(0, end - text) : String(text);
        text = end ? end + 1 : nullptr;
        const int tab = line.indexOf('\t');
        lv_obj_t *row = lv_obj_create(sheet);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_gap(row, 6, 0);
        lv_obj_t *k = lv_label_create(row);
        lv_obj_set_width(k, 92);
        lv_label_set_long_mode(k, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(k, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_decor(k, LV_TEXT_DECOR_UNDERLINE, 0);
        lv_label_set_text(k, tab < 0 ? "" : line.substring(0, tab).c_str());
        lv_obj_t *w = lv_label_create(row);
        lv_obj_set_flex_grow(w, 1);
        lv_label_set_long_mode(w, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(w, &lv_font_montserrat_14, 0);
        lv_label_set_text(w, line.substring(tab + 1).c_str());
    }
}

void toggleSheet() {
    if (sheet) {
        closeSheet();
        return;
    }
    sheet = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(sheet);
    lv_obj_set_size(sheet, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(sheet, lv_color_white(), 0);
    lv_obj_set_style_pad_all(sheet, 8, 0);
    lv_obj_set_style_pad_gap(sheet, 5, 0);
    lv_obj_set_flex_flow(sheet, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sheet, [](lv_event_t *) { closeSheet(); }, LV_EVENT_CLICKED, nullptr);
    ui::pushModal(sheet, closeSheet, onSheetKey);
    lv_obj_t *hint = lv_label_create(sheet);
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
    lv_label_set_text(hint, "Space: more. Any other key closes this.");
    const char *here = helpText && modalCount == 1 ? helpText() : nullptr;  // a dialog has its own keys
    if (here) {
        sheetHeading("This screen");
        sheetRows(here);
    }
    sheetHeading("Everywhere");
    sheetRows(kGlobalKeys);
    display::requestClean();
}

}  // namespace

}  // namespace os
