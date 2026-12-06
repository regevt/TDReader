// Read-only access to the UC8253's OTP (factory waveforms and settings).
//
// The panel's SDA line is bidirectional; the ESP32 drives it through MOSI
// (GPIO33). Reading means bit-banging the bus with MOSI turned into an input,
// so the hardware SPI is released for the duration and restarted afterwards.
//
// Only command 0xA2 (READ OTP) is ever sent. Programming the OTP needs
// commands 0xA0/0xA1 and 8.25 V on VPP; neither is used here.
#pragma once

#include <Arduino.h>

namespace uc8253 {

constexpr size_t kOtpBankSize = 0x1000;

// Reads OTP bytes 0..len-1 into buf. Returns false if the data does not
// start with the 0xA5 check code (read failed or bank 0 unused).
bool readOtp(uint8_t *buf, size_t len);

// Reads bank 0, prints a hex dump and a decoded view of every temperature
// range (frame rate, voltages, LUT timing) to `out`.
void dumpOtp(Print &out);

}  // namespace uc8253
