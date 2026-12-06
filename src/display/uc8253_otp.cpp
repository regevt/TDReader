#include "uc8253_otp.h"

#include <SPI.h>

#include "tdeck_pins.h"

namespace uc8253 {

namespace {

// Datasheet read cycle is >= 350 ns; 2 us per bit leaves plenty of margin.
inline void halfBit() { delayMicroseconds(1); }

void bbWriteByte(uint8_t b) {
    pinMode(PIN_SPI_MOSI, OUTPUT);
    for (int i = 7; i >= 0; i--) {
        digitalWrite(PIN_SPI_MOSI, (b >> i) & 1);
        halfBit();
        digitalWrite(PIN_SPI_SCK, HIGH);  // controller latches on the rising edge
        halfBit();
        digitalWrite(PIN_SPI_SCK, LOW);
    }
}

// The controller puts the MSB on SDA as soon as CS falls (with DC high) and
// shifts the next bit out on each falling edge, so sample before rising.
uint8_t bbReadByte() {
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        halfBit();
        v = (v << 1) | digitalRead(PIN_SPI_MOSI);
        digitalWrite(PIN_SPI_SCK, HIGH);
        halfBit();
        digitalWrite(PIN_SPI_SCK, LOW);
    }
    return v;
}

// csToggle: release CS between the command and the data phase. The datasheet
// is ambiguous about this, so readOtp() tries both.
bool readOtpOnce(uint8_t *buf, size_t len, bool csToggle) {
    digitalWrite(PIN_EPD_CS, LOW);
    digitalWrite(PIN_EPD_DC, LOW);
    bbWriteByte(0xA2);  // READ OTP
    if (csToggle) digitalWrite(PIN_EPD_CS, HIGH);
    digitalWrite(PIN_EPD_DC, HIGH);
    pinMode(PIN_SPI_MOSI, INPUT);
    halfBit();
    if (csToggle) digitalWrite(PIN_EPD_CS, LOW);
    bbReadByte();  // first byte of an OTP read is a dummy
    for (size_t i = 0; i < len; i++) buf[i] = bbReadByte();
    digitalWrite(PIN_EPD_CS, HIGH);
    return buf[0] == 0xA5;
}

int8_t asTemp(uint8_t v) { return (int8_t)v; }

// One LUT group: [repeat][L/F 1-1][L/F 1-2][L/F 2-1][L/F 2-2][rep s1][rep s2]
// A repeat value N means N runs (0 is treated as 1). Checked on hardware:
// TR7 decodes to 30 frames = 600 ms at 50 Hz against a measured 690 ms
// partial refresh (the rest is GxEPD2's per-frame power-on).
inline uint32_t runs(uint8_t r) { return r ? r : 1; }

uint32_t lutFrames(const uint8_t *lut, int groups) {
    uint32_t total = 0;
    for (int g = 0; g < groups; g++) {
        const uint8_t *p = lut + g * 7;
        uint32_t s1 = (p[1] & 0x3F) + (p[2] & 0x3F);
        uint32_t s2 = (p[3] & 0x3F) + (p[4] & 0x3F);
        total += runs(p[0]) * (runs(p[5]) * s1 + runs(p[6]) * s2);
    }
    return total;
}

void printLut(Print &out, const char *name, const uint8_t *lut, int groups) {
    static const char *kLevel[] = {"0", "+", "-", "H"};  // 0V, VSH, VSL, VDHR
    out.printf("    %-5s", name);
    for (int g = 0; g < groups; g++) {
        const uint8_t *p = lut + g * 7;
        bool empty = true;
        for (int i = 1; i <= 4; i++) empty &= (p[i] & 0x3F) == 0;
        if (empty) continue;
        out.printf(" [x%lu", (unsigned long)runs(p[0]));
        for (int i = 1; i <= 4; i++) {
            out.printf(" %s%u", kLevel[p[i] >> 6], p[i] & 0x3F);
            if (i == 2) out.printf("/r%lu |", (unsigned long)runs(p[5]));
        }
        out.printf("/r%lu]", (unsigned long)runs(p[6]));
    }
    out.printf("  = %lu frames\n", (unsigned long)lutFrames(lut, groups));
}

uint16_t frameRateHz(uint8_t frs) {
    static const uint16_t kHigh[] = {130, 140, 150, 160, 170, 180, 190, 200};
    frs &= 0x1F;
    return frs < 24 ? 5 * (frs + 1) : kHigh[frs - 24];
}

}  // namespace

bool readOtp(uint8_t *buf, size_t len) {
    SPI.end();  // hand the pins back to GPIO for bit-banging
    pinMode(PIN_SPI_SCK, OUTPUT);
    digitalWrite(PIN_SPI_SCK, LOW);
    pinMode(PIN_EPD_DC, OUTPUT);
    pinMode(PIN_EPD_CS, OUTPUT);
    digitalWrite(PIN_EPD_CS, HIGH);

    bool ok = readOtpOnce(buf, len, false) || readOtpOnce(buf, len, true);

    SPI.begin(PIN_SPI_SCK, PIN_SPI_MISO, PIN_SPI_MOSI);
    return ok;
}

void dumpOtp(Print &out) {
    static uint8_t otp[kOtpBankSize];
    out.println("\n=== UC8253 OTP bank 0 ===");
    if (!readOtp(otp, sizeof(otp))) {
        out.printf("read failed: first bytes %02X %02X %02X %02X (expected A5 ...)\n", otp[0],
                   otp[1], otp[2], otp[3]);
        return;
    }

    out.println("hex:");
    for (size_t a = 0; a < sizeof(otp); a += 16) {
        bool blank = true;
        for (int i = 0; i < 16; i++) blank &= otp[a + i] == 0xFF;
        if (blank) continue;  // skip unprogrammed rows
        out.printf("%04X:", (unsigned)a);
        for (int i = 0; i < 16; i++) out.printf(" %02X", otp[a + i]);
        out.println();
    }

    out.printf("default settings (0x01..0x13):");
    for (int i = 1; i <= 0x13; i++) out.printf(" %02X", otp[i]);
    out.printf("\nchip id %02X%02X%02X, LUT version %02X%02X%02X\n", otp[0x14], otp[0x15],
               otp[0x16], otp[0x17], otp[0x18], otp[0x19]);

    out.print("temperature boundaries:");
    int ranges = 0;
    for (int i = 0; i < 16; i++) {
        out.printf(" %d", asTemp(otp[0x1A + i]));
        ranges++;
        if (otp[0x1A + i] == 0x7F) break;
    }
    out.println();

    // Each range (TR) is 0xE9 bytes. KW-mode layout: 9 setting bytes, then
    // LUTC, LUTWW, LUTKW, LUTWK, LUTKK, 6 groups x 7 bytes each.
    for (int tr = 0; tr <= 16; tr++) {
        const uint8_t *t = otp + 0x2A + tr * 0xE9;
        bool blank = true;
        for (int i = 0; i < 0xE9; i++) blank &= t[i] == 0xFF;
        if (blank) continue;
        out.printf("TR%-2d frame rate %u Hz, VG %u, VSH %u, VSL %u, VDHR %u, VCOM %u, opt %02X, "
                   "XON %02X%02X\n",
                   tr, frameRateHz(t[0]), t[1] & 0x0F, t[2] & 0x3F, t[3] & 0x3F, t[4] & 0x3F,
                   t[5] & 0x7F, t[6], t[8], t[7]);
        const char *names[] = {"C", "WW", "KW", "WK", "KK"};
        uint32_t longest = 0;
        for (int l = 0; l < 5; l++) {
            const uint8_t *lut = t + 9 + l * 42;
            printLut(out, names[l], lut, 6);
            uint32_t f = lutFrames(lut, 6);
            longest = f > longest ? f : longest;
        }
        out.printf("    -> %lu frames = %lu ms at %u Hz\n", (unsigned long)longest,
                   (unsigned long)(longest * 1000 / frameRateHz(t[0])), frameRateHz(t[0]));
    }
}

}  // namespace uc8253
