#include "storage.h"

#include <SD.h>

#include "tdeck_pins.h"

namespace os::storage {

namespace {
bool mounted = false;
}

bool sdAvailable(bool recheck) {
    if (mounted && !recheck) return true;
    if (mounted) {
        File r = SD.open("/");
        const bool ok = r && r.isDirectory();
        r.close();
        if (ok) return true;
        Serial.println("sd: card gone");
        SD.end();
        mounted = false;
    }
    mounted = SD.begin(PIN_SD_CS, SPI, 20000000);
    if (mounted) Serial.printf("sd: mounted, %llu MB\n", SD.cardSize() / (1024 * 1024));
    return mounted;
}

}  // namespace os::storage
