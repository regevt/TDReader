// UC8253 driver for the GDEQ031T10 panel, built for speed.
//
// Compared with the stock GxEPD2 path (690 ms/frame) it:
//   - powers the booster on once and keeps it on, instead of a soft reset and
//     power-on before every frame;
//   - loads its own waveform (LUT) into the controller registers instead of
//     the factory OTP one, so drive length and frame rate are ours to choose;
//   - sends each frame once (Direct mode) with bulk SPI writes.
//
// Waveform facts this is based on (read from this panel's OTP, see `otp`):
//   factory fast partial = TR7: +15 V (to black) or -15 V (to white) for
//   20 frames at 50 Hz, then 10 idle frames. VSH/VSL are already at the
//   maximum 15 V, so only timing can be shortened.
#include "epd.h"

#include <SPI.h>

#include "tdeck_pins.h"

namespace epd {

namespace {

// UC8253 commands used here.
enum : uint8_t {
    PSR = 0x00,    // panel setting
    PON = 0x04,    // power on
    BTST = 0x06,   // booster soft start / strength
    DTM1 = 0x10,   // KW mode: OLD frame
    DRF = 0x12,    // display refresh
    DTM2 = 0x13,   // KW mode: NEW frame
    LUTC = 0x20,   // VCOM LUT
    LUTWW = 0x21,  // white -> white
    LUTKW = 0x22,  // black -> white
    LUTWK = 0x23,  // white -> black
    LUTKK = 0x24,  // black -> black
    PLL = 0x30,    // frame rate
    CDI = 0x50,    // VCOM/data interval, border, data polarity
    TCON = 0x60,   // gate/source non-overlap
    PWS = 0xE3,    // power saving
    VDCS = 0x82,   // VCOM DC level
    PTL = 0x90,    // partial window
    PTIN = 0x91,   // partial in
    PTOUT = 0x92,  // partial out
    CCSET = 0xE0,  // cascade setting (TSFIX)
    TSSET = 0xE5,  // force temperature
};

// LUT levels (bits 7:6 of each phase byte).
constexpr uint8_t kLevel0V = 0x00;
constexpr uint8_t kLevelVSH = 0x40;  // +15 V: pushes pixels to black
constexpr uint8_t kLevelVSL = 0x80;  // -15 V: pushes pixels to white

// PSR byte 1, as GxEPD2 uses it (RES from OTP/TRES, KW mode, scan up,
// shift right, booster on, no reset) plus REG for register LUTs.
constexpr uint8_t kPsrOtp = 0x1F;
constexpr uint8_t kPsrReg = 0x3F;
constexpr uint8_t kPsr2 = 0x0D;  // TS_AUTO, TIEG, VCOM floating after refresh

// CDI: VBD=11 (border floating), CDI=0111 (default interval).
//   DDX=01: KW mode with NEW/OLD, bit 1 = white       (Diff)
//   DDX=11: KW mode, NEW only: 0 -> LUTWK, 1 -> LUTKW  (Direct)
constexpr uint8_t kCdiDiff = 0xD7;
constexpr uint8_t kCdiDirect = 0xF7;
constexpr uint8_t kCdiFull = 0x97;  // full refresh: border driven, as GxEPD2

Config cfg;
bool poweredOn = false;
uint8_t prevFrame[kFrameBytes];  // last frame sent: the panel's target state

// Active mode state.
constexpr size_t kPixels = (size_t)kWidth * kHeight;
uint8_t age[kPixels];               // refreshes each pixel has been driven since it changed
uint8_t byteBusy[kFrameBytes];      // 1 if any pixel of the byte still needs drive
uint8_t drivePlane[kFrameBytes];    // synthesised "old" plane sent to DTM1

// ---------------------------------------------------------------- bus

inline void select() { digitalWrite(PIN_EPD_CS, LOW); }
inline void deselect() { digitalWrite(PIN_EPD_CS, HIGH); }

void command(uint8_t cmd, const uint8_t *data = nullptr, size_t len = 0) {
    SPI.beginTransaction(SPISettings(cfg.spiHz, MSBFIRST, SPI_MODE0));
    select();
    digitalWrite(PIN_EPD_DC, LOW);
    SPI.write(cmd);
    if (len) {
        digitalWrite(PIN_EPD_DC, HIGH);
        SPI.writeBytes(data, len);
    }
    deselect();
    SPI.endTransaction();
}

void command1(uint8_t cmd, uint8_t value) { command(cmd, &value, 1); }

void command2(uint8_t cmd, uint8_t a, uint8_t b) {
    uint8_t d[2] = {a, b};
    command(cmd, d, 2);
}

// BUSY_N is low while the controller works.
bool waitIdle(uint32_t timeoutMs) {
    uint32_t start = millis();
    while (digitalRead(PIN_EPD_BUSY) == LOW) {
        if (millis() - start > timeoutMs) {
            Serial.println("epd: busy timeout");
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- setup

uint8_t frameRateCode(uint16_t hz) {
    // FRS: 0..23 -> 5..120 Hz in 5 Hz steps, 24..31 -> 130..200 Hz in 10 Hz steps.
    if (hz <= 120) return hz < 5 ? 0 : (hz / 5) - 1;
    uint16_t code = 24 + (hz - 130 + 5) / 10;
    return code > 31 ? 31 : code;
}

uint16_t frameRateFromCode(uint8_t code) { return code < 24 ? 5 * (code + 1) : 130 + 10 * (code - 24); }

// One LUT group at a single `level` for `frames` frames, run once. A phase
// holds at most 63 frames, so longer drives fill the group's four phases
// (up to 252). Groups 2..6 empty. KW-mode LUT registers hold 6 groups of 7
// bytes; LUTC/KW/WK/KK are defined as 8-group (56-byte) commands, so the
// tail is padded with zeros.
void writeLut(uint8_t reg, uint8_t level, uint8_t frames) {
    uint8_t lut[56] = {0};
    if (frames) {
        lut[0] = 1;  // group repeat: run once
        uint8_t left = frames;
        for (int phase = 1; phase <= 4 && left; phase++) {
            uint8_t f = left > 63 ? 63 : left;
            lut[phase] = level | f;  // bytes 1,2 = state 1; 3,4 = state 2
            left -= f;
        }
        lut[5] = 1;  // state 1 repeat: once
        lut[6] = 1;  // state 2 repeat: once
    }
    command(reg, lut, reg == LUTWW ? 42 : 56);
}

// One LUT group with two phases of `frames` each: levelA then levelB.
void writeLut2(uint8_t reg, uint8_t levelA, uint8_t levelB, uint8_t frames) {
    uint8_t lut[56] = {0};
    if (frames > 63) frames = 63;
    if (frames) {
        lut[0] = 1;
        lut[1] = levelA | frames;
        lut[2] = levelB | frames;
        lut[5] = 1;
        lut[6] = 1;
    }
    command(reg, lut, reg == LUTWW ? 42 : 56);
}

// LUTC levels.
constexpr uint8_t kVcomDc = 0x00;
constexpr uint8_t kVcomHigh = 0x40;  // VSH + VCOM_DC
constexpr uint8_t kVcomLow = 0x80;   // VSL - VCOM_DC

// Alternating boost: this refresh drives only one direction at +/-30 V.
// Toward black: VCOM at VSL, pixels going black get VSH (+30 V), all others
// follow VCOM (0 V). Toward white: the mirror image.
bool altBlack = true;  // direction of the next refresh

void writeAlternateLuts() {
    const uint8_t f = cfg.driveFrames;
    const uint8_t vcom = altBlack ? kVcomLow : kVcomHigh;
    const uint8_t follow = altBlack ? kLevelVSL : kLevelVSH;
    writeLut(LUTC, vcom, f);
    writeLut(LUTWK, altBlack ? kLevelVSH : follow, f);
    writeLut(LUTKW, altBlack ? follow : kLevelVSL, f);
    writeLut(LUTKK, follow, f);
    writeLut(LUTWW, follow, f);
}

// Boost hold LUTs. Unchanged pixels normally follow VCOM (VSL then VSH:
// 0 V across the pixel). On reinforcing refreshes black pixels stay at VSH
// (+30 V in the black half) and white ones at VSL (-30 V in the white half).
uint32_t refreshCount = 0;
bool reinforcing = false;

void writeHoldLuts(uint8_t half) {
    reinforcing = cfg.reinforceEvery && refreshCount % cfg.reinforceEvery == 0;
    writeLut2(LUTKK, reinforcing ? kLevelVSH : kLevelVSL, kLevelVSH, half);
    writeLut2(LUTWW, kLevelVSL, reinforcing ? kLevelVSL : kLevelVSH, half);
}

// LUT from a list of phases (level | frames each), up to 24 phases: groups of
// four phases, each group and state run once.
void writeLutPhases(uint8_t reg, const uint8_t *ph, int n) {
    uint8_t lut[56] = {0};
    for (int i = 0; i < n && i < 24; i++) {
        const int g = i / 4;
        lut[g * 7] = 1;
        lut[g * 7 + 1 + i % 4] = ph[i];
        lut[g * 7 + 5] = 1;
        lut[g * 7 + 6] = 1;
    }
    command(reg, lut, reg == LUTWW ? 42 : 56);
}

// Boost with guard frames: start guard, black half, middle guard, white
// half. In each guard VCOM moves; sources of pixels that want
// white (KW, WW) are chosen so that pixel = source - VCOM stays <= 0 while
// VCOM slews. Pixels that want black switch together with VCOM.
void writeGuardedBoost(uint8_t h, uint8_t g) {
    if (h > 63) h = 63;
    if (g > 63) g = 63;
    const uint8_t c[5] = {(uint8_t)(kVcomLow | g), (uint8_t)(kVcomLow | h), (uint8_t)(kVcomHigh | g),
                          (uint8_t)(kVcomHigh | h), (uint8_t)(kVcomDc | g)};
    // VCOM 0 -> -15: black-wanting stays at 0 V (lags), white-wanting goes to VSL.
    // VCOM -15 -> +15: black-wanting goes to VSH (leads), white-wanting stays VSL.
    // VCOM +15 -> 0: black-wanting stays VSH, white-wanting goes to 0 V.
    // Black-wanting pixels switch together with VCOM (no guard): with the
    // guard they faded on hardware; without it they stay dark.
    const uint8_t wk[5] = {(uint8_t)(kLevelVSH | g), (uint8_t)(kLevelVSH | h), (uint8_t)(kLevelVSH | g),
                           (uint8_t)(kLevelVSH | h), (uint8_t)(kLevel0V | g)};
    const uint8_t kk[5] = {(uint8_t)(kLevelVSL | g), (uint8_t)(kLevelVSL | h), (uint8_t)(kLevelVSH | g),
                           (uint8_t)(kLevelVSH | h), (uint8_t)(kLevel0V | g)};
    // White-wanting pixels get the guard (without it the background grays).
    const uint8_t kw[5] = {(uint8_t)(kLevelVSL | g), (uint8_t)(kLevelVSL | h), (uint8_t)(kLevelVSL | g),
                           (uint8_t)(kLevelVSL | h), (uint8_t)(kLevel0V | g)};
    const uint8_t wwMid = cfg.guardLevel == 0 ? kLevelVSH : cfg.guardLevel == 1 ? kLevel0V : kLevelVSL;
    const uint8_t ww[5] = {(uint8_t)(kLevelVSL | g), (uint8_t)(kLevelVSL | h), (uint8_t)(wwMid | g),
                           (uint8_t)(kLevelVSH | h), (uint8_t)(kLevel0V | g)};
    // No end guard: driving VCOM back to DC with the sources at 0 V faded
    // black pixels on hardware. After the last phase VCOM floats back slowly
    // (PSR VCM_LUTZ), as in the plain boost, which kept text dark.
    writeLutPhases(LUTC, c, 4);
    writeLutPhases(LUTWK, wk, 4);
    writeLutPhases(LUTKK, kk, 4);
    writeLutPhases(LUTKW, kw, 4);
    writeLutPhases(LUTWW, ww, 4);
}

// Puts the controller into our fast mode: register LUTs + our frame rate.
// Needed after begin() and after every clear(), because an OTP refresh copies
// the factory LUT and frame rate into the same registers.
void applyFastMode() {
    command2(PSR, kPsrReg, cfg.vcomHold ? (kPsr2 & ~0x01) : kPsr2);
    command1(CDI, cfg.mode == Mode::Direct ? kCdiDirect : kCdiDiff);  // Active uses Diff's mapping
    command1(PLL, frameRateCode(cfg.frameRateHz));
    command1(TCON, cfg.tcon);
    command1(PWS, cfg.pws);
    command(BTST, cfg.btst, 3);
    command1(VDCS, cfg.vcom & 0x7F);

    if (cfg.boost && cfg.alternate && cfg.mode != Mode::Direct) {
        writeAlternateLuts();
        return;
    }
    if (cfg.boost && cfg.mode != Mode::Direct && cfg.guardFrames && !cfg.reinforceEvery) {
        writeGuardedBoost(cfg.driveFrames / 2 ? cfg.driveFrames / 2 : 1, cfg.guardFrames);
        return;
    }
    if (cfg.boost && cfg.mode != Mode::Direct) {
        const uint8_t half = cfg.driveFrames / 2 ? cfg.driveFrames / 2 : 1;
        writeLut2(LUTC, kVcomLow, kVcomHigh, half);
        writeLut2(LUTWK, kLevelVSH, kLevelVSH, half);  // +30 V, then 0 V
        writeLut2(LUTKW, kLevelVSL, kLevelVSL, half);  // 0 V, then -30 V
        writeHoldLuts(half);
        return;
    }
    const uint8_t hold = cfg.mode == Mode::Diff ? cfg.holdFrames : 0;  // Active: settled = 0 V
    // Every register gets the full length, written out (0 V = explicit 0 V
    // frames), as the factory tables do.
    writeLut(LUTC, kVcomDc, cfg.driveFrames);  // VCOM stays at VCOM_DC
    writeLut(LUTWK, kLevelVSH, cfg.driveFrames);
    writeLut(LUTKW, kLevelVSL, cfg.driveFrames);
    writeLut(LUTKK, hold ? kLevelVSH : kLevel0V, hold ? hold : cfg.driveFrames);
    writeLut(LUTWW, hold ? kLevelVSL : kLevel0V, hold ? hold : cfg.driveFrames);
}

// Hybrid finishing (see Config::finishFrames).
void writePlanes(const uint8_t *oldPlane, const uint8_t *newPlane);
void refresh();
uint8_t finishPlane[kFrameBytes];
bool finishPending = false;  // refreshed since the last finish
uint32_t lastFinishMs = 0;

void runFinish() {
    const uint8_t h = cfg.finishFrames;
    writeLut2(LUTC, kVcomLow, kVcomHigh, h);
    writeLut2(LUTWK, kLevelVSH, kLevelVSH, h);  // black pixels: +30 V, then 0 V
    writeLut2(LUTKW, kLevelVSL, kLevelVSL, h);  // white pixels: 0 V, then -30 V
    writeLut2(LUTKK, kLevelVSL, kLevelVSH, h);  // unused here (every pixel is driven)
    writeLut2(LUTWW, kLevelVSL, kLevelVSH, h);
    for (size_t i = 0; i < kFrameBytes; i++) finishPlane[i] = ~prevFrame[i];  // old = opposite: drive all
    writePlanes(finishPlane, prevFrame);
    refresh();
    delay(1);
    waitIdle(2000);
    applyFastMode();
    finishPending = false;
    lastFinishMs = millis();
}

void powerOn() {
    if (poweredOn) return;
    command(PON);
    waitIdle(500);
    poweredOn = true;
}

void writeFrame(uint8_t reg, const uint8_t *frame) { command(reg, frame, kFrameBytes); }

// The controller swaps its OLD and NEW frame memories after every refresh,
// but DTM1/DTM2 keep writing the same physical memory (not in the datasheet;
// found on hardware: without this, every second frame is driven backwards).
// So which command reaches the OLD slot alternates. A soft reset starts with
// DTM1 = OLD.
bool ramSwapped = false;

void writePlanes(const uint8_t *oldPlane, const uint8_t *newPlane) {
    writeFrame(ramSwapped ? DTM2 : DTM1, oldPlane);
    writeFrame(ramSwapped ? DTM1 : DTM2, newPlane);
}

// Display refresh; every DRF swaps the controller's OLD/NEW memories.
uint32_t lastRefreshMs = 0;

void refresh() {
    powerOn();  // the booster may have been turned off while idle
    command(DRF);
    lastRefreshMs = millis();
    ramSwapped = !ramSwapped;
}

// Marks every pixel as settled (after a clear, the panel is fully driven).
void settleAll() {
    finishPending = false;
    memset(age, 255, sizeof(age));
    memset(byteBusy, 0, sizeof(byteBusy));
}

// Active mode: decide per pixel whether it gets drive this refresh and build
// the plane for DTM1. In Diff mapping a pixel's LUT is picked by (new, old):
// old = ~new selects W->K / K->W (drive), old = new selects K->K / W->W (0 V).
uint16_t touchRow = 0;  // next row of the rolling touch-up

uint32_t buildDrivePlane(const uint8_t *frame) {
    const uint8_t limit = cfg.settleFrames;
    uint32_t driven = 0;

    // Rolling touch-up: settled pixels in the next few rows get a few more
    // refreshes of drive toward their current colour.
    if (cfg.touchRows && cfg.touchFrames) {
        const uint8_t touch = cfg.touchFrames < limit ? cfg.touchFrames : limit;
        const uint8_t from = limit - touch;
        for (uint8_t r = 0; r < cfg.touchRows; r++) {
            const size_t row = touchRow;
            touchRow = (touchRow + 1) % kHeight;
            for (size_t i = row * kStride; i < (row + 1) * kStride; i++) {
                uint8_t *a = &age[i * 8];
                for (int b = 0; b < 8; b++)
                    if (a[b] > from) a[b] = from;
                byteBusy[i] = 1;
            }
        }
    }
    for (size_t i = 0; i < kFrameBytes; i++) {
        const uint8_t n = frame[i];
        const uint8_t changed = n ^ prevFrame[i];
        if (!changed && !byteBusy[i]) {
            drivePlane[i] = n;  // all eight pixels settled and unchanged
            continue;
        }
        uint8_t *a = &age[i * 8];
        uint8_t drive = 0;
        bool busy = false;
        for (int b = 0; b < 8; b++) {
            const uint8_t mask = 0x80 >> b;
            if (changed & mask) a[b] = 0;
            if (a[b] < limit) {
                a[b]++;
                drive |= mask;
                busy |= a[b] < limit;
            }
        }
        byteBusy[i] = busy;
        drivePlane[i] = n ^ drive;
        driven += __builtin_popcount(drive);
    }
    return driven;
}

// No reset line on this board: soft reset via PSR RST_N=0. Registers go back
// to defaults (TRES 240x320 comes from the OTP default settings) and the
// booster turns off.
void softReset() {
    command2(PSR, 0x1E, kPsr2);
    delay(2);
    waitIdle(100);
    poweredOn = false;
    ramSwapped = false;
}

}  // namespace

// ---------------------------------------------------------------- public

void begin() {
    pinMode(PIN_EPD_CS, OUTPUT);
    pinMode(PIN_EPD_DC, OUTPUT);
    pinMode(PIN_EPD_BUSY, INPUT);
    deselect();

    softReset();
    applyFastMode();
    powerOn();
    memset(prevFrame, 0xFF, sizeof(prevFrame));
    settleAll();
}

void powerOff() {
    if (!poweredOn) return;
    command(0x02);  // POF
    waitIdle(500);
    poweredOn = false;
}

void powerOffIfIdle(uint32_t idleMs) {
    if (!poweredOn || busy() || millis() - lastRefreshMs < idleMs) return;
    powerOff();
}

void clear() {
    // Factory full waveform. Same trick as GxEPD2: force 90 C so the
    // controller picks TR5 (~1 s) instead of the room-temperature table (~11 s).
    command2(PSR, kPsrOtp, kPsr2);
    command1(CCSET, 0x02);  // TSFIX: use the forced temperature
    command1(TSSET, 90);
    command1(CDI, kCdiFull);
    memset(prevFrame, 0xFF, sizeof(prevFrame));
    settleAll();
    writeFrame(DTM1, prevFrame);
    writeFrame(DTM2, prevFrame);
    powerOn();
    refresh();
    delay(1);
    waitIdle(5000);
    applyFastMode();
}

namespace {
uint32_t refreshStart = 0;
const uint8_t *prepared = nullptr;  // frame whose drive plane is already built
uint32_t preparedDriven = 0;
uint32_t preparedUs = 0;
}  // namespace

void prepareFrame(const uint8_t *frame) {
    prepared = nullptr;
    if (cfg.mode != Mode::Active) return;
    uint32_t t0 = micros();
    preparedDriven = buildDrivePlane(frame);
    preparedUs = micros() - t0;
    prepared = frame;
}

void touchUpAll() {
    if (cfg.mode != Mode::Active) return;
    memset(age, 0, sizeof(age));
    memset(byteBusy, 1, sizeof(byteBusy));
    prepared = nullptr;  // its drive plane is out of date
}

void beginFrame(const uint8_t *frame, FrameTiming &t) {
    t.drivenPixels = kPixels;
    t.prepUs = 0;
    t.preparedUs = 0;
    uint32_t t0 = micros();
    if (cfg.mode == Mode::Active) {
        if (prepared == frame) {
            t.drivenPixels = preparedDriven;
            t.preparedUs = preparedUs;
        } else {
            t.drivenPixels = buildDrivePlane(frame);
        }
    }
    prepared = nullptr;
    uint32_t t1 = micros();
    t.prepUs = t1 - t0;
    t0 = t1;
    t.skipped = false;
    t.finished = false;
    if (cfg.mode == Mode::Diff && memcmp(frame, prevFrame, kFrameBytes) == 0) t.drivenPixels = 0;
    if (cfg.mode != Mode::Direct && t.drivenPixels == 0) {
        // Nothing to drive: send nothing, but finish what was shown if needed.
        t.skipped = true;
        t.transferUs = 0;
        refreshStart = micros();
        if (cfg.finishFrames && finishPending) {
            runFinish();
            t.finished = true;
        }
        return;
    }
    if (cfg.repower) {
        softReset();
        applyFastMode();
        powerOn();
    }
    if (cfg.boost && cfg.alternate && cfg.mode != Mode::Direct) {
        writeAlternateLuts();
        altBlack = !altBlack;
    } else if (cfg.boost && cfg.mode != Mode::Direct && cfg.reinforceEvery > 1) {
        // Switch the hold LUTs only when this refresh differs from the last.
        const bool want = refreshCount % cfg.reinforceEvery == 0;
        if (want != reinforcing) writeHoldLuts(cfg.driveFrames / 2 ? cfg.driveFrames / 2 : 1);
    }
    refreshCount++;
    if (cfg.mode == Mode::Active) {
        writePlanes(drivePlane, frame);
    } else if (cfg.mode == Mode::Diff) {
        writePlanes(prevFrame, frame);
    } else {
        if (cfg.directRam != DirectRam::Old) writeFrame(ramSwapped ? DTM1 : DTM2, frame);
        if (cfg.directRam != DirectRam::New) writeFrame(ramSwapped ? DTM2 : DTM1, frame);
    }
    powerOn();  // no-op unless powerOff() was called
    refreshStart = micros();
    t.transferUs = refreshStart - t0;
    refresh();
    finishPending = true;
    // The controller has its own copy now, so the next frame can be prepared
    // against this one while the refresh runs.
    memcpy(prevFrame, frame, kFrameBytes);
}

void finishFrame(FrameTiming &t) {
    waitIdle(2000);
    if (cfg.mode == Mode::Active && cfg.finishFrames && finishPending && !t.skipped &&
        millis() - lastFinishMs >= cfg.finishEveryMs) {
        runFinish();  // content keeps changing: undo any fading now and then
        t.finished = true;
    }
    uint32_t t2 = micros();
    t.refreshUs = t2 - refreshStart;
    t.syncUs = micros() - t2;
}

void deepClear() {
    // Factory full waveform at the panel's real temperature (TSFIX off, so
    // the internal sensor picks the table; ~3 s at room temperature).
    command2(PSR, kPsrOtp, kPsr2);
    command1(CCSET, 0x00);
    command1(CDI, kCdiFull);
    memset(prevFrame, 0xFF, sizeof(prevFrame));
    settleAll();
    writeFrame(DTM1, prevFrame);
    writeFrame(DTM2, prevFrame);
    powerOn();
    refresh();
    delay(1);
    waitIdle(15000);
    applyFastMode();
}

void pushFrameFactory(const uint8_t *frame) {
    // TR7 via forced 121 C, OLD = what the panel shows, NEW = frame.
    if (cfg.repower) softReset();
    command2(PSR, kPsrOtp, kPsr2);
    command1(CCSET, 0x02);
    command1(TSSET, 121);
    command1(CDI, kCdiDiff);
    writePlanes(prevFrame, frame);
    powerOn();
    refresh();
    delay(1);
    waitIdle(3000);
    memcpy(prevFrame, frame, kFrameBytes);
    settleAll();  // the factory waveform drives every pixel fully
    applyFastMode();
}

const Config &config() { return cfg; }

void setConfig(const Config &next) {
    cfg = next;
    // Factory voltage only (+/-15 V across the ink): everything that swings
    // VCOM to put +/-30 V across pixels is disabled for good, to avoid any
    // risk to the panel. The code paths stay for reference.
    cfg.boost = false;
    cfg.alternate = false;
    cfg.reinforceEvery = 0;
    cfg.finishFrames = 0;
    cfg.frameRateHz = frameRateFromCode(frameRateCode(cfg.frameRateHz));
    if (cfg.driveFrames < 1) cfg.driveFrames = 1;
    if (cfg.driveFrames > 252) cfg.driveFrames = 252;
    if (cfg.settleFrames < 1) cfg.settleFrames = 1;
    if (cfg.settleFrames == 255) cfg.settleFrames = 254;  // 255 marks "settled"
    if (cfg.mode != Mode::Active) settleAll();  // re-entering Active starts clean
    if (cfg.holdFrames > 252) cfg.holdFrames = 252;
    applyFastMode();
}

String describe() {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "uc8253 v1: mode %s%s, %u Hz, drive %u fr (%.1f ms), hold %u fr, SPI %lu MHz%s",
             cfg.mode == Mode::Direct ? "direct" : cfg.mode == Mode::Diff ? "diff" : "active",
             cfg.mode != Mode::Direct          ? ""
             : cfg.directRam == DirectRam::New ? " (ram new)"
             : cfg.directRam == DirectRam::Old ? " (ram old)"
                                               : " (ram both)",
             cfg.frameRateHz, cfg.driveFrames,
             cfg.driveFrames * 1000.0f / cfg.frameRateHz, cfg.holdFrames,
             (unsigned long)(cfg.spiHz / 1000000), cfg.repower ? ", repower" : "");
    snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf),
             ", tcon %02X, pws %02X, btst %02X%02X%02X, vcom -%.1f V", cfg.tcon, cfg.pws, cfg.btst[0],
             cfg.btst[1], cfg.btst[2], 0.1f * ((cfg.vcom & 0x7F) + 1));
    if (cfg.boost) strncat(buf, cfg.alternate ? ", VCOM boost alternating" : ", VCOM boost", sizeof(buf) - strlen(buf) - 1);
    if (cfg.vcomHold) strncat(buf, ", VCOM held", sizeof(buf) - strlen(buf) - 1);
    if (cfg.mode == Mode::Active) {
        snprintf(buf + strlen(buf), sizeof(buf) - strlen(buf), ", settle %u fr (%.0f ms)",
                 cfg.settleFrames, cfg.settleFrames * cfg.driveFrames * 1000.0f / cfg.frameRateHz);
    }
    return String(buf);
}

bool busy() { return digitalRead(PIN_EPD_BUSY) == LOW; }


// ---------------------------------------------------------------- timing lab

namespace {

// Times DRF -> idle for the current controller state, averaged over `n`.
float timeRefreshMs(int n = 4) {
    uint32_t total = 0;
    for (int i = 0; i < n; i++) {
        uint32_t t0 = micros();
        refresh();
        waitIdle(2000);
        total += micros() - t0;
    }
    return total / 1000.0f / n;
}

// Both planes = what the panel already shows, so nothing visibly changes.
void writeUnchanged() {
    writeFrame(DTM1, prevFrame);
    writeFrame(DTM2, prevFrame);
}

void setWindow(uint16_t y0, uint16_t y1, bool scanInsideOnly) {
    uint8_t d[7] = {0x00, (uint8_t)(kWidth - 1) | 0x07,      (uint8_t)(y0 >> 8), (uint8_t)y0,
                    (uint8_t)(y1 >> 8), (uint8_t)y1, (uint8_t)(scanInsideOnly ? 0x00 : 0x01)};
    command(PTL, d, sizeof(d));
}

float timeWindow(uint16_t y0, uint16_t y1, bool scanInsideOnly) {
    command(PTIN);
    setWindow(y0, y1, scanInsideOnly);
    size_t bytes = (size_t)(y1 - y0 + 1) * kStride;
    command(DTM1, prevFrame + y0 * kStride, bytes);
    command(DTM2, prevFrame + y0 * kStride, bytes);
    float ms = timeRefreshMs();
    command(PTOUT);
    return ms;
}

}  // namespace

void runTimingLab(Print &out) {
    const Config saved = cfg;
    out.println("\n=== Timing lab (nothing should change on screen) ===");
    out.println(describe());

    writeUnchanged();
    float base = timeRefreshMs();
    out.printf("  baseline, full screen                    %6.2f ms\n", base);

    out.printf("  window rows 0-39,  scan all rows         %6.2f ms\n", timeWindow(0, 39, false));
    out.printf("  window rows 0-39,  scan inside only      %6.2f ms\n", timeWindow(0, 39, true));
    out.printf("  window rows 0-159, scan inside only      %6.2f ms\n", timeWindow(0, 159, true));
    out.printf("  window rows 0-319, scan inside only      %6.2f ms\n", timeWindow(0, 319, true));

    writeUnchanged();
    command1(CDI, (cfg.mode == Mode::Direct ? kCdiDirect : kCdiDiff) | 0x0F);
    out.printf("  VCOM/data interval 2 hsync (CDI=xF)      %6.2f ms\n", timeRefreshMs());
    applyFastMode();

    command2(PSR, kPsrReg, 0x09);  // TS_AUTO off
    out.printf("  temperature auto-sense off               %6.2f ms\n", timeRefreshMs());
    applyFastMode();

    for (uint8_t f : {1, 2, 4, 8}) {
        Config c = saved;
        c.driveFrames = f;
        setConfig(c);
        writeUnchanged();
        float full = timeRefreshMs();
        float win = timeWindow(0, 39, true);
        out.printf("  drive %u fr: full %6.2f ms, 40-row window (inside only) %6.2f ms\n", f, full, win);
    }
    setConfig(saved);
    out.println("=== Timing lab done ===");
}

}  // namespace epd
