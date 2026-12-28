// App registry: the Reader (home screen), and Notes and Settings opened from it.
#pragma once

#include <Arduino.h>

#include "os/shell.h"

namespace os::apps {

const App &reader();
const App &settings();
const App &notes();

// App builders (one file each).
void buildSettings(lv_obj_t *content);
void buildSystem(lv_obj_t *content);
void buildReader(lv_obj_t *content);
void buildNotes(lv_obj_t *content);

void startTouchCalibration();

// Adds "front<tab>back" as a line to the Words note (/Notes/Words.txt), the
// format Anki imports. A word that is already there isn't added again.
enum class SaveWord : uint8_t { Saved, Already, Failed };
SaveWord saveWord(String front, String back);

// A book page is showing, with nothing (menu, dialog, other screen) over it.
bool readerOnPage();
void readerNextPage();  // does nothing unless readerOnPage()

}  // namespace os::apps
