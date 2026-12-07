

#ifndef BQ27227_H
#define BQ27227_H

#include "Arduino.h"
#include <Wire.h>
#include "bq27220_def.h"
#include "bq27220_data_memory.h"

typedef union ControlStatus{
    struct __reg
    {
        // Low byte, Low bit first
        uint8_t BATT_ID : 3; /**< Battery Identification */
        bool SNOOZE     : 1; /**< SNOOZE mode is enabled */
        bool BCA        : 1; /**< fuel gauge board calibration routine is active */
        bool CCA        : 1; /**< Coulomb Counter Calibration routine is active */
        uint8_t RSVD0   : 2; /**< Reserved */
        // High byte, Low bit first
        uint8_t RSVD1; /**< Reserved */
    } reg;
    uint16_t full;
} BQ27220ControlStatus;

typedef enum {
    Bq27220OperationStatusSecSealed = 0b11,
    Bq27220OperationStatusSecUnsealed = 0b10,
    Bq27220OperationStatusSecFull = 0b01,
} Bq27220OperationStatusSec;

typedef union OperationStatus{
    struct __reg
    {
        // Low byte, Low bit first
        bool CALMD      : 1; /**< Calibration mode enabled */
        uint8_t SEC     : 2; /**< Current security access */
        bool EDV2       : 1; /**< EDV2 threshold exceeded */
        bool VDQ        : 1; /**< Indicates if Current discharge cycle is NOT qualified or qualified for an FCC updated */
        bool INITCOMP   : 1; /**< gauge initialization is complete */
        bool SMTH       : 1; /**< RemainingCapacity is scaled by smooth engine */
        bool BTPINT     : 1; /**< BTP threshold has been crossed */
        // High byte, Low bit first
        uint8_t RSVD1   : 2; /**< Reserved */
        bool CFGUPDATE  : 1; /**< Gauge is in CONFIG UPDATE mode */
        uint8_t RSVD0   : 5; /**< Reserved */
    } reg;
    uint16_t full;
} BQ27220OperationStatus;

class BQ27220{
public:
    BQ27220() : wire(&Wire), addr(BQ27220_I2C_ADDRESS) {}  // on the board's Wire bus

    bool parameterCheck(uint16_t address, uint32_t value, size_t size, bool update);
    bool dateMemoryCheck(const BQ27220DMData *data_memory, bool update);

    bool init(const BQ27220DMData *data_memory = gauge_data_memory);
    bool reset(void);

    // Sealed Access
    bool sealAccess(void);
    bool unsealAccess(void);
    bool fullAccess(void);

    // get
    uint16_t getDeviceNumber(void);  // sub-commands
    uint16_t getVoltage(void);
    int16_t getCurrent(void);
    bool getControlStatus(BQ27220ControlStatus *ctrl_sta);
    bool getOperationStatus(BQ27220OperationStatus *oper_sta);
    uint16_t getTemperature(void);
    uint16_t getFullChargeCapacity(void);
    uint16_t getDesignCapacity(void);
    uint16_t getRemainingCapacity(void);
    uint16_t getStateOfCharge(void);

    // i2c
    uint16_t readRegU16(uint16_t reg) {
        uint8_t data[2];
        i2cReadBytes(reg, data, 2);
        return ((uint16_t) data[1] << 8) | data[0];
    }

    bool controlSubCmd(uint16_t sub_cmd)
    {
        uint8_t msb = (sub_cmd >> 8);
        uint8_t lsb = (sub_cmd & 0x00FF);
        uint8_t buf[2] = { lsb, msb };
        i2cWriteBytes(CommandControl, buf, 2);
        return true;
    }

    bool i2cReadBytes(uint8_t reg, uint8_t * dest, uint8_t count) {
        wire->beginTransmission(addr);
        wire->write(reg);
        wire->endTransmission(true);

        wire->requestFrom(addr, count);
        for(int i = 0; i < count; i++) {
            dest[i] = wire->read();
        }
        return true;
    }

    bool i2cWriteBytes(uint8_t reg, uint8_t * src, uint8_t count) {
        wire->beginTransmission(addr);
        wire->write(reg);
        for(int i = 0; i < count; i++) {
            wire->write(src[i]);
        }
        wire->endTransmission(true);
        return true;
    }

private:
    TwoWire *wire = NULL;
    uint8_t addr = 0;
};

#endif

