// Notes: plain text notes on the SD card, one .txt file per note in /Notes.
// Opened from the Notes button in the Reader's header.
//
// A note's name is its file name (Shopping.txt shows as "Shopping"). A new
// note is named after its first line when first saved; hold to rename.
//
// List: newest first; tap to open, hold to rename or delete, "New note" on top.
// Editor: type on the keyboard; it saves on the way back (Back button, swipe
// right). A note left empty is deleted. (No clock: the list shows no times.)
#include <SD.h>
#include <time.h>

#include <algorithm>
#include <vector>

#include "apps.h"
#include "os/display_port.h"
#include "os/input_port.h"
#include "os/storage.h"

namespace os::apps {

namespace {

constexpr const char *kDir = "/Notes";
constexpr size_t kMaxNote = 16 * 1024;

lv_obj_t *root = nullptr;
lv_obj_t *editor = nullptr;  // text area while a note is open
String editing;              // its file path ("" for a new note not saved yet)
String loadedText;           // to see whether it changed

struct Note {
    String path;
    String title;
    time_t modified;
};

bool mountFs() {
    if (!storage::sdAvailable(true)) return false;
    if (!SD.exists(kDir)) SD.mkdir(kDir);
    return true;
}

String readFile(const String &path, size_t limit) {
    File f = SD.open(path, FILE_READ);
    if (!f) return "";
    String s;
    s.reserve(min((size_t)f.size(), limit));
    while (f.available() && s.length() < limit) {
        char buf[256];
        const size_t n = f.readBytes(buf, min(sizeof buf, limit - s.length()));
        s.concat(buf, n);
    }
    f.close();
    return s;
}

// A name usable as a FAT file name: no / \ : * ? " < > |, no leading or
// trailing dots and spaces, at most 40 characters.
String cleanName(String name) {
    String out;
    for (size_t i = 0; i < name.length() && out.length() < 40; i++) {
        const char c = name[i];
        if (c < 0x20 || strchr("/\\:*?\"<>|", c)) continue;
        out += c;
    }
    out.trim();
    while (out.endsWith(".")) out.remove(out.length() - 1);
    while (out.startsWith(".")) out.remove(0, 1);
    out.trim();
    return out;
}

String pathFor(const String &name) { return String(kDir) + "/" + name + ".txt"; }

String nameOf(const String &path) {
    String n = path.substring(path.lastIndexOf('/') + 1);
    if (n.endsWith(".txt")) n.remove(n.length() - 4);
    return n;
}

// A free path for `wanted` ("Note" when empty): "Shopping", "Shopping 2", ...
String freePath(String wanted, const String &except = "") {
    wanted = cleanName(wanted);
    if (wanted.isEmpty()) wanted = "Note";
    for (int n = 1;; n++) {
        const String p = pathFor(n == 1 ? wanted : wanted + " " + String(n));
        if (p.equalsIgnoreCase(except) || !SD.exists(p)) return p;
    }
}

void formatWhen(char *buf, size_t n, time_t t) {
    if (t < 1700000000) {
        buf[0] = 0;
        return;
    }
    struct tm tm;
    localtime_r(&t, &tm);
    time_t now = time(nullptr);
    struct tm today;
    localtime_r(&now, &today);
    if (tm.tm_year == today.tm_year && tm.tm_yday == today.tm_yday) {
        strftime(buf, n, "%H:%M", &tm);
    } else {
        strftime(buf, n, "%d %b", &tm);
    }
}

void showList();
void openNote(const String &path);

void onBackButton(lv_event_t *) { shell::back(); }

// Every page starts with a Back button (there is no status bar).
void resetPage() {
    editor = nullptr;
    lv_obj_clean(root);
    lv_obj_scroll_to_y(root, 0, LV_ANIM_OFF);
    lv_obj_t *b = lv_btn_create(root);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_add_event_cb(b, onBackButton, LV_EVENT_CLICKED, nullptr);
    lv_group_remove_obj(b);  // keys: Sym + Backspace
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_LEFT " Back");
    lv_obj_center(l);
    display::requestClean();
}

// ---------------------------------------------------------------- saving

void saveIfChanged() {
    if (!editor) return;
    const String text = lv_textarea_get_text(editor);
    String trimmed = text;
    trimmed.trim();
    if (trimmed.isEmpty()) {  // empty: no note
        if (editing.length()) {
            SD.remove(editing);
            Serial.printf("notes: removed empty %s\n", editing.c_str());
        }
        return;
    }
    if (text == loadedText && editing.length()) return;
    if (editing.isEmpty()) {  // a new note: named after its first line
        const int nl = trimmed.indexOf('\n');
        editing = freePath(nl < 0 ? trimmed : trimmed.substring(0, nl));
    }
    File f = SD.open(editing, FILE_WRITE);
    if (!f) {
        Serial.printf("notes: cannot write %s\n", editing.c_str());
        return;
    }
    f.print(text);
    f.close();
    loadedText = text;
    Serial.printf("notes: saved %s (%u bytes)\n", editing.c_str(), text.length());
}

// ---------------------------------------------------------------- rename, delete

// Hold a note: a box on the top layer with Rename / Delete, redrawn in place
// for each step.
lv_obj_t *dialog = nullptr;
lv_obj_t *nameField = nullptr;
lv_obj_t *dialogMsg = nullptr;
String target;

void closeDialog() {
    ui::closeModal(dialog);
    dialog = nullptr;
    nameField = nullptr;
    dialogMsg = nullptr;
    display::requestClean();
}

lv_obj_t *dialogText(const char *text) {
    lv_obj_t *l = lv_label_create(dialog);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t *dialogButton(const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(dialog);
    lv_obj_set_size(b, LV_PCT(100), 38);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

void newDialog() {
    if (dialog) {
        lv_obj_clean(dialog);
    } else {
        dialog = lv_obj_create(lv_layer_top());
        lv_obj_set_size(dialog, 220, LV_SIZE_CONTENT);
        lv_obj_set_style_border_width(dialog, 3, 0);
        lv_obj_set_style_radius(dialog, 12, 0);
        lv_obj_set_style_pad_all(dialog, 10, 0);
        lv_obj_set_style_pad_gap(dialog, 8, 0);
        lv_obj_set_flex_flow(dialog, LV_FLEX_FLOW_COLUMN);
        ui::pushModal(dialog, closeDialog);
    }
    lv_obj_center(dialog);
    nameField = nullptr;
    dialogMsg = nullptr;
    display::requestClean();
}

void onCancel(lv_event_t *) { closeDialog(); }

void deleteTarget() {
    SD.remove(target);
    Serial.printf("notes: deleted %s\n", target.c_str());
    showList();
}

void askDelete() {
    static String q;
    q = "Delete \"" + nameOf(target) + "\"?";
    ui::confirm(q.c_str(), deleteTarget);
}

void onDelete(lv_event_t *) {
    closeDialog();
    askDelete();
}

void onSaveName(lv_event_t *) {
    if (!nameField) return;
    const String name = cleanName(lv_textarea_get_text(nameField));
    const String to = pathFor(name);
    const char *error = nullptr;
    if (name.isEmpty()) {
        error = "Type a name.";
    } else if (to == target) {
        closeDialog();
        return;
    } else if (SD.exists(to) && !to.equalsIgnoreCase(target)) {
        error = "A note with that name exists.";
    } else if (!SD.rename(target, to)) {
        error = "Rename failed.";
    }
    Serial.printf("notes: rename %s -> %s: %s\n", target.c_str(), to.c_str(), error ? error : "ok");
    if (error) {
        lv_label_set_text(dialogMsg, error);
        return;
    }
    closeDialog();
    showList();
}

void onRename(lv_event_t *) {
    newDialog();
    lv_obj_align(dialog, LV_ALIGN_TOP_MID, 0, 30);
    dialogText("Name:");
    nameField = lv_textarea_create(dialog);
    lv_obj_set_width(nameField, LV_PCT(100));
    lv_textarea_set_one_line(nameField, true);
    lv_textarea_set_max_length(nameField, 40);
    lv_textarea_set_text(nameField, nameOf(target).c_str());
    lv_obj_set_style_anim_time(nameField, 0, LV_PART_CURSOR);  // no blinking: each blink is a refresh
    lv_obj_add_event_cb(nameField, onSaveName, LV_EVENT_READY, nullptr);  // Enter
    lv_group_focus_obj(nameField);
    dialogMsg = dialogText("Enter saves, Sym + Backspace cancels.");
    lv_obj_set_style_text_font(dialogMsg, &lv_font_montserrat_14, 0);
    lv_group_remove_obj(dialogButton(LV_SYMBOL_OK "  Save", onSaveName));  // touch: keys as above
    lv_group_remove_obj(dialogButton("Cancel", onCancel));
}

void onHold(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();
    if (dialog || !indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) return;  // keys: R and D
    lv_indev_wait_release(lv_indev_get_act());  // the release is not also a click
    target = *(String *)lv_event_get_user_data(e);
    newDialog();
    lv_obj_t *t = dialogText(nameOf(target).c_str());
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    dialogButton(LV_SYMBOL_EDIT "  Rename", onRename);
    dialogButton(LV_SYMBOL_TRASH "  Delete", onDelete);
    dialogButton("Cancel", onCancel);
}

// ---------------------------------------------------------------- list

void freeRowPath(lv_event_t *e) { delete (String *)lv_event_get_user_data(e); }

void onOpen(lv_event_t *e) {
    const String path = *(String *)lv_event_get_user_data(e);  // the row goes away
    openNote(path);
}

void onNew(lv_event_t *) { openNote(""); }

void showList() {
    resetPage();
    if (!mountFs()) {
        ui::section(root, "No SD card");
        ui::note(root, "Notes are kept on the SD card. Insert one and open Notes again.");
        return;
    }

    std::vector<Note> notes;
    File dir = SD.open(kDir);
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        if (f.isDirectory()) continue;
        Note n;
        n.path = String(kDir) + "/" + f.name();
        n.modified = f.getLastWrite();
        f.close();
        if (!n.path.endsWith(".txt")) continue;
        n.title = nameOf(n.path);
        notes.push_back(n);
    }
    dir.close();
    std::sort(notes.begin(), notes.end(), [](const Note &a, const Note &b) {
        if (a.modified != b.modified) return a.modified > b.modified;
        return strcasecmp(a.path.c_str(), b.path.c_str()) < 0;
    });

    lv_obj_t *add = lv_btn_create(root);
    lv_obj_set_size(add, LV_PCT(100), 38);
    lv_obj_add_event_cb(add, onNew, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *al = lv_label_create(add);
    lv_label_set_text(al, LV_SYMBOL_PLUS "  New note");
    lv_obj_center(al);

    char when[16];
    lv_obj_t *select = nullptr;  // the note just edited
    for (const Note &n : notes) {
        lv_obj_t *b = lv_btn_create(root);
        lv_obj_set_size(b, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(b, 6, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_gap(b, 2, 0);

        lv_obj_t *top = lv_obj_create(b);
        lv_obj_remove_style_all(top);
        lv_obj_clear_flag(top, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_t *t = lv_label_create(top);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_width(t, 160);
        lv_label_set_text(t, n.title.c_str());
        formatWhen(when, sizeof when, n.modified);
        lv_obj_t *w = lv_label_create(top);
        lv_obj_set_style_text_font(w, &lv_font_montserrat_14, 0);
        lv_label_set_text(w, when);
        lv_obj_align(w, LV_ALIGN_RIGHT_MID, 0, 0);


        String *path = new String(n.path);
        lv_obj_add_event_cb(b, onOpen, LV_EVENT_CLICKED, path);
        lv_obj_add_event_cb(b, onHold, LV_EVENT_LONG_PRESSED, path);
        lv_obj_add_event_cb(b, freeRowPath, LV_EVENT_DELETE, path);
        lv_obj_set_user_data(b, path);
        if (n.path == editing) select = b;
    }
    if (notes.empty()) ui::note(root, "No notes yet.");
    else ui::note(root, "Hold a note (or press R or D) to rename or delete it.");
    if (select) {
        lv_obj_update_layout(root);  // positions, for the page turn
        lv_group_focus_obj(select);
    }
}

// The note selected in the list, if any.
const String *selectedNote() {
    lv_obj_t *f = lv_group_get_focused(input::group());
    return f && lv_obj_get_parent(f) == root ? (const String *)lv_obj_get_user_data(f) : nullptr;
}

// ---------------------------------------------------------------- editor

void onEditorDeleted(lv_event_t *) {
    // Leaving by BOOT/home deletes the page without going through back.
    saveIfChanged();
    editor = nullptr;
}

void openNote(const String &path) {
    resetPage();
    editing = path;
    loadedText = path.length() ? readFile(path, kMaxNote) : "";

    editor = lv_textarea_create(root);
    lv_obj_set_size(editor, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_grow(editor, 1);
    lv_obj_set_style_border_width(editor, 0, 0);
    lv_obj_set_style_pad_all(editor, 2, 0);
    lv_textarea_set_max_length(editor, kMaxNote);
    lv_textarea_set_text(editor, loadedText.c_str());
    lv_textarea_set_placeholder_text(editor, "Start typing. The first line names the note.");
    lv_obj_set_style_anim_time(editor, 0, LV_PART_CURSOR);  // no blinking: each blink is a refresh
    lv_obj_clear_flag(editor, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_scrollbar_mode(editor, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(editor, onEditorDeleted, LV_EVENT_DELETE, nullptr);
    lv_group_focus_obj(editor);
    lv_textarea_set_cursor_pos(editor, LV_TEXTAREA_CURSOR_LAST);
}

bool changed() {
    if (!editor) return false;
    String text = lv_textarea_get_text(editor);
    if (editing.length()) return text != loadedText;
    text.trim();
    return !text.isEmpty();
}

void closeEditor() { showList(); }  // resetPage() drops the editor first: nothing is saved

// Sym + Enter in a note: save it and go back to the list.
bool onSave() {
    if (!editor) return false;
    saveIfChanged();
    showList();
    return true;
}

// Sym + Backspace in a note: leave without saving (asking first if it changed).
bool onCancelKey() {
    if (!editor) return false;
    if (changed()) ui::confirm("Discard changes?", closeEditor);
    else showList();
    return true;
}

bool onKey(char c) {
    if (editor) return false;
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (c == 'n') {
        openNote("");
        return true;
    }
    const String *path = selectedNote();
    if (!path || (c != 'r' && c != 'd')) return false;
    target = *path;
    if (c == 'r') onRename(nullptr);
    else askDelete();
    return true;
}

const char *help() {
    if (editor)
        return "Type\tThe first line names the note\nSym + Enter\tSave and close\n"
               "Sym + Backspace\tClose without saving";
    return "Space / Backspace\tMove\nEnter\tOpen\nN\tNew note\nR\tRename\nD\tDelete\n"
           "Sym + Backspace\tBack";
}

// Back: close the box; from a note, save and show the list; else the Reader.
bool onBack() {
    if (dialog) {
        closeDialog();
        return true;
    }
    if (editor) {
        saveIfChanged();
        showList();
        return true;
    }
    return false;
}

void onDeleted(lv_event_t *) {
    root = nullptr;
    if (dialog) lv_obj_del(dialog);
    dialog = nullptr;
}

}  // namespace

SaveWord saveWord(String front, String back) {
    if (!mountFs()) return SaveWord::Failed;
    for (String *s : {&front, &back}) {  // one line, one tab
        s->replace('\t', ' ');
        s->replace('\n', ' ');
    }
    const String line = front + "\t" + back + "\n";
    String start = front + "\t";
    start.toLowerCase();
    // The editor holds kMaxNote bytes, so a full note is followed by "Words 2", ...
    for (int n = 1;; n++) {
        const String path = pathFor(n == 1 ? String("Words") : "Words " + String(n));
        String text = SD.exists(path) ? readFile(path, kMaxNote) : String("");
        const bool newline = text.length() && !text.endsWith("\n");  // edited by hand
        const size_t size = text.length() + newline + line.length();
        text.toLowerCase();
        if (text.startsWith(start) || text.indexOf("\n" + start) >= 0) return SaveWord::Already;
        if (text.length() && size > kMaxNote) continue;
        File f = SD.open(path, FILE_APPEND);
        if (!f) return SaveWord::Failed;
        const String out = newline ? "\n" + line : line;
        const bool ok = f.print(out) == out.length();
        f.close();
        return ok ? SaveWord::Saved : SaveWord::Failed;
    }
}

void buildNotes(lv_obj_t *content) {
    root = content;
    lv_obj_add_event_cb(content, onDeleted, LV_EVENT_DELETE, nullptr);
    shell::setBackHandler(onBack);
    shell::setKeyHandler(onKey);
    shell::setSaveHandler(onSave);
    shell::setCancelHandler(onCancelKey);
    shell::setHelp(help);
    editing = "";
    showList();
}

}  // namespace os::apps
