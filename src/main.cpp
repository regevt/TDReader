// TDReader: an e-book reader (LVGL) on the T-Deck Pro's e-paper display.
// At boot the hardware is set up and the Reader's library appears. The
// display runs at the factory +/-15 V only (see epd::setConfig).
// BOOT button: tap = sleep, hold 1.5 s = power menu.
//
// Serial commands, with ARDUINO_USB_CDC_ON_BOOT=1 (115200 baud, end with Enter):
//   wifi <ssid>|<pw>   save Wi-Fi credentials (settings memory only) and turn Wi-Fi on
//   feature [key on|off]  list the switches, or set one (keys in os/features.cpp)
//   webfiles on|off    SD card over Wi-Fi (prints the address and password)
//   book <file>        convert a book in /Books and print the result
//   sdput <bytes> <path>  write a file to the SD card; the raw bytes follow
//   power              charger registers, fuel gauge, CPU speed, average use
//   sleep              lock now
//   touchcal <dx> <dy> touch offset in pixels
// Display (for tuning the driver; not needed to use the reader):
//   cfg                show the fast-refresh settings
//   clear / deepclear  full refresh to white (~1 s / ~3 s), removes ghosting
//   hz <5..200>        controller frame rate
//   drive <1..63>      drive frames for changing pixels
//   settle <1..254>    active mode: refreshes a changed pixel keeps being driven
//   hold <0..63>       reinforcement frames for unchanged pixels (diff mode)
//   mode active|direct|diff  waveform selection mode (see display/epd.h)
//   ram new|old|both   direct mode: which controller RAM gets the frame
//   spi <MHz>          SPI clock
//   tcon <hex>         gate/source non-overlap (00 = shortest, 22 = default)
//   pws <hex>          source/VCOM power saving (00 = off, 88 = OTP default)
//   btst <6 hex>       booster strength, e.g. 171717 (default) or 3F3F3F (max)
//   vcom <hex>         VCOM DC level: -0.1 V x (value+1), e.g. 0F = -1.6 V
//   vcomhold on|off    keep VCOM at DC between refreshes instead of floating
//   boost on|off       accepted, but always off (factory voltage only)
//   lab                time refresh variants (nothing changes on screen)
//   otp                dump and decode the factory waveforms
#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>

#include "board.h"
#include "display/epd.h"
#include "display/uc8253_otp.h"
#include "hw/hw.h"
#include "os/book.h"
#include "os/display_port.h"
#include "os/features.h"
#include "os/input_port.h"
#include "os/net.h"
#include "os/power.h"
#include "os/shell.h"
#include "os/storage.h"
#include "os/webfiles.h"

static void printHelp() {
    Serial.println("commands: wifi SSID|PASS | feature [KEY on|off] | webfiles on|off | book FILE | sdput BYTES PATH | "
                   "power | sleep | touchcal DX DY");
    Serial.println("display: cfg | clear | deepclear | hz N | drive N | settle N | hold N | mode active|direct|diff | "
                   "ram new|old|both | spi MHz | tcon HEX | pws HEX | btst HEX6 | vcom HEX | vcomhold on|off | "
                   "boost on|off | lab | otp");
}

static void handleCommand(String line) {
    line.trim();
    if (line.isEmpty()) return;
    os::display::waitIdle();  // the panel must be idle before anything touches it
    int sp = line.indexOf(' ');
    String cmd = sp < 0 ? line : line.substring(0, sp);
    String arg = sp < 0 ? "" : line.substring(sp + 1);
    arg.trim();
    long n = arg.toInt();

    epd::Config cfg = epd::config();
    bool changed = true;
    if (cmd == "hz" && n > 0) {
        cfg.frameRateHz = n;
    } else if (cmd == "drive" && n > 0) {
        cfg.driveFrames = n > 252 ? 252 : n;
    } else if (cmd == "hold" && arg.length()) {
        cfg.holdFrames = n;
    } else if (cmd == "spi" && n > 0) {
        cfg.spiHz = n * 1000000UL;
    } else if (cmd == "mode" && (arg == "direct" || arg == "diff" || arg == "active")) {
        cfg.mode = arg == "direct" ? epd::Mode::Direct
                   : arg == "diff" ? epd::Mode::Diff
                                   : epd::Mode::Active;
    } else if (cmd == "settle" && n > 0) {
        cfg.settleFrames = n;
    } else if (cmd == "tcon" && arg.length()) {
        cfg.tcon = strtol(arg.c_str(), nullptr, 16);
    } else if (cmd == "pws" && arg.length()) {
        cfg.pws = strtol(arg.c_str(), nullptr, 16);
    } else if (cmd == "boost" && (arg == "on" || arg == "off")) {
        cfg.boost = arg == "on";
    } else if (cmd == "vcomhold" && (arg == "on" || arg == "off")) {
        cfg.vcomHold = arg == "on";
    } else if (cmd == "vcom" && arg.length()) {  // hex VDCS value, e.g. vcom 0F = -1.6 V
        cfg.vcom = strtol(arg.c_str(), nullptr, 16) & 0x7F;
    } else if (cmd == "btst" && arg.length() == 6) {  // e.g. btst 3F3F3F
        uint32_t v = strtoul(arg.c_str(), nullptr, 16);
        cfg.btst[0] = v >> 16;
        cfg.btst[1] = v >> 8;
        cfg.btst[2] = v;
    } else if (cmd == "ram" && (arg == "new" || arg == "old" || arg == "both")) {
        cfg.directRam = arg == "new" ? epd::DirectRam::New
                        : arg == "old" ? epd::DirectRam::Old
                                       : epd::DirectRam::Both;
    } else {
        changed = false;
    }
    if (changed) {
        epd::setConfig(cfg);
        Serial.println(epd::describe());
        return;
    }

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
    if (cmd == "power") {  // charger registers and gauge readings
        hw::printPower(Serial);
        const os::power::Usage u = os::power::usage();
        Serial.printf("  cpu %lu MHz; average awake %.1f mA over %lu min, asleep %.1f mA over %lu min\n",
                      (unsigned long)getCpuFrequencyMhz(), u.awakeMa, (unsigned long)u.awakeMinutes, u.asleepMa,
                      (unsigned long)u.asleepMinutes);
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

    if (cmd == "lab") {
        epd::runTimingLab(Serial);
    } else if (cmd == "clear") {
        epd::clear();
        Serial.println("cleared");
    } else if (cmd == "deepclear") {
        uint32_t t0 = millis();
        epd::deepClear();
        Serial.printf("deep clear took %lu ms\n", (unsigned long)(millis() - t0));
    } else if (cmd == "cfg") {
        Serial.println(epd::describe());
    } else if (cmd == "otp") {
        uc8253::dumpOtp(Serial);
    } else {
        printHelp();
        return;
    }
    os::display::resume();  // these commands drew on the panel directly
}

void setup() {
#if ARDUINO_USB_CDC_ON_BOOT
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

    epd::begin();
    lv_init();
    os::display::begin();
    os::input::begin();
    os::net::begin();
    os::features::begin();  // after input and net: it applies their switches
    os::power::begin();
    os::shell::begin();
    printHelp();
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

    // BOOT button: tap = sleep, hold 1.5 s = power menu.
    static uint32_t bootDownSince = 0;
    static bool menuShown = false;
    const bool bootDown = digitalRead(PIN_BOOT) == LOW;
    if (bootDown) {
        if (!bootDownSince) bootDownSince = millis();
        if (!menuShown && millis() - bootDownSince >= 1500) {
            os::power::showMenu();
            menuShown = true;
        }
        lv_disp_trig_activity(nullptr);
    } else if (bootDownSince) {
        const bool tap = !menuShown;
        bootDownSince = 0;
        menuShown = false;
        if (tap) os::power::sleepNow();  // returns once woken (BOOT is released by then)
    }

    lv_timer_handler();
    os::display::service();
    os::net::loop();
    os::webfiles::loop();
    os::power::loop();
    delay(2);
}
