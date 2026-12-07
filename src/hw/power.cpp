#include <Wire.h>
#include <XPowersLib.h>

#include "hw.h"
#include "tdeck_pins.h"

namespace hw {

static XPowersPPM charger;
static bool chargerOk = false;

bool beginCharger() {
    chargerOk = charger.init(Wire, PIN_I2C_SDA, PIN_I2C_SCL, I2C_ADDR_BQ25896);
    if (!chargerOk) return false;
    // Same safe defaults as LilyGO's factory firmware (1400 mAh cell).
    charger.disableWatchdog();
    charger.exitHizMode();
    charger.enableBatterPowerPath();
    charger.setInputCurrentLimit(1000);
    // Minimum system voltage 3.3 V (REG03 bits 3:1). Not with the library's
    // setSysPowerDownVoltage(): it shifts the whole register left one bit,
    // which turns charging off (CHG_CONFIG, bit 4) and OTG on (bit 5).
    Wire.beginTransmission(I2C_ADDR_BQ25896);
    Wire.write(0x03);
    Wire.endTransmission(false);
    Wire.requestFrom((int)I2C_ADDR_BQ25896, 1);
    if (Wire.available()) {
        const uint8_t reg03 = (Wire.read() & ~0x0E) | (((3300 - 3000) / 100) << 1);
        Wire.beginTransmission(I2C_ADDR_BQ25896);
        Wire.write(0x03);
        Wire.write(reg03);
        Wire.endTransmission();
    }
    charger.disableOTG();
    charger.enableCharge();
    charger.setChargeTargetVoltage(4208);
    charger.setChargerConstantCurr(512);
    charger.setPrechargeCurr(128);
    // ADC one conversion at a time (on demand in printCharger): continuous
    // conversion keeps the charger drawing from the battery. VBUS detection
    // does not need it.
    charger.enableMeasure(XPowersPPM::ONE_SHORT);
    return true;
}

bool usbPowered() { return chargerOk && charger.isVbusIn(); }

const char *chargerState() { return chargerOk ? charger.getChargeStatusString() : "not found"; }

// Called from printPower() in gauge.cpp.
void printCharger(Print &out) {
    if (!chargerOk) {
        out.println("  charger: not found");
        return;
    }
    charger.enableMeasure(XPowersPPM::ONE_SHORT);
    delay(1100);  // one conversion takes about a second
    out.printf("  charger: VBUS %s %umV, VSYS %umV, VBAT %umV, %s\n",
               charger.isVbusIn() ? "in" : "out", charger.getVbusVoltage(),
               charger.getSystemVoltage(), charger.getBattVoltage(),
               charger.getChargeStatusString());
}

}  // namespace hw
