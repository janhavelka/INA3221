/**
 * @file I2cScanner.h
 * @brief Simple I2C bus scanner utility for examples.
 *
 * NOT part of the library API. This is a diagnostic tool for examples.
 */

#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "examples/common/Log.h"

namespace i2c_scanner {

static constexpr uint8_t INA3221_ADDR_MIN = 0x40;
static constexpr uint8_t INA3221_ADDR_MAX = 0x43;

inline bool isIna3221Address(uint8_t addr) {
  return addr >= INA3221_ADDR_MIN && addr <= INA3221_ADDR_MAX;
}

inline const char* ina3221AddressStrap(uint8_t addr) {
  switch (addr) {
    case 0x40: return "A0=GND";
    case 0x41: return "A0=VS";
    case 0x42: return "A0=SDA";
    case 0x43: return "A0=SCL";
    default:   return "A0=?";
  }
}

/// Probe addresses only. The CLI handles INA3221 identity reads separately.
inline void scan(TwoWire& wire) {
  LOGI("Scanning I2C bus...");
  LOG_SERIAL.flush();

  LOGI("     0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F");
  LOG_SERIAL.flush();

  uint8_t count = 0;
  for (uint8_t row = 0; row < 8; row++) {
    LOG_SERIAL.printf("%02X: ", row * 16);
    LOG_SERIAL.flush();

    for (uint8_t col = 0; col < 16; col++) {
      uint8_t addr = row * 16 + col;
      if (addr < 0x08 || addr > 0x77) {
        LOG_SERIAL.print("   ");
        continue;
      }

      wire.beginTransmission(addr);
      uint8_t error = wire.endTransmission(true);

      if (error == 0) {
        LOG_SERIAL.printf("%02X ", addr);
        count++;
      } else if (error == 5) {
        LOG_SERIAL.print("TO ");
      } else {
        LOG_SERIAL.print("-- ");
      }

      yield();
      delay(1);
    }
    LOG_SERIAL.println();
    LOG_SERIAL.flush();
  }

  LOGI("Scan complete. Found %d device(s).", count);
  LOG_SERIAL.flush();

  if (count > 0) {
    LOGI("Common addresses: 0x40-0x43=INA3221, 0x48-0x4B=ADS1115, 0x51=RV3032, 0x76/0x77=BME280");
  }
}

}  // namespace i2c_scanner
