// The OS shell: the Reader as home screen, Settings on top of it.
#pragma once

#include <lvgl.h>

namespace os {

// An app builds its UI into `content` (a full-screen column) when opened. Everything it creates there is deleted when it closes.
struct App {
    const char *name;
    void (*build)(lv_obj_t *content);
};

namespace shell {

// Hardware, LVGL and features must be up. Shows the Reader.
void begin();

void open(const App &app);
// Shows a full-screen page (no header) in place of the current app; it is
// deleted when the user goes back to the Reader.
void showScreen(lv_obj_t *screen);
void goHome();
// Back (swipe right, Back buttons): the screen's handler first; when it
// returns false (or there is none), the Reader. Set it from the app's build().
void back();
void setBackHandler(bool (*handler)());
// Swipes inside the app: the handler gets them first and returns true when
// it used one (else: up/down turn pages, right goes back).
void setSwipeHandler(bool (*handler)(lv_dir_t));

}  // namespace shell

namespace ui {

// Shared look for app content.
lv_obj_t *section(lv_obj_t *parent, const char *title);                      // bold heading
lv_obj_t *infoRow(lv_obj_t *parent, const char *name, const char *value);    // name ... value; returns value label
lv_obj_t *note(lv_obj_t *parent, const char *text);
// A swipe that starts on `obj` (a switch, a dropdown) doesn't press it: a
// finger that moved is ignored on release. Swipes that LVGL doesn't count
// as gestures (too slow) would otherwise open or toggle it.
void ignoreDrags(lv_obj_t *obj);
// Full-width dropdown (ignores drags); opening and closing its list does a clean refresh.
lv_obj_t *dropdown(lv_obj_t *parent, const char *options);                          // small wrapped text

}  // namespace ui

}  // namespace os
