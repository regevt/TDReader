// Feature switches: persistent on/off settings, applied to the hardware
// when they change.
#pragma once

#include <Arduino.h>

namespace os::features {

enum Feature : uint8_t {
    Wifi,              // ESP32 Wi-Fi radio (on demand: see os/net.h)
    KeyBacklight,      // keyboard backlight
    Touch,             // the touch screen (off: keys only)
    Count,
};

struct Info {
    const char *key;    // storage key
    const char *name;   // shown in Settings
    bool defaultOn;
};

const Info &info(Feature f);

void begin();  // loads saved values and applies them
bool enabled(Feature f);
void set(Feature f, bool on);  // saves and applies

}  // namespace os::features
