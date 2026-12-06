// Kept in its own translation unit: bq27220.h defines generic macros
// (DEFAULT_SDA/SCL) that should not leak into other files.
#include <Wire.h>
#include <bq27220.h>

#include "hw.h"
#include "tdeck_pins.h"

namespace hw {

void printCharger(Print &out);  // power.cpp

static BQ27220 gauge;
static bool gaugeOk = false;

bool beginGauge() {
    Wire.beginTransmission(I2C_ADDR_BQ27220);
    gaugeOk = Wire.endTransmission() == 0 && gauge.getDeviceNumber() == 0x0220;
    if (!gaugeOk) return false;
    // Battery profile (1500 mAh cell, LilyGO's CEDV values, lib/BQ27220).
    // The chip ships set up for 3000 mAh. Written once: init() needs the
    // gauge unsealed, which right after it was sealed again can fail, so
    // only when the design capacity (readable while sealed) is still wrong.
    if (gauge.getDesignCapacity() != 1500) {
        Serial.println("  gauge:   loading battery profile");
        if (!gauge.init()) Serial.println("  gauge:   profile load failed");
    }
    return true;
}

int batteryPercent() { return gaugeOk ? gauge.getStateOfCharge() : -1; }

BatteryInfo batteryInfo() {
    BatteryInfo b{};
    b.gaugeOk = gaugeOk;
    b.usb = usbPowered();
    b.charger = chargerState();
    if (!gaugeOk) {
        b.percent = -1;
        return b;
    }
    b.percent = gauge.getStateOfCharge();
    b.millivolts = gauge.getVoltage();
    b.milliamps = gauge.getCurrent();
    b.remainingMah = gauge.getRemainingCapacity();
    b.fullMah = gauge.getFullChargeCapacity();
    b.tempC = gauge.getTemperature() / 10.0f - 273.15f;
    return b;
}

void printPower(Print &out) {
    printCharger(out);
    if (!gaugeOk) {
        out.println("  gauge:   not found");
        return;
    }
    out.printf("  gauge:   %umV, %dmA, %u%% (%u/%umAh), %.1fC\n", gauge.getVoltage(),
               gauge.getCurrent(), gauge.getStateOfCharge(), gauge.getRemainingCapacity(),
               gauge.getFullChargeCapacity(), gauge.getTemperature() / 10.0f - 273.15f);
}

}  // namespace hw
