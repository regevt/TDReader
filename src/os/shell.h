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
// Keys (see KEYBOARD.md). The screen's key handler gets each key first (a
// character or an hw::kKey* code) while no text box is being typed in and
// no dialog is open; it returns true when it used the key. The save handler
// runs on Sym + Enter. Set them from build(), like the back handler.
void setKeyHandler(bool (*handler)(char key));
void setSaveHandler(bool (*handler)());
// Sym + Backspace when no dialog is open: this handler first (return false
// for the usual back()).
void setCancelHandler(bool (*handler)());
// This screen's keys for the cheat sheet: a function returning lines of
// "keys\twhat" (it may depend on what the screen shows).
void setHelp(const char *(*provider)());

// Called by the keyboard driver.
bool key(char c);
bool save();
void cancel();  // Sym + Backspace: the open dialog's cancel, else back()
void help();    // Shift + Shift
void turnPage(int by);  // Space / Backspace on a page with nothing to select

}  // namespace shell

namespace ui {

// Dialogs and menus over the screen (on the top layer). pushModal() gives
// `root` its own focus group: call it before creating the children, so
// they join it. Sym + Backspace calls onCancel; onKey, if given, gets the
// other keys first (as a screen's key handler). closeModal() deletes root.
void pushModal(lv_obj_t *root, void (*onCancel)(), bool (*onKey)(char) = nullptr);
void closeModal(lv_obj_t *root);
bool modalOpen();
// A Yes/No question, No selected. onYes runs after it closed.
void confirm(const char *question, void (*onYes)());
// A message with one OK button (Enter or Sym + Backspace closes it).
void message(const char *text);
// A text box inside a menu: just an item until Enter starts typing in it.
void menuField(lv_obj_t *textarea);
bool isMenuField(lv_obj_t *obj);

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
