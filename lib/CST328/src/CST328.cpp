#include "CST328.h"

bool CST328::begin(TwoWire &wire, int8_t rstPin, int8_t intPin, uint8_t address) {
    _wire = &wire;
    _addr = address;
    _rst = rstPin;
    _int = intPin;

    if (_int >= 0) pinMode(_int, INPUT_PULLUP);
    reset();

    _wire->beginTransmission(_addr);
    if (_wire->endTransmission() != 0) return false;

    // 0xD109: enter normal reporting mode (as in hyn_cst3xx.c set_workmode).
    return writeReg(0xD109, nullptr, 0);
}

void CST328::reset() {
    if (_rst < 0) return;
    pinMode(_rst, OUTPUT);
    digitalWrite(_rst, LOW);
    delay(10);
    digitalWrite(_rst, HIGH);
    delay(80);  // controller boot time
}

bool CST328::interruptPending() const {
    return _int < 0 || digitalRead(_int) == LOW;
}

void CST328::setTransform(bool swapXY, bool mirrorX, bool mirrorY, uint16_t width, uint16_t height) {
    _swap = swapXY;
    _mirrorX = mirrorX;
    _mirrorY = mirrorY;
    _w = width;
    _h = height;
}

uint8_t CST328::read(CST328Point *out, uint8_t maxPoints) {
    // Point record i lives at buf[i*5 .. i*5+4]; byte 5 = finger count,
    // byte 6 = 0xAB sync. Extra fingers start at register 0xD007, i.e. buf[5].
    uint8_t buf[5 * kMaxPoints + 2] = {0};
    if (!readReg(0xD000, buf, 7)) return 0;

    uint8_t count = 0;
    if (buf[6] == 0xAB && buf[0] != 0xAB && !(buf[5] & 0x80)) {
        count = buf[5] & 0x7F;
        if (count > kMaxPoints) count = kMaxPoints;
        if (count > 1 && !readReg(0xD007, &buf[5], (count - 1) * 5 + 1)) count = 0;
    }

    uint8_t n = 0;
    for (uint8_t i = 0; i < count && n < maxPoints; i++) {
        const uint8_t *p = &buf[i * 5];
        if ((p[0] & 0x0F) != 0x06) continue;  // 0x06 = finger down
        uint16_t x = ((uint16_t)p[1] << 4) | (p[3] >> 4);
        uint16_t y = ((uint16_t)p[2] << 4) | (p[3] & 0x0F);
        if (_swap) { uint16_t t = x; x = y; y = t; }
        if (_mirrorX) x = _w - 1 - x;
        if (_mirrorY) y = _h - 1 - y;
        out[n++] = {(uint8_t)(p[0] >> 4), x, y, p[4]};
    }

    // Acknowledge the report so the controller releases INT.
    const uint8_t ack = 0xAB;
    writeReg(0xD000, &ack, 1);
    return n;
}

bool CST328::readReg(uint16_t reg, uint8_t *buf, size_t len) {
    _wire->beginTransmission(_addr);
    _wire->write(reg >> 8);
    _wire->write(reg & 0xFF);
    if (_wire->endTransmission(false) != 0) return false;
    if (_wire->requestFrom(_addr, (uint8_t)len) != len) return false;
    for (size_t i = 0; i < len; i++) buf[i] = _wire->read();
    return true;
}

bool CST328::writeReg(uint16_t reg, const uint8_t *buf, size_t len) {
    _wire->beginTransmission(_addr);
    _wire->write(reg >> 8);
    _wire->write(reg & 0xFF);
    for (size_t i = 0; i < len; i++) _wire->write(buf[i]);
    return _wire->endTransmission() == 0;
}
