// Reader: EPUB and TXT books from /Books on the SD card (see os/book.h).
//
// Library -> (preparing, once per book) -> reading. Pages are laid out here,
// line by line with the book font's real widths, so every page is exactly
// one screen; the page starts are cached per text size. Every page turn is a
// clean (full) refresh, so no ghosting builds up.
//
// Next page: swipe left/up, tap the right third, Space, Enter, arrow
// right/down. Previous: swipe right/down, tap the left third, Backspace,
// arrow left/up. M: menu (no touch for it); a tap outside it, or Enter
// with nothing typed, closes it. "< Library" at the top goes back to the library.
// The BOOT (side) button also turns to the next page (main.cpp). Holding a
// word looks it up in the dictionary (os/dict.h), in a dialog like the menu.
#include <Preferences.h>
#include <SD.h>

#include <algorithm>
#include <climits>
#include <memory>

#include "apps.h"
#include "hw/hw.h"
#include "os/book.h"
#include "os/dict.h"
#include "os/display_port.h"
#include "os/hyphen.h"
#include "os/input_port.h"
#include "os/power.h"
#include "os/storage.h"

extern "C" {
LV_FONT_DECLARE(book_serif_15)
LV_FONT_DECLARE(book_serif_16)
LV_FONT_DECLARE(book_serif_18)
LV_FONT_DECLARE(book_serif_bold_15)
LV_FONT_DECLARE(book_serif_bold_16)
LV_FONT_DECLARE(book_serif_bold_18)
}

namespace os::apps {

namespace {

const lv_font_t *const kFonts[] = {&book_serif_15, &book_serif_16, &book_serif_18};
const int kFontPx[] = {15, 16, 18};
// Headings: the same size, bold.
const lv_font_t *const kHeadingFonts[] = {&book_serif_bold_15, &book_serif_bold_16, &book_serif_bold_18};
constexpr int kSizes = 3;
constexpr int kIndentSpaces = 3;
constexpr uint32_t kPagesMagic = 0x35474150;  // "PAG5": bold headings at the text size

enum class View : uint8_t { Library, Preparing, Reading, Chapters } view = View::Library;

lv_obj_t *root = nullptr;
lv_timer_t *timer = nullptr;
String file;  // the open book
std::unique_ptr<book::Text> text;
std::unique_ptr<book::Converter> converter;

// ---------------------------------------------------------------- layout

struct Layout {
    const lv_font_t *font = nullptr;   // the text
    const lv_font_t *hfont = nullptr;  // headings (kHeadingFonts)
    int sizeIndex = 2;
    int width = 0;   // text width in px
    int height = 0;  // text height in px
    int lineH = 0, headH = 0;
    int spaceW = 0, hspaceW = 0;
    int indent = 0;
    int fullWidth = 0;  // justified lines reach this
    uint16_t w[0x180], hw[0x180];  // glyph widths for the common range
} L;

// One line of a page, as laid out: drawn by drawLines().
struct Line {
    uint32_t start, end;  // bytes of the text
    int16_t y;
    bool heading;  // bold, centred
    bool indent;   // a paragraph's first line
    bool justify;  // stretched to the full width (not a paragraph's last line)
    bool hyphen;   // a word broken here: a "-" after it
};
std::vector<Line> shown;  // the page on screen

std::vector<uint32_t> pages;  // page start offsets (complete once paginated)
uint32_t paginatePos = 0;     // where pagination continues (paginating while < text->len)
bool paginating = false;
int page = 0;
uint32_t resumeAt = 0;  // offset to show once pages are ready

lv_obj_t *pageObj = nullptr;
lv_obj_t *footer = nullptr, *progressLabel = nullptr, *chapterLabel = nullptr;  // reading: the bottom line
lv_obj_t *status = nullptr;  // preparing: progress text
lv_obj_t *menu = nullptr, *gotoField = nullptr;
lv_obj_t *dictView = nullptr, *dictBody = nullptr, *dictMore = nullptr;  // the dictionary dialog
lv_obj_t *dictSave = nullptr;  // its Save button's label
String cardFront, cardBack;    // what that saves
uint32_t hlStart = 0, hlEnd = 0;  // the word looked up, underlined while the dialog is open
uint32_t lastStatusMs = 0;
constexpr lv_coord_t kHeaderH = 30;  // library and reading: battery, Notes, Settings
constexpr lv_coord_t kFooterH = 16;  // reading: progress, on the screen's bottom edge
lv_obj_t *batteryLabel = nullptr;
lv_timer_t *batteryTimer = nullptr;

// Saved as "textsize" (index into kFonts; 3 was 22 px, now 18); "size" was
// the index when the sizes were 15, 18 and 22 px.
int sizeIndex() {
    Preferences p;
    p.begin("reader", true);
    int s = 2;  // 18 px
    if (p.isKey("textsize")) s = p.getInt("textsize", 2);
    else if (p.isKey("size")) {
        static const int kOld[] = {0, 2, 2};
        s = kOld[std::min(std::max((int)p.getInt("size", 1), 0), 2)];
    }
    p.end();
    return std::min(std::max(s, 0), kSizes - 1);
}

void saveSizeIndex(int s) {
    Preferences p;
    p.begin("reader", false);
    p.putInt("textsize", s);
    p.end();
}

uint32_t decode(const char *t, uint32_t n, uint32_t &i) {
    const uint8_t c = t[i++];
    if (c < 0x80) return c;
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = c & (0x3F >> more);
    for (int k = 0; k < more && i < n; k++) cp = (cp << 6) | (t[i++] & 0x3F);
    return cp;
}

int charW(uint32_t cp, bool heading) {
    if (cp < 0x180) return heading ? L.hw[cp] : L.w[cp];
    return lv_font_get_glyph_width(heading ? L.hfont : L.font, cp, 0);
}

// Room under the header (and the gap after it).
lv_coord_t bodyHeight() {
    return lv_obj_get_height(root) - lv_obj_get_style_pad_top(root, 0) - kHeaderH - lv_obj_get_style_pad_row(root, 0) -
           kFooterH - 4;
}

// Text area: everything between the header and the footer (progress).
void setupLayout(int s) {
    lv_obj_update_layout(root);  // sizes are known (right after boot they aren't yet)
    L.sizeIndex = s;
    L.font = kFonts[s];
    L.hfont = kHeadingFonts[s];
    for (uint32_t cp = 0; cp < 0x180; cp++) {
        L.w[cp] = cp < 0x20 ? 0 : lv_font_get_glyph_width(L.font, cp, 0);
        L.hw[cp] = cp < 0x20 ? 0 : lv_font_get_glyph_width(L.hfont, cp, 0);
    }
    L.spaceW = L.w[' '];
    L.hspaceW = L.hw[' '];
    L.indent = kIndentSpaces * L.spaceW;
    L.fullWidth = lv_obj_get_content_width(root);
    L.width = L.fullWidth - 4;  // slack
    L.height = bodyHeight();
    L.lineH = lv_font_get_line_height(L.font);
    L.headH = lv_font_get_line_height(L.hfont);
}

// Is the paragraph that contains `pos` a heading?
bool inHeading(uint32_t pos) {
    const char *t = text->data;
    while (pos > 0 && t[pos - 1] != '\n') pos--;
    return t[pos] == '\x01';
}

// A chapter (from the book's chapter list) starts at `pos`.
bool chapterStart(uint32_t pos) {
    const auto &c = text->chapters;
    const auto it = std::lower_bound(c.begin(), c.end(), pos,
                                     [](const book::Chapter &ch, uint32_t p) { return ch.offset < p; });
    return it != c.end() && it->offset == pos;
}

int textWidth(const char *t, uint32_t from, uint32_t to, bool heading) {
    int w = 0;
    for (uint32_t i = from; i < to;) w += charW(decode(t, to, i), heading);
    return w;
}

// Where the word t[p..q) can be broken so that its first part, with a
// hyphen, fits in `room` px: the end of that part, or p if nowhere. Uses the
// English patterns on the word's letters (punctuation around them is
// skipped), and breaks after a hyphen already in the word. Sets `addHyphen`.
uint32_t breakWord(const char *t, uint32_t p, uint32_t q, int room, bool &addHyphen) {
    uint32_t a = p, b = q;
    while (a < b && !isalpha((uint8_t)t[a])) a++;
    while (b > a && !isalpha((uint8_t)t[b - 1])) b--;
    bool ok[hyphen::kMaxWord] = {};
    bool letters = text->english && b > a && b - a <= (uint32_t)hyphen::kMaxWord;
    for (uint32_t i = a; letters && i < b; i++) letters = isalpha((uint8_t)t[i]);
    if (letters && !hyphen::points(t + a, b - a, ok)) letters = false;
    for (uint32_t end = q - 1; end > p; end--) {  // the longest first part that fits
        const bool afterDash = t[end - 1] == '-' && end - 1 > p;
        const bool pattern = letters && end > a && end < b && ok[end - a - 1];
        if (!afterDash && !pattern) continue;
        if (textWidth(t, p, end, false) + (afterDash ? 0 : L.w['-']) <= room) {
            addHyphen = !afterDash;
            return end;
        }
    }
    return p;
}

// Lays out one page starting at `pos`; returns where the next one starts.
// With `out`, also gives the page's lines.
// Every chapter starts on a new page; headings are bold (kHeadingFonts) and
// centred, with a blank line after them (and before, mid-page). Text lines
// are justified, with English words hyphenated where that fills a line.
uint32_t layoutPage(uint32_t pos, std::vector<Line> *out) {
    const char *t = text->data;
    const uint32_t n = text->len;
    if (out) out->clear();
    int y = 0;
    bool heading = pos < n && inHeading(pos);
    bool afterHeading = false;  // the paragraph before was a heading
    while (pos < n) {
        bool indent = false;
        if (pos == 0 || t[pos - 1] == '\n') {  // a paragraph starts
            const bool h = t[pos] == '\x01';
            if (y > 0 && chapterStart(pos)) break;
            const bool blank = h && y > 0 && !afterHeading;
            if (y > 0 && y + (h ? L.headH : L.lineH) + (blank ? L.lineH : 0) > L.height) break;
            if (blank) y += L.lineH;
            heading = h;
            if (h) pos++;
            indent = !h;
        } else if (y > 0 && y + (heading ? L.headH : L.lineH) > L.height) {
            break;
        }
        // One line: as many words as fit.
        const int spaceW = heading ? L.hspaceW : L.spaceW;
        const uint32_t start = pos;
        int x = indent ? L.indent : 0;
        uint32_t end = pos, p = pos;
        bool any = false, hyphenated = false;
        while (p < n && t[p] != '\n') {
            uint32_t q = p;
            int w = 0;
            while (q < n && t[q] != ' ' && t[q] != '\n') w += charW(decode(t, n, q), heading);
            const int need = (any ? spaceW : 0) + w;
            if (x + need <= L.width) {
                x += need;
                any = true;
                end = p = q;
                if (p < n && t[p] == ' ') p++;
                continue;
            }
            if (any && !heading) {  // the next word doesn't fit: break it with a hyphen?
                bool addHyphen = false;
                const uint32_t cut = breakWord(t, p, q, L.width - x - spaceW, addHyphen);
                if (cut > p) {
                    end = p = cut;
                    hyphenated = addHyphen;
                }
            } else if (!any) {  // one word wider than the line: break it anywhere
                q = p;
                w = 0;
                while (q < n && t[q] != ' ' && t[q] != '\n') {
                    uint32_t i = q;
                    const int cw = charW(decode(t, n, i), heading);
                    if (x + w + cw > L.width && q > p) break;
                    w += cw;
                    q = i;
                }
                end = p = q;
            }
            break;
        }
        if (p == start && p < n && t[p] != '\n') end = p = start + 1;  // always move on
        const bool paraEnd = p >= n || t[p] == '\n';
        if (out) out->push_back({start, end, (int16_t)y, heading, indent, !heading && !paraEnd, hyphenated});
        y += heading ? L.headH : L.lineH;
        pos = paraEnd && p < n ? p + 1 : p;
        if (paraEnd) {
            afterHeading = heading;
            if (heading && pos < n && y + L.lineH <= L.height && t[pos] != '\x01') y += L.lineH;  // blank after
        }
    }
    return pos;
}

String pagesPath() { return book::cachePath(file, ("p" + String(L.sizeIndex)).c_str()); }

bool loadPages() {
    File f = SD.exists(pagesPath()) ? SD.open(pagesPath()) : File();
    if (!f) return false;
    uint32_t hdr[4];
    bool ok = f.read((uint8_t *)hdr, sizeof hdr) == sizeof hdr && hdr[0] == kPagesMagic && hdr[1] == text->len &&
              hdr[2] == (uint32_t)L.width && hdr[3] == (uint32_t)L.height;
    if (ok) {
        const size_t count = (f.size() - sizeof hdr) / 4;
        pages.resize(count);
        ok = count > 0 && f.read((uint8_t *)pages.data(), count * 4) == count * 4;
    }
    f.close();
    if (!ok) pages.clear();
    return ok;
}

void savePages() {
    File f = SD.open(pagesPath(), FILE_WRITE);
    if (!f) return;
    const uint32_t hdr[4] = {kPagesMagic, text->len, (uint32_t)L.width, (uint32_t)L.height};
    f.write((const uint8_t *)hdr, sizeof hdr);
    f.write((const uint8_t *)pages.data(), pages.size() * 4);
    f.close();
}

int pageOf(uint32_t offset) {
    const auto it = std::upper_bound(pages.begin(), pages.end(), offset);
    return std::max(0, (int)(it - pages.begin()) - 1);
}

// ---------------------------------------------------------------- views

void showLibrary();
void showReading();
void startPagination(uint32_t keepOffset);

void stopTimer() {
    if (timer) lv_timer_del(timer);
    timer = nullptr;
}

void closeMenu() {
    if (!menu) return;
    ui::closeModal(menu);
    menu = gotoField = nullptr;
    display::requestClean();
}

void stopBatteryTimer() {
    if (batteryTimer) lv_timer_del(batteryTimer);
    batteryTimer = nullptr;
    batteryLabel = nullptr;
}

lv_obj_t *keysHint = nullptr;  // the library's bottom line

void closeDict();

void resetPage() {
    closeDict();
    stopBatteryTimer();
    pageObj = status = progressLabel = chapterLabel = nullptr;
    if (keysHint) lv_obj_del(keysHint);
    keysHint = nullptr;
    if (footer) lv_obj_del(footer);
    footer = nullptr;
    lv_obj_set_style_pad_bottom(root, 8, 0);
    lv_obj_clean(root);
    lv_obj_scroll_to_y(root, 0, LV_ANIM_OFF);
    display::requestClean();
}

// Where the page on screen ends: the last one at the end of the text (100%).
uint32_t pageEnd() { return page + 1 < (int)pages.size() ? pages[page + 1] : text->len; }

void savePlace() { book::savePosition(file, pages[page], pageEnd()); }

void closeBook() {
    stopTimer();
    closeMenu();
    if (text && !pages.empty() && !paginating) savePlace();  // still laying out: the saved place stands
    converter.reset();
    text.reset();
    pages.clear();
    paginating = false;
}

void showStatus(const String &s) {
    if (status && millis() - lastStatusMs > 700) {
        lv_label_set_text(status, s.c_str());
        lastStatusMs = millis();
    }
}

// The book being read, kept across restarts (deep sleep wakes into it).
void rememberBook(const String &f) {
    Preferences p;
    p.begin("reader", false);
    p.putString("open", f);
    p.end();
}

String rememberedBook() {
    Preferences p;
    p.begin("reader", true);
    const String f = p.getString("open", "");
    p.end();
    return f;
}

// Closing a book on purpose (back to the library): nothing to reopen.
void leaveBook() {
    closeBook();
    rememberBook("");
    power::setReading("", -1);
}

void openError(const String &why) {
    leaveBook();
    showLibrary();
    ui::note(root, ("Could not open the book: " + why).c_str());
}

// The work behind "Preparing": conversion steps, then pagination slices.
void onWork(lv_timer_t *) {
    power::keepFast();  // conversion and pagination: full CPU speed
    const uint32_t until = millis() + 40;
    if (converter) {
        while (millis() < until) {
            if (converter->step()) continue;
            if (!converter->ok()) {
                openError(converter->error());
                return;
            }
            converter.reset();
            break;
        }
        if (converter) {
            showStatus("Preparing the book...\n" + String((int)(converter->progress() * 100)) + "%");
            return;
        }
        text.reset(new book::Text);
        if (!book::load(file, *text)) {
            openError("can't read the converted text (SD card full?)");
            return;
        }
        startPagination(book::savedPosition(file));
        return;
    }
    if (paginating) {
        while (paginatePos < text->len && millis() < until) {
            paginatePos = layoutPage(paginatePos, nullptr);
            if (paginatePos < text->len) pages.push_back(paginatePos);
        }
        if (paginatePos < text->len) {
            showStatus("Laying out pages...\n" + String((int)((uint64_t)paginatePos * 100 / text->len)) + "%");
            return;
        }
        paginating = false;
        savePages();
        stopTimer();
        page = pageOf(resumeAt);
        showReading();
    }
}

void showPreparing(const char *what) {
    view = View::Preparing;
    resetPage();
    status = lv_label_create(root);
    lv_obj_set_width(status, LV_PCT(100));
    lv_obj_set_style_text_align(status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(status, 100, 0);
    lv_label_set_text(status, what);
    lastStatusMs = millis();
    if (!timer) timer = lv_timer_create(onWork, 5, nullptr);
}

// Pages for the current text size: from the cache, else laid out now.
void startPagination(uint32_t keepOffset) {
    resumeAt = keepOffset;
    setupLayout(sizeIndex());
    if (loadPages()) {
        stopTimer();
        page = pageOf(resumeAt);
        showReading();
        return;
    }
    pages.assign(1, 0);
    paginatePos = 0;
    paginating = true;
    showPreparing("Laying out pages...");
}

void openBook(const String &f) {
    closeBook();
    file = f;
    rememberBook(f);
    book::markOpened(f);
    converter.reset(new book::Converter(file));
    if (!converter->ok()) {
        const String why = converter->error();
        converter.reset();
        openError(why);
        return;
    }
    if (!converter->needed()) {
        converter.reset();
        text.reset(new book::Text);
        if (!book::load(file, *text)) {
            openError("can't read the converted text");
            return;
        }
        startPagination(book::savedPosition(file));
        return;
    }
    showPreparing("Preparing the book...");
}

// ---------------------------------------------------------------- reading

String chapterAt(uint32_t offset) {
    String title;
    for (const book::Chapter &c : text->chapters) {
        if (c.offset > offset) break;
        title = c.title;
    }
    return title;
}

// The words of line `l` where drawLines() puts them: fn(start, end, x) for
// each, x from the left edge of the text. A justified line gets its spare
// width spread over the gaps between its words.
template <class Fn>
void forEachWord(const Line &l, Fn fn) {
    const char *t = text->data;
    int x = l.indent ? L.indent : 0;
    if (l.heading) x = std::max(0, (L.fullWidth - textWidth(t, l.start, l.end, true)) / 2);
    int gaps = 0, spare = 0;
    if (l.justify) {  // the width of the words, and what is left for the gaps
        int words = 0, used = l.hyphen ? L.w['-'] : 0;
        for (uint32_t i = l.start; i < l.end;) {
            uint32_t j = i;
            while (j < l.end && t[j] != ' ') j++;
            used += textWidth(t, i, j, false);
            words++;
            i = j + 1;
        }
        gaps = words - 1;
        spare = std::max(0, L.fullWidth - x - used);
    }
    int k = 0;
    for (uint32_t i = l.start; i < l.end; k++) {
        uint32_t j = i;
        while (j < l.end && t[j] != ' ') j++;
        fn(i, j, x);
        x += textWidth(t, i, j, l.heading);
        if (!l.justify) x += l.heading ? L.hspaceW : L.spaceW;
        else if (gaps > 0) x += spare / gaps + (k < spare % gaps ? 1 : 0);
        i = j + 1;
    }
}

// Draws `shown` (the page's lines) word by word, and the line under the
// word looked up (hlStart..hlEnd), both halves when it is broken.
void drawLines(lv_event_t *e) {
    if (!text) return;
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t box;
    lv_obj_get_content_coords(lv_event_get_target(e), &box);
    const char *t = text->data;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.color = lv_color_black();
    d.flag = LV_TEXT_FLAG_EXPAND;  // never wrap
    lv_draw_rect_dsc_t under;
    lv_draw_rect_dsc_init(&under);
    under.bg_color = lv_color_black();
    String word;
    for (const Line &l : shown) {
        d.font = l.heading ? L.hfont : L.font;
        const int h = lv_font_get_line_height(d.font);
        forEachWord(l, [&](uint32_t i, uint32_t j, int x) {
            word = "";
            for (uint32_t c = i; c < j; c++) word += t[c];
            if (j >= l.end && l.hyphen) word += '-';
            const lv_area_t a = {(lv_coord_t)(box.x1 + x), (lv_coord_t)(box.y1 + l.y), (lv_coord_t)(box.x2 + 200),
                                 (lv_coord_t)(box.y1 + l.y + h)};
            lv_draw_label(ctx, &d, &a, word.c_str(), nullptr);
            const uint32_t from = std::max(i, hlStart), to = std::min(j, hlEnd);
            if (from >= to) return;
            const int y = box.y1 + l.y + h - d.font->base_line + 2;
            const lv_area_t u = {(lv_coord_t)(box.x1 + x + textWidth(t, i, from, l.heading)), (lv_coord_t)y,
                                 (lv_coord_t)(box.x1 + x + textWidth(t, i, to, l.heading) - 1), (lv_coord_t)(y + 1)};
            lv_draw_rect(ctx, &under, &u);
        });
    }
}

// The footer: the book read so far, and the pages after this one in the
// chapter. Also tells the lock screen.

void updateProgress() {
    const int pct = text->len ? (int)((uint64_t)pageEnd() * 100 / text->len) : 0;
    power::setReading(text->title, pct);
    if (!progressLabel) return;
    uint32_t next = UINT32_MAX;  // where the next chapter starts
    for (const book::Chapter &c : text->chapters) {
        if (c.offset > pages[page]) {
            next = c.offset;
            break;
        }
    }
    const int last = next == UINT32_MAX ? (int)pages.size() - 1 : pageOf(next) - 1;
    const int left = last - page;
    lv_label_set_text_fmt(progressLabel, "%d%%", pct);
    if (text->chapters.empty()) lv_label_set_text(chapterLabel, "");
    else if (left <= 0) lv_label_set_text(chapterLabel, "Last page of chapter");
    else if (left == 1) lv_label_set_text(chapterLabel, "1 page left in chapter");
    else lv_label_set_text_fmt(chapterLabel, "%d pages left in chapter", left);
}

void drawPage() {
    if (!pageObj || pages.empty()) return;
    layoutPage(pages[page], &shown);
    lv_obj_invalidate(pageObj);
    updateProgress();
}

void turn(int by) {
    const int to = std::min(std::max(page + by, 0), (int)pages.size() - 1);
    if (to == page) return;
    page = to;
    drawPage();
    savePlace();
    display::requestClean();  // every page: a whole new screen of text, no ghosting
}

void showMenu();

void onPageTap(lv_event_t *) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER || menu) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    if (pt.x < LV_HOR_RES / 3) turn(-1);
    else if (pt.x > LV_HOR_RES * 2 / 3) turn(1);  // the middle does nothing: the menu is on M
}

// ---------------------------------------------------------------- dictionary

constexpr int kDictMargin = 6;  // from the screen's edge
constexpr int kDictSaveH = 28;  // its Save button

String slice(uint32_t from, uint32_t to) {
    String s;
    s.reserve(to - from);
    for (uint32_t i = from; i < to; i++) s += text->data[i];
    return s;
}

bool wordChar(uint32_t cp) {
    return (cp < 0x80 && isalnum(cp)) || (cp >= 0xC0 && cp < 0x2000 && cp != 0xD7 && cp != 0xF7);
}

// Narrows [a, b) to the word without the punctuation around it.
void trimWord(uint32_t &a, uint32_t &b) {
    const char *t = text->data;
    uint32_t first = b, last = a;
    for (uint32_t i = a; i < b;) {
        const uint32_t at = i;
        if (wordChar(decode(t, b, i))) {
            if (first == b) first = at;
            last = i;
        }
    }
    if (first < last) {
        a = first;
        b = last;
    }
}

// The word at (x, y), relative to the top left of the text: [start, end)
// in the text, the whole word even when it is broken over two lines or
// pages (the break is only on screen: the text has the word whole); `at`
// is the letter under the finger. `lineY`: that line, on the page.
bool wordAt(int px, int py, uint32_t &start, uint32_t &end, uint32_t &at, int &lineY) {
    const char *t = text->data;
    const Line *line = nullptr;
    int best = INT_MAX;
    for (const Line &l : shown) {
        const int h = l.heading ? L.headH : L.lineH;
        const int d = py < l.y ? l.y - py : py >= l.y + h ? py - (l.y + h) + 1 : 0;
        if (d < best) {
            best = d;
            line = &l;
        }
    }
    if (!line || best > L.lineH / 2) return false;
    best = INT_MAX;
    int wordX = 0;
    forEachWord(*line, [&](uint32_t i, uint32_t j, int x) {
        if (j == i) return;
        const int w = textWidth(t, i, j, line->heading);
        const int d = px < x ? x - px : px >= x + w ? px - (x + w) + 1 : 0;
        if (d < best) {
            best = d;
            start = i;
            end = j;
            wordX = x;
        }
    });
    if (best > 16) return false;  // a finger's width off: nothing there
    at = start;
    for (uint32_t i = start, x = wordX; i < end;) {  // the letter under the finger
        const uint32_t c = i;
        x += charW(decode(t, end, i), line->heading);
        at = c;
        if ((int)x > px) break;
    }
    const auto gap = [](char c) { return c == ' ' || c == '\n' || c == '\x01'; };
    while (start > 0 && !gap(t[start - 1])) start--;
    while (end < text->len && !gap(t[end])) end++;
    lineY = line->y;
    return true;
}

void closeDict() {
    if (!dictView) return;
    ui::closeModal(dictView);
    dictView = dictBody = dictMore = dictSave = nullptr;
    hlStart = hlEnd = 0;
    if (pageObj) lv_obj_invalidate(pageObj);
    display::requestClean();
}

void updateMore() {
    if (dictMore) lv_label_set_text(dictMore, lv_obj_get_scroll_bottom(dictBody) > 0 ? "more  " LV_SYMBOL_DOWN : "");
}

// Long entries turn in pages, like everything else. False at the end.
bool turnDict(int by) {
    if (!dictBody) return false;
    const lv_coord_t step = lv_obj_get_content_height(dictBody) - lv_font_get_line_height(&book_serif_16);
    const lv_coord_t dy = by > 0 ? -LV_MIN(step, lv_obj_get_scroll_bottom(dictBody))
                                 : LV_MIN(step, lv_obj_get_scroll_top(dictBody));
    if (dy == 0) return false;
    lv_obj_scroll_by(dictBody, 0, dy, LV_ANIM_OFF);
    updateMore();
    display::requestClean();
    return true;
}

// Save: the word and its first translation as a line in the Words note.
// Closes the dialog, unless the card can't be written.
void saveCard() {
    if (!dictSave) return;
    if (saveWord(cardFront, cardBack) == SaveWord::Failed) lv_label_set_text(dictSave, "Not saved: SD card?");
    else closeDict();
}
void onDictSave(lv_event_t *) { saveCard(); }

// The first translation alone: "walk" of "walk, run — to move on the feet".
String firstTranslation(const dict::Result &r) {
    for (const dict::Entry &e : r.entries) {
        if (e.senses.empty()) continue;
        String t = e.senses[0];
        const int dash = t.indexOf(" \xE2\x80\x94 ");  // an em dash, then the explanation
        if (dash >= 0) t = t.substring(0, dash);
        const int comma = t.indexOf(", ");
        return comma > 0 ? t.substring(0, comma) : t;
    }
    return "";
}

bool onDictKey(char c) {
    if (c == ' ' || c == hw::kKeyDown || c == hw::kKeyRight) turnDict(1);
    else if (c == hw::kKeyBackspace || c == hw::kKeyUp || c == hw::kKeyLeft) turnDict(-1);
    else if (c == hw::kKeyEnter) closeDict();
    else if (c == 's' || c == 'S') saveCard();
    return true;  // nothing reaches the page under it
}

void onDictBackdrop(lv_event_t *e) {
    if (lv_event_get_target(e) == dictView) closeDict();  // a tap outside the box
}
void onDictBox(lv_event_t *) {  // a tap in it: the next page, or at the end close
    if (!turnDict(1)) closeDict();
}
void onDictGesture(lv_event_t *) {
    lv_indev_t *indev = lv_indev_get_act();
    const lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    lv_indev_wait_release(indev);
    turnDict(dir == LV_DIR_LEFT || dir == LV_DIR_TOP ? 1 : -1);
}

lv_obj_t *dictLabel(lv_obj_t *parent, const lv_font_t *font, const char *s) {
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, s);
    return l;
}

// The dialog: the word and what the dictionary has for it, in a box like
// the menu's, away from the word (`wordY`, on the screen) so it stays in view.
void showDict(const String &word, const dict::Result &r, bool haveDict, lv_coord_t wordY, lv_coord_t wordH) {
    dictView = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(dictView);
    lv_obj_set_size(dictView, LV_HOR_RES, LV_VER_RES);
    lv_obj_add_flag(dictView, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(dictView, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(dictView, onDictBackdrop, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(dictView, onDictGesture, LV_EVENT_GESTURE, nullptr);
    ui::pushModal(dictView, closeDict, onDictKey);

    lv_obj_t *box = lv_obj_create(dictView);
    lv_obj_set_size(box, LV_HOR_RES - 2 * kDictMargin, LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 8, 0);
    lv_obj_set_style_pad_gap(box, 4, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(box, onDictBox, LV_EVENT_CLICKED, nullptr);
    const bool above = wordY + wordH / 2 > LV_VER_RES / 2;  // the word in the lower half: the box above it
    lv_obj_align(box, above ? LV_ALIGN_TOP_MID : LV_ALIGN_BOTTOM_MID, 0, above ? kDictMargin : -kDictMargin);

    lv_obj_t *row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title = lv_label_create(row);
    lv_obj_set_style_text_font(title, &book_serif_bold_18, 0);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(title, LV_PCT(75));
    lv_label_set_text(title, word.c_str());
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);
    if (r.found) {
        lv_obj_t *dir = lv_label_create(row);
        lv_obj_set_style_text_font(dir, &lv_font_montserrat_14, 0);
        String d = r.from + " > " + r.to;
        d.toUpperCase();
        lv_label_set_text(dir, d.c_str());
        lv_obj_align(dir, LV_ALIGN_RIGHT_MID, 0, 0);
    }

    dictBody = lv_obj_create(box);
    lv_obj_remove_style_all(dictBody);
    lv_obj_set_size(dictBody, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(dictBody, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(dictBody, 3, 0);
    lv_obj_clear_flag(dictBody, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);  // pages (turnDict)
    lv_obj_set_scrollbar_mode(dictBody, LV_SCROLLBAR_MODE_OFF);
    // As tall as there is room for beside the word (the rest pages).
    const lv_coord_t room = above ? wordY - 2 * kDictMargin : LV_VER_RES - (wordY + wordH) - 2 * kDictMargin;
    lv_obj_set_style_max_height(dictBody, LV_MAX(90, room - 60 - kDictSaveH), 0);
    if (!haveDict) {
        dictLabel(dictBody, &book_serif_16,
                  "No dictionary on the SD card. Make one with tools/make_dict.py and copy its Dict folder to the card.");
    } else if (!r.found) {
        dictLabel(dictBody, &book_serif_16, "Not in the dictionary.");
    }
    for (const dict::Entry &e : r.entries) {
        if (e.head.length()) dictLabel(dictBody, &book_serif_bold_16, e.head.c_str());
        for (const String &s : e.senses) {
            lv_obj_t *l = dictLabel(dictBody, &book_serif_16, ("\xE2\x80\xA2 " + s).c_str());  // a bullet
            lv_obj_set_style_pad_left(l, 4, 0);
        }
    }
    if (r.found) {  // the bottom line: Save, and "more" when it doesn't all fit
        cardFront = word;
        cardBack = firstTranslation(r);
        lv_obj_t *bottom = lv_obj_create(box);
        lv_obj_remove_style_all(bottom);
        lv_obj_set_size(bottom, LV_PCT(100), kDictSaveH);
        lv_obj_clear_flag(bottom, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *save = lv_btn_create(bottom);
        lv_obj_set_size(save, LV_SIZE_CONTENT, kDictSaveH);
        lv_obj_set_style_pad_hor(save, 10, 0);
        lv_obj_set_style_pad_ver(save, 0, 0);
        lv_obj_set_style_radius(save, 6, 0);
        lv_obj_set_ext_click_area(save, 6);
        lv_obj_add_event_cb(save, onDictSave, LV_EVENT_CLICKED, nullptr);
        lv_group_remove_obj(save);  // keys: S
        lv_obj_align(save, LV_ALIGN_LEFT_MID, 0, 0);
        dictSave = lv_label_create(save);
        lv_obj_set_style_text_font(dictSave, &lv_font_montserrat_14, 0);
        lv_label_set_text(dictSave, LV_SYMBOL_SAVE "  Save");
        lv_obj_center(dictSave);
        dictMore = lv_label_create(bottom);
        lv_obj_set_style_text_font(dictMore, &lv_font_montserrat_14, 0);
        lv_obj_align(dictMore, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_update_layout(dictView);
    updateMore();
    display::requestClean();
}

lv_point_t pressAt;  // where the finger went down on the page

void onPagePressed(lv_event_t *) {
    lv_indev_t *indev = lv_indev_get_act();
    if (indev && lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) lv_indev_get_point(indev, &pressAt);
}

// Holding a word: look it up.
void onPageHold(lv_event_t *) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER || menu || dictView || !text) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    if (LV_ABS(pt.x - pressAt.x) > 12 || LV_ABS(pt.y - pressAt.y) > 12) return;  // a slow swipe, not a hold
    lv_area_t box;
    lv_obj_get_content_coords(pageObj, &box);
    uint32_t start, end, at;
    int lineY;
    if (!wordAt(pt.x - box.x1, pt.y - box.y1, start, end, at, lineY)) return;
    lv_indev_wait_release(indev);  // letting go is not also a tap or a swipe
    power::keepFast();
    // The piece of a hyphenated word that was pressed (zee-egel), tried if the whole isn't there.
    uint32_t partStart = at, partEnd = at;
    while (partStart > start && text->data[partStart - 1] != '-') partStart--;
    while (partEnd < end && text->data[partEnd] != '-') partEnd++;
    const String word = slice(start, end), part = partEnd - partStart < end - start ? slice(partStart, partEnd) : "";
    const bool haveDict = dict::available();
    const dict::Result r = haveDict ? dict::lookup(word, part, text->language) : dict::Result();
    hlStart = start;
    hlEnd = end;
    trimWord(hlStart, hlEnd);
    lv_obj_invalidate(pageObj);
    showDict(slice(hlStart, hlEnd), r, haveDict, box.y1 + lineY, L.lineH);
}

// "87%", or "87" and a lightning bolt on USB power. Only changed text redraws.
void updateBattery(lv_timer_t *) {
    if (!batteryLabel) return;
    const int pct = hw::batteryPercent();
    char buf[16];
    if (pct < 0) snprintf(buf, sizeof buf, "%s", hw::usbPowered() ? LV_SYMBOL_CHARGE : "");
    else snprintf(buf, sizeof buf, "%d%s", pct, hw::usbPowered() ? " " LV_SYMBOL_CHARGE : "%");
    if (strcmp(buf, lv_label_get_text(batteryLabel)) != 0) lv_label_set_text(batteryLabel, buf);
}

void showLibrary();
void closeBook();

void onSettings(lv_event_t *) { shell::open(settings()); }

void onLibraryLink(lv_event_t *) {
    leaveBook();
    showLibrary();
}
void onNotes(lv_event_t *) { shell::open(notes()); }

lv_obj_t *headerButton(lv_obj_t *row, const char *symbol, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(row);
    lv_obj_set_size(b, 36, kHeaderH);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_ext_click_area(b, 4);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_group_remove_obj(b);  // touch only: N and S on the keyboard
    lv_obj_t *icon = lv_label_create(b);
    lv_label_set_text(icon, symbol);
    lv_obj_center(icon);
    return b;
}

// Top of the library and of every page: on the left a title, or with
// `link` a tappable "< Library"; on the right the battery level, then small
// Notes and Settings buttons.
lv_obj_t *addHeader(const char *title, const lv_font_t *font, lv_event_cb_t link = nullptr) {
    lv_obj_t *row = lv_obj_create(root);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), kHeaderH);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *gear = headerButton(row, LV_SYMBOL_SETTINGS, onSettings);
    lv_obj_align(gear, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *pen = headerButton(row, LV_SYMBOL_EDIT, onNotes);
    lv_obj_align_to(pen, gear, LV_ALIGN_OUT_LEFT_MID, -6, 0);

    batteryLabel = lv_label_create(row);
    lv_obj_set_style_text_font(batteryLabel, &lv_font_montserrat_16, 0);
    lv_label_set_text(batteryLabel, "");
    updateBattery(nullptr);
    lv_obj_align_to(batteryLabel, pen, LV_ALIGN_OUT_LEFT_MID, -8, 0);
    batteryTimer = lv_timer_create(updateBattery, 60000, nullptr);

    lv_obj_t *t = lv_label_create(row);
    lv_obj_set_style_text_font(t, font, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, LV_HOR_RES - 16 - 2 * 36 - 6 - 60);  // up to the battery level
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, 0);
    if (link) {
        lv_obj_set_width(t, LV_SIZE_CONTENT);
        lv_obj_set_style_text_decor(t, LV_TEXT_DECOR_UNDERLINE, 0);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(t, 8);
        lv_obj_add_event_cb(t, link, LV_EVENT_CLICKED, nullptr);
    }
    return t;
}


void showReading() {
    view = View::Reading;
    resetPage();
    addHeader(LV_SYMBOL_LEFT " Library", &lv_font_montserrat_16, onLibraryLink);
    pageObj = lv_obj_create(root);
    lv_obj_remove_style_all(pageObj);
    lv_obj_set_size(pageObj, LV_PCT(100), bodyHeight());
    lv_obj_add_flag(pageObj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(pageObj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(pageObj, onPageTap, LV_EVENT_SHORT_CLICKED, nullptr);  // not after a hold
    lv_obj_add_event_cb(pageObj, onPagePressed, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(pageObj, onPageHold, LV_EVENT_LONG_PRESSED, nullptr);

    lv_obj_add_event_cb(pageObj, drawLines, LV_EVENT_DRAW_MAIN, nullptr);

    // On the screen (not in the page's content), at the very bottom.
    footer = lv_obj_create(lv_obj_get_screen(root));
    lv_obj_remove_style_all(footer);
    lv_obj_set_size(footer, lv_obj_get_content_width(root), kFooterH);
    lv_obj_align(footer, LV_ALIGN_BOTTOM_MID, 0, -1);
    lv_obj_clear_flag(footer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    progressLabel = lv_label_create(footer);
    chapterLabel = lv_label_create(footer);
    for (lv_obj_t *l : {progressLabel, chapterLabel}) {
        lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
        lv_label_set_text(l, "");
    }
    lv_obj_align(progressLabel, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_align(chapterLabel, LV_ALIGN_RIGHT_MID, 0, 0);
    drawPage();
}

// ---------------------------------------------------------------- menu

lv_obj_t *menuButton(lv_obj_t *parent, const char *text, lv_event_cb_t cb) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, LV_PCT(100), 36);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

void onSize(lv_event_t *e) {
    const int s = (int)(intptr_t)lv_event_get_user_data(e);
    closeMenu();
    if (s == L.sizeIndex) return;
    saveSizeIndex(s);
    startPagination(pages.empty() ? 0 : pages[page]);
}
void onBackdrop(lv_event_t *e) {
    if (lv_event_get_target(e) == menu) closeMenu();  // a tap outside the box
}

void showChapters();
void onMenuChapters(lv_event_t *) {
    closeMenu();
    showChapters();
}

// Enter in the field: go to that %, or with nothing typed just close the menu.
void onGoto(lv_event_t *) {
    if (!gotoField) return;
    if (!*lv_textarea_get_text(gotoField)) {
        closeMenu();
        return;
    }
    const int pct = std::min(100, atoi(lv_textarea_get_text(gotoField)));
    closeMenu();
    page = pageOf((uint64_t)text->len * pct / 100);
    drawPage();
    savePlace();
    display::requestClean();
}

void showMenu() {
    if (menu || !text) return;
    // `menu` is a transparent full-screen backdrop (a tap on it closes the
    // menu); the box sits on it.
    menu = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(menu);
    lv_obj_set_size(menu, LV_HOR_RES, LV_VER_RES);
    lv_obj_add_flag(menu, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(menu, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(menu, onBackdrop, LV_EVENT_CLICKED, nullptr);
    ui::pushModal(menu, closeMenu);

    lv_obj_t *box = lv_obj_create(menu);
    lv_obj_set_size(box, 220, LV_SIZE_CONTENT);
    lv_obj_align(box, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 12, 0);
    lv_obj_set_style_pad_all(box, 10, 0);
    lv_obj_set_style_pad_gap(box, 8, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(box);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_label_set_text(title, text->title.c_str());

    lv_obj_t *row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 8, 0);
    // Text size: one button per size, in its own font; the current one underlined.
    lv_obj_t *current = nullptr;
    for (int i = 0; i < kSizes; i++) {
        lv_obj_t *b = lv_btn_create(row);
        lv_obj_set_height(b, 36);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_pad_hor(b, 0, 0);
        lv_obj_add_event_cb(b, onSize, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, kFonts[i], 0);
        lv_label_set_text_fmt(l, "Aa %d", kFontPx[i]);
        if (i == L.sizeIndex) {
            lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_UNDERLINE, 0);
            current = b;
        }
        lv_obj_center(l);
    }
    lv_obj_t *b = nullptr;

    if (!text->chapters.empty()) menuButton(box, LV_SYMBOL_LIST "  Chapters", onMenuChapters);

    row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(row, 8, 0);
    gotoField = lv_textarea_create(row);
    lv_obj_set_flex_grow(gotoField, 1);
    lv_textarea_set_one_line(gotoField, true);
    lv_textarea_set_accepted_chars(gotoField, "0123456789");
    lv_textarea_set_max_length(gotoField, 3);
    lv_textarea_set_placeholder_text(gotoField, "Go to %");
    lv_obj_set_style_anim_time(gotoField, 0, LV_PART_CURSOR);
    lv_obj_add_event_cb(gotoField, onGoto, LV_EVENT_READY, nullptr);
    ui::menuField(gotoField);  // Enter on it, then type the %, then Enter
    b = menuButton(row, "Go", onGoto);
    lv_obj_set_width(b, 56);
    lv_group_remove_obj(b);  // keys: Enter in the field
    lv_group_focus_obj(current);  // keys start on the current size
    display::requestClean();
}

// ---------------------------------------------------------------- chapters

void onChapter(lv_event_t *e) {
    const uint32_t offset = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    page = pageOf(offset);
    savePlace();
    showReading();
}

void onChaptersClose(lv_event_t *) { showReading(); }

// Focuses `obj` (if any), turning the page to it.
void focusOn(lv_obj_t *obj) {
    if (!obj) return;
    lv_obj_update_layout(root);  // positions, for the page turn
    lv_group_focus_obj(obj);
}

void showChapters() {
    if (!text || text->chapters.empty()) return;
    view = View::Chapters;
    resetPage();
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *close = lv_btn_create(root);
    lv_obj_set_size(close, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_pad_hor(close, 10, 0);
    lv_obj_set_style_radius(close, 6, 0);
    lv_obj_add_event_cb(close, onChaptersClose, LV_EVENT_CLICKED, nullptr);
    lv_group_remove_obj(close);  // keys: Sym + Backspace
    lv_obj_t *cl = lv_label_create(close);
    lv_label_set_text(cl, LV_SYMBOL_CLOSE " Close");
    lv_obj_center(cl);
    const String current = chapterAt(pages[page]);
    lv_obj_t *here = nullptr;
    for (const book::Chapter &c : text->chapters) {
        lv_obj_t *b = lv_btn_create(root);
        if (c.title == current) here = b;
        lv_obj_set_size(b, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(b, 6, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_add_event_cb(b, onChapter, LV_EVENT_CLICKED, (void *)(uintptr_t)c.offset);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_label_set_text_fmt(l, "%s%s", c.title == current ? LV_SYMBOL_RIGHT " " : "", c.title.c_str());
    }
    focusOn(here);
}

// ---------------------------------------------------------------- library

std::vector<book::Entry> shelf;  // what the buttons point at
int focusIndex = -1;             // the book to select when the library is shown next

void onBook(lv_event_t *e) {
    const auto *entry = (const book::Entry *)lv_event_get_user_data(e);
    openBook(entry->file);
}

void onLookAgain(lv_event_t *) { showLibrary(); }

void showLibrary() {
    view = View::Library;
    resetPage();
    addHeader("Library", &lv_font_montserrat_20);
    // A fixed line at the bottom (on the screen, not in the paged content).
    keysHint = lv_label_create(lv_obj_get_screen(root));
    lv_obj_set_style_text_font(keysHint, &lv_font_montserrat_14, 0);
    lv_label_set_text(keysHint, "Shift + Shift: keys");
    lv_obj_align(keysHint, LV_ALIGN_BOTTOM_MID, 0, -3);
    lv_obj_set_style_pad_bottom(root, 24, 0);
    if (!storage::sdAvailable(true)) {  // also mounts the card (the Reader is built at boot)
        shelf.clear();
        ui::note(root, "No SD card. Put one in with your books in the Books folder.");
        lv_obj_t *b = lv_btn_create(root);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_add_event_cb(b, onLookAgain, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, LV_SYMBOL_REFRESH "  Look again");
        lv_obj_center(l);
        return;
    }
    shelf = book::library();
    lv_obj_t *select = nullptr;  // where a deleted book was, else the book just closed
    for (const book::Entry &b : shelf) {
        lv_obj_t *btn = lv_btn_create(root);
        lv_obj_set_user_data(btn, (void *)&b);
        const int i = &b - shelf.data();
        if (i == focusIndex || (focusIndex < 0 && b.file == file)) select = btn;
        lv_obj_set_size(btn, LV_PCT(100), 40);
        lv_obj_set_style_pad_hor(btn, 6, 0);
        lv_obj_set_style_radius(btn, 6, 0);
        lv_obj_add_event_cb(btn, onBook, LV_EVENT_CLICKED, (void *)&b);
        lv_obj_t *t = lv_label_create(btn);
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_width(t, 165);
        lv_label_set_text(t, b.title.c_str());
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t *p = lv_label_create(btn);
        lv_obj_set_style_text_font(p, &lv_font_montserrat_14, 0);
        if (b.percent < 0) lv_label_set_text(p, "new");
        else lv_label_set_text_fmt(p, "%d%%", b.percent);
        lv_obj_align(p, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    if (shelf.empty())
        ui::note(root, "No books yet. Put .epub or .txt files in the Books folder on the SD card.");
    focusIndex = -1;
    focusOn(select);
}

// D in the library: delete the selected book, after a Yes.
String toDelete;

void deleteBook() {
    book::remove(toDelete);
    if (toDelete == file) {
        file = "";
        rememberBook("");
    }
    showLibrary();
}

void askDelete() {
    lv_obj_t *f = lv_group_get_focused(input::group());
    const auto *entry = f ? (const book::Entry *)lv_obj_get_user_data(f) : nullptr;
    if (!entry) return;
    toDelete = entry->file;
    focusIndex = entry - shelf.data();
    if (focusIndex >= (int)shelf.size() - 1) focusIndex--;  // the last one: the one above it
    static String q;
    q = "Delete \"" + entry->title + "\"?";
    ui::confirm(q.c_str(), deleteBook);
}

// ---------------------------------------------------------------- navigation

bool onSwipe(lv_dir_t dir) {
    if (view != View::Reading || menu) return false;
    if (dir == LV_DIR_LEFT || dir == LV_DIR_TOP) turn(1);
    else turn(-1);
    return true;
}

bool onKey(char c) {
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (c == 'n') {
        shell::open(notes());
        return true;
    }
    if (c == 's') {
        shell::open(settings());
        return true;
    }
    switch (view) {
        case View::Reading:
            switch (c) {
                case ' ':
                case hw::kKeyRight:
                case hw::kKeyDown: turn(1); return true;
                case hw::kKeyBackspace:
                case hw::kKeyLeft:
                case hw::kKeyUp: turn(-1); return true;
                case 'm': showMenu(); return true;
                case 'c': showChapters(); return true;
                case 'l':
                    leaveBook();
                    showLibrary();
                    return true;
                case hw::kKeyEnter: return true;  // nothing while reading
                default: return false;
            }
        case View::Library:
            if (c == 'd') {
                askDelete();
                return true;
            }
            return false;
        default:
            return false;
    }
}

const char *help() {
    switch (view) {
        case View::Reading:
            return "Space\tNext page\nBackspace\tPrevious page\nM\tMenu: text size, go to %\n"
                   "C\tChapters\nL\tLibrary\nN\tNotes\nS\tSettings\n"
                   "Side button\tNext page; hold: sleep\n"
                   "Hold a word\tDictionary (touch)";
        case View::Chapters:
            return "Space / Backspace\tMove\nEnter\tGo to the chapter\nSym + Backspace\tBack to the page";
        default:
            return "Space / Backspace\tMove\nEnter\tOpen the book\nD\tDelete the book\nN\tNotes\nS\tSettings";
    }
}

bool onBack() {
    if (menu) {
        closeMenu();
        return true;
    }
    if (view == View::Chapters) {
        showReading();
        return true;
    }
    if (view == View::Reading || view == View::Preparing) {
        leaveBook();
        showLibrary();
        return true;
    }
    return false;
}

// Back from Notes or Settings: the battery is fresh.
void onScreenLoaded(lv_event_t *) { updateBattery(nullptr); }

void onDeleted(lv_event_t *) {
    keysHint = footer = nullptr;  // go with the screen
    stopBatteryTimer();
    closeBook();
    if (menu) lv_obj_del(menu);
    menu = nullptr;
    if (dictView) lv_obj_del(dictView);
    dictView = dictBody = dictMore = dictSave = nullptr;
    root = nullptr;
}

}  // namespace

bool readerOnPage() {
    return root && view == View::Reading && !ui::modalOpen() && lv_scr_act() == lv_obj_get_screen(root);
}

void readerNextPage() {
    if (readerOnPage()) turn(1);
}

void buildReader(lv_obj_t *content) {
    root = content;
    view = View::Library;
    lv_obj_add_event_cb(content, onDeleted, LV_EVENT_DELETE, nullptr);
    lv_obj_add_event_cb(lv_obj_get_screen(content), onScreenLoaded, LV_EVENT_SCREEN_LOADED, nullptr);
    shell::setBackHandler(onBack);
    shell::setSwipeHandler(onSwipe);
    shell::setKeyHandler(onKey);
    shell::setHelp(help);
    // Back where we were: the book open before a restart (deep sleep), if it is still there.
    const String last = rememberedBook();
    if (last.length() && storage::sdAvailable(true) && SD.exists(String(book::kDir) + "/" + last)) {
        openBook(last);
        return;
    }
    showLibrary();
}

}  // namespace os::apps
