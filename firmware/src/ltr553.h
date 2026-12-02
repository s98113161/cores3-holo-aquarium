#pragma once
#include <M5Unified.h>
#include <stdint.h>

// ============================================================================
// Lightweight LTR-553ALS-WA Driver on M5Stack CoreS3 / CoreS3-Lite Internal I2C
// Address: 0x23 on M5.In_I2C (no external library dependency)
// ============================================================================

class LTR553Sensor {
public:
    static constexpr uint8_t I2C_ADDR      = 0x23;
    static constexpr uint8_t REG_ALS_CONTR = 0x80;
    static constexpr uint8_t REG_PS_CONTR  = 0x81;
    static constexpr uint8_t REG_PS_LED    = 0x82;
    static constexpr uint8_t REG_PS_N_PULS = 0x83;
    static constexpr uint8_t REG_PS_RATE   = 0x84;
    static constexpr uint8_t REG_PART_ID   = 0x86;
    static constexpr uint8_t REG_PS_DATA_0 = 0x8D;
    static constexpr uint8_t REG_PS_DATA_1 = 0x8E;

    bool begin() {
        uint8_t partId = 0;
        if (!M5.In_I2C.readRegister(I2C_ADDR, REG_PART_ID, &partId, 1, 400000)) {
            _ready = false;
            return false;
        }
        // LTR-553 Part ID is typically 0x92
        // Configure PS LED (60kHz, 100% duty, 50mA), 4 pulses, 50ms rate
        M5.In_I2C.writeRegister8(I2C_ADDR, REG_PS_LED, 0x7B, 400000);
        M5.In_I2C.writeRegister8(I2C_ADDR, REG_PS_N_PULS, 0x04, 400000);
        M5.In_I2C.writeRegister8(I2C_ADDR, REG_PS_RATE, 0x00, 400000);

        // Enable ALS active mode (1x gain) and PS active mode
        M5.In_I2C.writeRegister8(I2C_ADDR, REG_ALS_CONTR, 0x01, 400000);
        M5.In_I2C.writeRegister8(I2C_ADDR, REG_PS_CONTR, 0x03, 400000);

        _ready = true;
        return true;
    }

    bool isReady() const { return _ready; }

    // Returns 11-bit proximity reading (0 = far, up to 2047 = very close)
    uint16_t readProximity() {
        if (!_ready) return 0;
        uint8_t buf[2] = {0, 0};
        if (!M5.In_I2C.readRegister(I2C_ADDR, REG_PS_DATA_0, buf, 2, 400000)) {
            return 0;
        }
        return ((uint16_t)(buf[1] & 0x07) << 8) | buf[0];
    }

private:
    bool _ready = false;
};
