// TDReader: an e-book reader (LVGL) on the T-Deck Pro's e-paper display.
// At boot the hardware is set up and the Reader's library appears. The
// display uses GxEPD2 with the panel's factory waveforms (os/display_port).
// BOOT (side) button: on a book page, tap = next page, hold = sleep;
// everywhere else, tap = sleep, hold 1.5 s = power menu.
//
// Serial commands, with ARDUINO_USB_CDC_ON_BOOT=1 (115200 baud, end with Enter):
//   wifi <ssid>|<pw>   save Wi-Fi credentials (settings memory only) and turn Wi-Fi on
//   feature [key on|off]  list the switches, or set one (keys in os/features.cpp)
//   webfiles on|off    SD card over Wi-Fi (prints the address and password)
//   book <file>        convert a book in /Books and print the result
//   dict <word>        look a word up in the dictionary (Dutch first)
//   sdput <bytes> <path>  write a file to the SD card; the raw bytes follow
//                      (a + after every 4 KB written: wait for it before sending more)
//   power              charger registers, fuel gauge, CPU speed, average use
//   sleep              lock now
//   touchcal <dx> <dy> touch offset in pixels
//   clear              clean (full) refresh of the screen
#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>

#include "board.h"
#include "hw/hw.h"
#include "os/apps/apps.h"
#include "os/book.h"
#include "os/dict.h"
#include "os/display_port.h"
#include "os/features.h"
#include "os/input_port.h"
#include "os/net.h"
#include "os/power.h"
#include "os/shell.h"
#include "os/storage.h"
#include "os/webfiles.h"

static void printHelp() {
    Serial.println("commands: wifi SSID|PASS | feature [KEY on|off] | webfiles on|off | book FILE | dict WORD | sdput BYTES PATH | "
                   "power | sleep | touchcal DX DY | clear");
}

static void handleCommand(String line) {
    line.trim();
    if (line.isEmpty()) return;
    os::display::waitIdle();  // the panel must be idle before anything touches it
    int sp = line.indexOf(' ');
    String cmd = sp < 0 ? line : line.substring(0, sp);
    String arg = sp < 0 ? "" : line.substring(sp + 1);
    arg.trim();

    // Settings that never touch the panel.
    if (cmd == "wifi") {  // wifi <ssid>|<password>
        const int bar = arg.indexOf('|');
        if (bar < 0) {
            Serial.println("usage: wifi <ssid>|<password>");
            return;
        }
        os::net::setCredentials(arg.substring(0, bar), arg.substring(bar + 1));
        os::features::set(os::features::Wifi, true);
        Serial.printf("wifi: saved \"%s\"\n", arg.substring(0, bar).c_str());
        return;
    }
    if (cmd == "feature") {  // feature <key> on|off (keys as in os/features.cpp); alone: list them
        if (arg.isEmpty()) {
            for (int i = 0; i < os::features::Count; i++) {
                const auto f = (os::features::Feature)i;
                Serial.printf("  %-9s %s\n", os::features::info(f).key, os::features::enabled(f) ? "on" : "off");
            }
            return;
        }
        const int sp2 = arg.indexOf(' ');
        const String key = arg.substring(0, sp2), val = arg.substring(sp2 + 1);
        for (int i = 0; i < os::features::Count; i++) {
            if (key == os::features::info((os::features::Feature)i).key) {
                os::features::set((os::features::Feature)i, val == "on");
                Serial.printf("%s %s\n", key.c_str(), val == "on" ? "on" : "off");
                return;
            }
        }
        Serial.println("unknown feature");
        return;
    }
    if (cmd == "webfiles") {  // webfiles on|off: SD card over Wi-Fi (as in Settings)
        if (arg == "off") os::webfiles::stop();
        else if (!os::webfiles::start()) Serial.println("webfiles: Wi-Fi not connected");
        if (os::webfiles::active())
            Serial.printf("webfiles: %s  user tdeck  password %s\n", os::webfiles::ip().c_str(), os::webfiles::password().c_str());
        return;
    }
    if (cmd == "sdput") {  // sdput <bytes> <path>, then the raw bytes: write a file to the SD card
        const int sp2 = arg.indexOf(' ');
        const size_t size = arg.substring(0, sp2).toInt();
        const String path = arg.substring(sp2 + 1);
        if (os::storage::sdAvailable(true))
            for (int i = path.indexOf('/', 1); i > 0; i = path.indexOf('/', i + 1)) SD.mkdir(path.substring(0, i));
        File f = os::storage::sdAvailable() && sp2 > 0 ? SD.open(path, FILE_WRITE) : File();
        if (!f) {
            Serial.println("sdput: can't open");
            return;
        }
        Serial.println("sdput: ready");
        size_t got = 0;
        uint32_t last = millis();
        uint8_t buf[256];
        while (got < size && millis() - last < 5000) {
            const int n = Serial.read(buf, std::min(sizeof buf, size - got));
            if (n > 0) {
                f.write(buf, n);
                if ((got + n) / 4096 != got / 4096) Serial.print('+');  // flow control: room for 4 KB more
                got += n;
                last = millis();
            }
        }
        f.close();
        Serial.printf("sdput: %u of %u bytes\n", (unsigned)got, (unsigned)size);
        return;
    }
    if (cmd == "book") {  // book <file in /Books>: convert it and print the result (Reader test)
        if (!os::storage::sdAvailable(true)) return;
        const uint32_t t0 = millis();
        {
            os::book::Converter c(arg);
            while (c.step()) {
            }
            Serial.printf("book: %s in %lu ms (%s)\n", c.ok() ? "converted" : "failed", (unsigned long)(millis() - t0),
                          c.ok() ? (c.needed() ? "new" : "cached") : c.error().c_str());
        }
        os::book::Text t;
        if (!os::book::load(arg, t)) return;
        Serial.printf("book: \"%s\", %u bytes, %u chapters\n", t.title.c_str(), (unsigned)t.len, (unsigned)t.chapters.size());
        for (const os::book::Chapter &ch : t.chapters) Serial.printf("  @%u %s\n", (unsigned)ch.offset, ch.title.c_str());
        Serial.println("---");
        Serial.write((const uint8_t *)t.data, std::min<uint32_t>(t.len, 1500));
        Serial.println("\n---");
        return;
    }
    if (cmd == "dict") {  // dict <word>: the dictionary (Reader test)
        const uint32_t t0 = millis();
        const os::dict::Result r = os::dict::lookup(arg, "", "nl");
        Serial.printf("dict: %s in %lu ms\n", r.found ? (r.from + " > " + r.to).c_str() : "not found",
                      (unsigned long)(millis() - t0));
        for (const os::dict::Entry &e : r.entries) {
            Serial.printf("  %s\n", e.head.c_str());
            for (const String &s : e.senses) Serial.printf("    %s\n", s.c_str());
        }
        return;
    }
    if (cmd == "power") {  // charger registers and gauge readings
        hw::printPower(Serial);
        Serial.printf("  cpu %lu MHz\n", (unsigned long)getCpuFrequencyMhz());
        Serial.print("  bq25896:");
        for (uint8_t r = 0; r <= 0x14; r++) {
            Wire.beginTransmission(I2C_ADDR_BQ25896);
            Wire.write(r);
            Wire.endTransmission(false);
            Wire.requestFrom((int)I2C_ADDR_BQ25896, 1);
            Serial.printf(" %02X=%02X", r, Wire.available() ? Wire.read() : 0xEE);
        }
        Serial.println();
        return;
    }
    if (cmd == "sleep") {
        os::power::sleepNow();
        return;
    }
    if (cmd == "touchcal") {  // touchcal <dx> <dy>
        const int sp2 = arg.indexOf(' ');
        os::input::setTouchOffset(arg.toInt(), sp2 < 0 ? 0 : arg.substring(sp2 + 1).toInt());
        Serial.println("touch offset saved");
        return;
    }

    if (cmd == "clear") {
        Serial.println("clean refresh");
    } else {
        printHelp();
        return;
    }
    os::display::resume();  // redraw everything with a clean refresh
}

void setup() {
#if ARDUINO_USB_CDC_ON_BOOT
    Serial.setRxBufferSize(16384);  // sdput: room for what arrives while the SD card is busy writing
    Serial.begin(115200);
    // Never wait for the computer to read the console: with no program on the
    // port, output is dropped instead of blocking (Serial.flush() would wait
    // forever, so it is not used anywhere).
    Serial.setTxTimeoutMs(0);
    delay(500);  // give the USB-CDC console a moment to attach
#endif
    // Without the USB console, Serial is UART0, whose pins go to the
    // (unpowered) GPS: it is never started, and printing to it does nothing.
    Serial.println("\n=== TDReader ===");

    board::begin();
    pinMode(PIN_BOOT, INPUT_PULLUP);
    if (!hw::beginKeyboard()) Serial.println("keyboard not found");
    if (!hw::beginTouch()) Serial.println("touch not found");
    if (!hw::beginCharger()) Serial.println("charger not found");
    if (!hw::beginGauge()) Serial.println("fuel gauge not found");

    lv_init();
    os::display::begin();
    os::input::begin();
    os::net::begin();
    os::features::begin();  // after input and net: it applies their switches
    os::power::begin();
    os::shell::begin();
    printHelp();
}

// BOOT (side) button. On a book page: tap = next page, hold = sleep.
// Everywhere else: tap = sleep, hold 1.5 s = power menu.
static void handleBootButton() {
    constexpr uint32_t kBounceMs = 30;  // contact bounce must not turn a second page
    constexpr uint32_t kHoldSleepMs = 800;
    constexpr uint32_t kHoldMenuMs = 1500;
    static bool down = false;
    static bool used = false;    // this press has done its work (or is the one that started the device)
    static bool onPage = false;  // a book page was showing when it went down
    static bool first = true;
    static uint32_t changedAt = 0;

    const bool pressed = digitalRead(PIN_BOOT) == LOW;
    if (pressed != down && (first || millis() - changedAt >= kBounceMs)) {
        down = pressed;
        changedAt = millis();
        if (down) {
            used = first;
            onPage = os::apps::readerOnPage();
        } else if (!used) {
            used = true;
            if (onPage) os::apps::readerNextPage();
            else os::power::sleepNow();  // returns once woken (BOOT is released by then)
        }
    }
    first = false;
    if (!down) return;
    lv_disp_trig_activity(nullptr);
    if (used || millis() - changedAt < (onPage ? kHoldSleepMs : kHoldMenuMs)) return;
    used = true;
    if (onPage) os::power::sleepNow();
    else os::power::showMenu();
}

void loop() {
    static String line;
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n' || c == '\r') {
            handleCommand(line);
            line = "";
        } else if (line.length() < 64) {
            line += c;
        }
    }

    handleBootButton();

    lv_timer_handler();
    os::display::service();
    os::net::loop();
    os::webfiles::loop();
    os::power::loop();
    os::power::nap();
    delay(2);
}
