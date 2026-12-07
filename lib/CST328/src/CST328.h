// Minimal Hynitron CST328 driver.
// Protocol follows LilyGO's hyn_cst3xx.c (normal mode): read 7 bytes at
// register 0xD000, then (for >1 finger) the rest from 0xD007, then write 0xAB
// to 0xD000 to acknowledge the report. Registers are 16-bit, big-endian.
#pragma once

#include <Arduino.h>
#include <Wire.h>

struct CST328Point {
    uint8_t id;
    uint16_t x;
    uint16_t y;
    uint8_t pressure;
};

class CST328 {
public:
    static constexpr uint8_t kDefaultAddress = 0x1A;
    static constexpr uint8_t kMaxPoints = 5;

    // Wire must already be started. rstPin / intPin may be -1.
    bool begin(TwoWire &wire, int8_t rstPin, int8_t intPin, uint8_t address = kDefaultAddress);

    void reset();

    // Reads the current report. Returns the number of points written to `out`
    // (0 when nobody is touching or on a bus error).
    uint8_t read(CST328Point *out, uint8_t maxPoints = kMaxPoints);

private:
    bool readReg(uint16_t reg, uint8_t *buf, size_t len);
    bool writeReg(uint16_t reg, const uint8_t *buf, size_t len);

    TwoWire *_wire = nullptr;
    uint8_t _addr = kDefaultAddress;
    int8_t _rst = -1;
};
