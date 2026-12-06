#include "apps.h"

namespace os::apps {

namespace {

const App kReader = {"Reader", buildReader};
const App kSettings = {"Settings", buildSettings};
const App kNotes = {"Notes", buildNotes};

}  // namespace

const App &reader() { return kReader; }
const App &settings() { return kSettings; }
const App &notes() { return kNotes; }

}  // namespace os::apps
