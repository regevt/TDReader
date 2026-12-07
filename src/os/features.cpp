#include "features.h"

#include <Preferences.h>

#include "board.h"
#include "input_port.h"
#include "net.h"

namespace os::features {

namespace {

const Info kInfo[Count] = {
    {"wifi", "Wi-Fi", false},
    {"kblight", "Keyboard light", false},
    {"touch", "Touch screen", true},
};

bool state[Count];
Preferences prefs;

void apply(Feature f, bool on) {
    switch (f) {
        case Wifi:
            net::enable(on);
            break;
        case KeyBacklight:
            board::setKeyboardBacklight(on ? board::kKeyboardLightOn : 0);
            break;
        case Touch:
            input::enableTouch(on);
            break;
        default:
            break;
    }
}

}  // namespace

const Info &info(Feature f) { return kInfo[f]; }

void begin() {
    prefs.begin("features", false);
    for (int i = 0; i < Count; i++) {
        state[i] = prefs.getBool(kInfo[i].key, kInfo[i].defaultOn);
        apply((Feature)i, state[i]);
    }
}

bool enabled(Feature f) { return state[f]; }

void set(Feature f, bool on) {
    if (state[f] == on) return;
    state[f] = on;
    prefs.putBool(kInfo[f].key, on);
    apply(f, on);
}

}  // namespace os::features
