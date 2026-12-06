// E-paper panel interface: GDEQ031T10, 240x320, 1bpp, UC8253 controller.
//
// Everything above this file works on a plain framebuffer; everything that
// talks to the controller lives behind it.
#pragma once

#include <Arduino.h>

namespace epd {

constexpr uint16_t kWidth = 240;
constexpr uint16_t kHeight = 320;
constexpr uint16_t kStride = kWidth / 8;  // bytes per row
constexpr size_t kFrameBytes = kStride * kHeight;

// Framebuffer format: row-major, MSB = leftmost pixel, bit 1 = white, 0 = black.
// This is the native format of Adafruit GFXcanvas1 with color 1 = white.
constexpr uint16_t kWhite = 1;
constexpr uint16_t kBlack = 0;

// How a fast frame decides which waveform each pixel gets.
enum class Mode : uint8_t {
    // Only the new frame is sent. Every pixel is driven toward its new colour,
    // changed or not. One transfer per frame; static pixels get darker/whiter
    // with every frame they stay put.
    Direct,
    // Old and new frames are sent. Changed pixels get the drive waveform,
    // unchanged pixels get `holdFrames` of reinforcement (0 = left alone).
    Diff,
    // Default. Each pixel that changes is driven on every frame until it has
    // had `settleFrames` frames of drive, then left alone. Moving content is
    // faint, anything that stops moving reaches full contrast within
    // settleFrames x drive time, and ghosts clear themselves the same way.
    // Uses Diff mode's LUTs; the "old" plane sent to the controller is
    // synthesised per pixel (old != new -> drive, old == new -> 0 V).
    Active,
};

// Which controller RAM Direct mode writes the frame to. The datasheet says
// NEW (DTM2) for DDX=11; the others exist to check that on real hardware.
enum class DirectRam : uint8_t { New, Old, Both };

// Fast-refresh tuning. All of it can be changed at runtime with setConfig().
struct Config {
    uint32_t spiHz = 20000000;  // datasheet min write cycle is 170 ns (~6 MHz); above is overclock
    uint16_t frameRateHz = 200;  // controller frame rate, 5..200 Hz (rounded to a supported step)
    uint8_t driveFrames = 30;    // drive frames per refresh, 1..252 (5 ms each at 200 Hz)
    uint8_t holdFrames = 0;      // Diff mode: frames of reinforcement on unchanged pixels, 0..252
    // Active mode: refreshes a pixel keeps being driven after it changes.
    // With boost, 20 refreshes (100 ms of +/-30 V per direction) reach full
    // contrast; without boost about 60 (600 ms at +/-15 V) are needed.
    uint8_t settleFrames = 4;  // 4 x 150 ms = 600 ms, the factory drive length
    // Active mode rolling touch-up: each refresh, `touchRows` rows get
    // `touchFrames` refreshes of drive toward the colour they already have,
    // moving down the screen. Keeps settled content from slowly fading under
    // the boost's VCOM swings. 0 = off.
    uint8_t touchRows = 0;
    uint8_t touchFrames = 4;
    // Boost (both directions per refresh): every `reinforceEvery`-th refresh,
    // unchanged pixels get pushed toward their own colour (black in the black
    // half, white in the white half) instead of following VCOM. Counters the
    // small kicks each VCOM swing gives held pixels, which otherwise fade
    // settled content within seconds. 0 = off. Costs no time, but keeps a DC
    // drive on static pixels (e-paper makers warn this can wear the panel).
    uint8_t reinforceEvery = 0;
    // Active mode, hybrid finishing. When no pixel needs drive, no refresh is
    // sent at all (no VCOM swings, so still content does not fade). Instead,
    // if anything was refreshed since, one "finish" refresh drives every pixel
    // toward its own colour with `finishFrames` frames per direction at
    // +/-30 V (no pixel is pushed the other way, so nothing flashes). While
    // content keeps changing, a finish also runs every `finishEveryMs`.
    // finishFrames 0 = off.
    uint8_t finishFrames = 0;
    uint16_t finishEveryMs = 1500;
    Mode mode = Mode::Active;
    DirectRam directRam = DirectRam::New;
    // Soft reset + power on before every frame, as GxEPD2 does (~60 ms more).
    // For diagnosis: tells whether keeping the booster on affects the image.
    bool repower = false;
    // Line timing. The controller scans 500 lines per frame, so at 200 Hz a
    // line lasts 10 us. TCON sets the gate/source non-overlap guard times
    // (S2G<<4 | G2S, unit 4 x 650 ns per step from 4 units); the default 0x22
    // is 2 x 7.8 us = 15.6 us, longer than the whole line, so nothing is
    // driven above ~60 Hz. 0x00 is the minimum (2 x 2.6 us).
    uint8_t tcon = 0x00;
    // Source/VCOM power saving on polarity changes (VCOM_W<<4 | SD_W).
    // The panel's OTP default is 0x88; 0x00 turns it off.
    uint8_t pws = 0x00;
    // Booster soft start / drive strength (BTST, 3 bytes). Controller default
    // 17 17 17 = strength 3 of 8; 3F 3F 3F = strength 8 of 8. A stronger
    // booster may hold VSH/VSL up better at high frame rates.
    uint8_t btst[3] = {0x17, 0x17, 0x17};
    // VCOM DC level (VDCS register): -0.1 V - 0.1 V x value. The factory
    // tables use 0x0F (-1.6 V) at room temperature, 0x09 (-1.0 V) for the
    // fast full refresh and 0x00 (-0.1 V) for the hot partial table (TR7).
    uint8_t vcom = 0x00;
    // VCOM boost (Active/Diff): each refresh is split in two halves. In the
    // first VCOM sits at -15 V so pixels going black see +30 V; in the second
    // at +15 V so pixels going white see -30 V. Held pixels follow VCOM and
    // see 0 V. Uses the controller's VCOMH/VCOML levels, as the factory full
    // waveforms do. driveFrames is the total of both halves.
    bool boost = false;  // DISABLED: setConfig() always clears it (+/-30 V risks the panel)
    // Boost guard frames at each VCOM swing (start, middle, end). VCOM slews
    // slowly while sources switch at once, so during a swing unchanged pixels
    // briefly see a stray voltage; it grays the background, most at the top
    // (scanned first). In the guard frames each source switches early or late
    // so that the stray voltage pushes every pixel toward its own colour.
    // 0 = off (sources and VCOM switch together).
    uint8_t guardFrames = 1;
    // Level of unchanged white pixels during the middle guard (VCOM swinging
    // up): 0 = VSH, switch with VCOM (background grays), 1 = 0 V (half
    // correction), 2 = VSL (full: background white, but thin text fades).
    uint8_t guardLevel = 1;
    // With boost: drive only one direction per refresh, alternating (black,
    // then white, ...), so each pulse lasts the whole drive time instead of
    // half. The ink loses part of every separate pulse, so fewer, longer
    // pulses are darker for the same total drive.
    bool alternate = false;  // flickers visibly at 30 fps
    // Keep VCOM at its DC level between refreshes instead of floating
    // (PSR VCM_LUTZ = 0).
    bool vcomHold = false;
};

// Time spent in each stage of one frame, in microseconds.
struct FrameTiming {
    uint32_t prepUs;      // CPU work before sending (Active mode: drive plane)
    uint32_t preparedUs;  // same work, if done earlier with prepareFrame() (not in frame time)
    uint32_t transferUs;  // sending frame data to controller RAM
    uint32_t refreshUs;   // display refresh command until the controller is idle
    uint32_t syncUs;      // bookkeeping after the refresh
    uint32_t drivenPixels;  // pixels that got a drive waveform this frame
    bool skipped;           // nothing to drive: no refresh was sent
    bool finished;          // a finish refresh ran as part of this frame
};

// SPI must already be started (board::begin()).
void begin();

// Turns the panel's voltage generator off (the image stays). The next
// refresh turns it back on. Use before sleeping.
void powerOff();
// Same, once nothing has been refreshed for idleMs (saves power while the
// screen is static).
void powerOffIfIdle(uint32_t idleMs);

// Full refresh to white with the factory waveform: slow (~1 s), but removes
// ghosting and resets the panel to a known state.
void clear();

// Slower, more thorough clean: the factory full waveform chosen by the
// panel's own temperature sensor (~3 s at room temperature). Use it to get a
// repeatable starting point.
void deepClear();

// Active mode: every pixel gets another settle period of drive toward the
// colour it already has (no flash). Clears the faint trace fast refreshes
// leave where something was black.
void touchUpAll();

// One frame with the fast waveform, in two steps so the CPU can work while the panel
// refreshes: beginFrame() sends the data and starts the refresh, finishFrame()
// waits for it. `frame` must stay unchanged until finishFrame() returns.
void beginFrame(const uint8_t *frame, FrameTiming &t);
void finishFrame(FrameTiming &t);

// Optional, Active mode: do the next frame's CPU work (building the drive
// plane) early, typically between beginFrame() and finishFrame() of the
// current one, so it overlaps the refresh. Call it at most once per frame,
// with the frame that is passed to the next beginFrame().
void prepareFrame(const uint8_t *frame);

// Reference path for diagnostics: one partial refresh with the factory OTP
// waveform (what GxEPD2 did, ~0.7 s). Leaves the fast mode set up afterwards.
void pushFrameFactory(const uint8_t *frame);

const Config &config();
void setConfig(const Config &cfg);

bool busy();  // a refresh is running

// Times refresh variants (partial windows, intervals) and prints them.
// Sends only the image already on screen, so nothing visibly changes.
void runTimingLab(Print &out);

// One line describing the active configuration, for reports.
String describe();

}  // namespace epd
