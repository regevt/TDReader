// Books for the Reader: EPUB and TXT files in /Books on the SD card.
//
// A book is converted once into plain text, cached in /Books/.cache:
//   <file>.txt   UTF-8, one paragraph per line; a heading starts with \x01
//   <file>.toc   chapters: "<offset>\t<title>" per line
//   <file>.meta  "5\t<source size>\t<title>\t<author>\t<language>" (redone if the size changes)
//   recent       books opened, most recent first
//   <file>.pos   where you are (byte offset in the .txt), and on a second line
//                the end of that page (read so far)
//   <file>.p<n>  page starts for text size n (the Reader's cache)
// The Reader then only deals with that text, whatever the source was.
#pragma once

#include <Arduino.h>

#include <vector>

namespace os::book {

constexpr const char *kDir = "/Books";
constexpr const char *kCacheDir = "/Books/.cache";

struct Entry {
    String file;    // name in /Books, e.g. "Dracula.epub"
    String title;   // from the book once converted, else the file name
    int percent;    // read so far, -1 = not opened yet
};

std::vector<Entry> library();  // recently opened first (most recent at the top), then by title
void markOpened(const String &file);  // moves it to the top of the library

struct Chapter {
    uint32_t offset;
    String title;
};

// Conversion, a step at a time (each step is short, so the screen can show
// progress between steps).
class Converter {
public:
    explicit Converter(const String &file);
    ~Converter();
    bool needed() const { return need; }  // false: the cache is up to date
    // Does a step; returns false when finished (see ok() and error()).
    bool step();
    float progress() const;
    bool ok() const { return failed.isEmpty(); }
    const String &error() const { return failed; }

private:
    struct Impl;
    Impl *impl = nullptr;
    bool need = false;
    String failed;
};

// The converted book, in PSRAM.
struct Text {
    char *data = nullptr;
    uint32_t len = 0;
    String title;
    bool english = true;  // hyphenate (English patterns only)
    String language;      // as the book gives it ("nl", "en-GB"), "" if it doesn't
    std::vector<Chapter> chapters;
    ~Text();
};
bool load(const String &file, Text &out);

uint32_t savedPosition(const String &file);
// `offset`: the page's start; `readTo`: its end, for the % in the library.
void savePosition(const String &file, uint32_t offset, uint32_t readTo);
String cachePath(const String &file, const char *ext);
// Deletes the book and everything cached for it.
void remove(const String &file);

}  // namespace os::book
