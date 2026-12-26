/// @file test_basic.cpp
/// @brief Native contract tests for INA3221 lifecycle and health behavior.

#include <unity.h>

#include <initializer_list>
#include <limits>

#define private public
#include "INA3221/INA3221.h"
#undef private

using namespace INA3221;

namespace {

static constexpr uint16_t kMaskEnableReadClearFlags =
    cmd::MASK_CF1 | cmd::MASK_CF2 | cmd::MASK_CF3 |
    cmd::MASK_SF |
    cmd::MASK_WF1 | cmd::MASK_WF2 | cmd::MASK_WF3 |
    cmd::MASK_CVRF;
static constexpr uint16_t kMaskEnableWritableFlags =
    cmd::MASK_SCC1 | cmd::MASK_SCC2 | cmd::MASK_SCC3 |
    cmd::MASK_WEN | cmd::MASK_CEN;

struct FakeBus {
  Status writeStatus = Status::Ok();
  Status readStatus = Status::Ok();
  uint32_t nowMs = 1234;
  uint32_t writeCalls = 0;
  uint32_t readCalls = 0;
  uint32_t maskReadCalls = 0;
  uint32_t failReadCall = 0;
  bool chargeReadTimeout = false;
  uint32_t chargedMs = 0;
  uint32_t readTimeouts[6] = {};
  uint32_t yieldCalls = 0;
  uint32_t advanceOnYieldMs = 0;
  uint32_t yieldsPerAdvance = 1;
  uint32_t yieldsSinceAdvance = 0;
  bool commitWrites = true;
  uint8_t readRegs[128] = {};
  uint8_t readRegCount = 0;
  uint8_t lastReadReg = 0;
  uint8_t lastWriteReg = 0;
  uint16_t lastWriteValue = 0;
  uint32_t failWriteCall = 0;
  Status failWriteStatus = Status::Error(Err::I2C_ERROR, "forced write failure");
  bool clearMaskEnableReadClearFlags = false;
  bool preserveMaskEnableReadOnlyBitsOnWrite = false;

  // Register values returned on read (keyed by register address)
  // Default: manufacturer ID, die ID, config register
  uint8_t registerData[256][2] = {};

  FakeBus() {
    // Manufacturer ID (0xFE) = 0x5449
    registerData[0xFE][0] = 0x54;
    registerData[0xFE][1] = 0x49;
    // Die ID (0xFF) = 0x3220
    registerData[0xFF][0] = 0x32;
    registerData[0xFF][1] = 0x20;
    // Config register (0x00) = 0x7127 (POR default)
    registerData[0x00][0] = 0x71;
    registerData[0x00][1] = 0x27;
    // Mask/Enable with CVRF set = 0x0001
    registerData[0x0F][0] = 0x00;
    registerData[0x0F][1] = 0x01;
  }

  void clearReadLog() {
    readRegCount = 0;
    lastReadReg = 0;
  }
};

Status fakeWrite(uint8_t, const uint8_t* data, size_t len, uint32_t, void* user) {
  FakeBus* bus = static_cast<FakeBus*>(user);
  bus->writeCalls++;
  if (bus->failWriteCall != 0U && bus->writeCalls == bus->failWriteCall) {
    return bus->failWriteStatus;
  }
  if (!bus->writeStatus.ok()) {
    return bus->writeStatus;
  }
  if (data != nullptr && len >= 3) {
    bus->lastWriteReg = data[0];
    bus->lastWriteValue = (static_cast<uint16_t>(data[1]) << 8) | data[2];
    if (bus->commitWrites) {
      uint16_t committed = bus->lastWriteValue;
      if (data[0] == cmd::REG_MASK_ENABLE &&
          bus->preserveMaskEnableReadOnlyBitsOnWrite) {
        const uint16_t existing = static_cast<uint16_t>(
            (static_cast<uint16_t>(bus->registerData[data[0]][0]) << 8U) |
            bus->registerData[data[0]][1]);
        committed = static_cast<uint16_t>(
            (committed & kMaskEnableWritableFlags) |
            (existing & static_cast<uint16_t>(~kMaskEnableWritableFlags)));
      }
      bus->registerData[data[0]][0] =
          static_cast<uint8_t>((committed >> 8U) & 0xFFU);
      bus->registerData[data[0]][1] = static_cast<uint8_t>(committed & 0xFFU);
    }
  }
  return Status::Ok();
}

Status fakeWriteRead(uint8_t, const uint8_t* txData, size_t txLen, uint8_t* rxData,
                     size_t rxLen, uint32_t timeoutMs, void* user) {
  FakeBus* bus = static_cast<FakeBus*>(user);
  bus->readCalls++;
  if (!bus->readStatus.ok() &&
      (bus->failReadCall == 0U || bus->readCalls == bus->failReadCall)) {
    return bus->readStatus;
  }
  if (txData == nullptr || txLen == 0 || (rxLen > 0 && rxData == nullptr)) {
    return Status::Error(Err::INVALID_PARAM, "invalid fake I2C buffers");
  }
  // Return register-specific data based on register address
  uint8_t reg = txData[0];
  bus->lastReadReg = reg;
  if (bus->chargeReadTimeout) {
    if (bus->readRegCount < 6U) bus->readTimeouts[bus->readRegCount] = timeoutMs;
    bus->chargedMs += timeoutMs;
  }
  if (bus->readRegCount < sizeof(bus->readRegs)) {
    bus->readRegs[bus->readRegCount++] = reg;
  }
  if (reg == cmd::REG_MASK_ENABLE) {
    bus->maskReadCalls++;
  }
  if (rxLen >= 1) {
    rxData[0] = bus->registerData[reg][0];
  }
  if (rxLen >= 2) {
    rxData[1] = bus->registerData[reg][1];
  }
  for (size_t i = 2; i < rxLen; ++i) {
    rxData[i] = 0;
  }
  if (reg == cmd::REG_MASK_ENABLE && bus->clearMaskEnableReadClearFlags) {
    uint16_t value = (static_cast<uint16_t>(bus->registerData[reg][0]) << 8) |
                     bus->registerData[reg][1];
    value &= static_cast<uint16_t>(~kMaskEnableReadClearFlags);
    bus->registerData[reg][0] = static_cast<uint8_t>((value >> 8) & 0xFF);
    bus->registerData[reg][1] = static_cast<uint8_t>(value & 0xFF);
  }
  return Status::Ok();
}

uint32_t fakeNowMs(void* user) {
  const FakeBus* bus = static_cast<FakeBus*>(user);
  return bus->nowMs + bus->chargedMs;
}

void fakeYield(void* user) {
  FakeBus* bus = static_cast<FakeBus*>(user);
  bus->yieldCalls++;
  if (++bus->yieldsSinceAdvance >= bus->yieldsPerAdvance) {
    bus->yieldsSinceAdvance = 0;
    bus->nowMs += bus->advanceOnYieldMs;
  }
}

Config makeConfig(FakeBus& bus) {
  Config cfg;
  cfg.i2cWrite = fakeWrite;
  cfg.i2cWriteRead = fakeWriteRead;
  cfg.i2cUser = &bus;
  cfg.nowMs = fakeNowMs;
  cfg.cooperativeYield = fakeYield;
  cfg.timeUser = &bus;
  cfg.offlineThreshold = 3;
  cfg.i2cTimeoutMs = 10;
  return cfg;
}

uint16_t readFakeRegister(const FakeBus& bus, uint8_t reg) {
  return (static_cast<uint16_t>(bus.registerData[reg][0]) << 8) |
         bus.registerData[reg][1];
}

void writeFakeRegister(FakeBus& bus, uint8_t reg, uint16_t value) {
  bus.registerData[reg][0] = static_cast<uint8_t>((value >> 8) & 0xFF);
  bus.registerData[reg][1] = static_cast<uint8_t>(value & 0xFF);
}

void assertProbePreservesReadError(Err err, int32_t detail) {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint32_t beforeSuccess = dev.totalSuccess();
  const uint32_t beforeFailures = dev.totalFailures();
  const uint8_t beforeConsecutive = dev.consecutiveFailures();
  const DriverState beforeState = dev.state();

  bus.readStatus = Status::Error(err, "forced probe failure", detail);
  Status st = dev.probe();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(err), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_INT32(detail, st.detail);
  TEST_ASSERT_EQUAL_UINT32(beforeSuccess, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(beforeFailures, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(beforeConsecutive, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(beforeState),
                          static_cast<uint8_t>(dev.state()));
}

}  // namespace

void setUp() {}
void tearDown() {}

void runOwnerOperationTests();

// ============================================================================
// Status Tests
// ============================================================================

void test_status_ok() {
  Status st = Status::Ok();
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::OK), static_cast<uint8_t>(st.code));
}

void test_status_error() {
  Status st = Status::Error(Err::I2C_ERROR, "Test error", 42);
  TEST_ASSERT_FALSE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_ERROR), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_INT32(42, st.detail);
}

void test_status_in_progress() {
  Status st{Err::IN_PROGRESS, 0, "In progress"};
  TEST_ASSERT_FALSE(st.ok());
  TEST_ASSERT_TRUE(st.inProgress());
}

// ============================================================================
// Config Defaults Tests
// ============================================================================

void test_config_defaults() {
  Config cfg;
  TEST_ASSERT_NULL(cfg.i2cWrite);
  TEST_ASSERT_NULL(cfg.i2cWriteRead);
  TEST_ASSERT_EQUAL_HEX8(0x40, cfg.i2cAddress);
  TEST_ASSERT_EQUAL_UINT32(50, cfg.i2cTimeoutMs);
  TEST_ASSERT_TRUE(cfg.ch1Enable);
  TEST_ASSERT_TRUE(cfg.ch2Enable);
  TEST_ASSERT_TRUE(cfg.ch3Enable);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1), static_cast<uint8_t>(cfg.averaging));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_1100US), static_cast<uint8_t>(cfg.vBusCt));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_1100US), static_cast<uint8_t>(cfg.vShCt));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT), static_cast<uint8_t>(cfg.mode));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.1f, cfg.shuntResistance[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.1f, cfg.shuntResistance[1]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.1f, cfg.shuntResistance[2]);
  TEST_ASSERT_EQUAL_UINT8(5, cfg.offlineThreshold);
  for (uint8_t i = 0; i < 3U; ++i) {
    TEST_ASSERT_EQUAL_UINT8(
        static_cast<uint8_t>(CurrentDirection::POSITIVE_SHUNT_IS_POSITIVE_CURRENT),
        static_cast<uint8_t>(cfg.direction[i]));
  }
}

void test_legacy_config_current_direction_round_trips_through_profile() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.direction[0] = CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT;
  cfg.direction[2] = CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT;

  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT),
      static_cast<uint8_t>(dev.deviceProfile().shunts[0].direction));
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(CurrentDirection::POSITIVE_SHUNT_IS_POSITIVE_CURRENT),
      static_cast<uint8_t>(dev.deviceProfile().shunts[1].direction));
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT),
      static_cast<uint8_t>(dev.getConfig().direction[2]));

  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x00C8U);  // +1 mV
  float currentMilliAmps = 0.0f;
  TEST_ASSERT_TRUE(dev.readCurrent(Channel::CH1, currentMilliAmps).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, -10.0f, currentMilliAmps);
}

void test_get_settings_snapshot() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.i2cAddress = 0x43;
  cfg.ch2Enable = false;
  cfg.averaging = Averaging::AVG_64;
  cfg.vBusCt = ConvTime::CT_204US;
  cfg.vShCt = ConvTime::CT_4156US;
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  cfg.shuntResistance[0] = 0.05f;
  cfg.shuntResistance[1] = 0.10f;
  cfg.shuntResistance[2] = 0.20f;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  SettingsSnapshot snap;
  Status st = dev.getSettings(snap);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_TRUE(snap.initialized);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(snap.state));
  TEST_ASSERT_EQUAL_HEX8(0x43, snap.i2cAddress);
  TEST_ASSERT_EQUAL_UINT32(10u, snap.i2cTimeoutMs);
  TEST_ASSERT_EQUAL_UINT8(3u, snap.offlineThreshold);
  TEST_ASSERT_TRUE(snap.hasNowMsHook);
  TEST_ASSERT_TRUE(snap.hasCooperativeYieldHook);
  TEST_ASSERT_TRUE(snap.ch1Enable);
  TEST_ASSERT_FALSE(snap.ch2Enable);
  TEST_ASSERT_TRUE(snap.ch3Enable);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_64),
                          static_cast<uint8_t>(snap.averaging));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_204US),
                          static_cast<uint8_t>(snap.vBusCt));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_4156US),
                          static_cast<uint8_t>(snap.vShCt));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_TRIG),
                          static_cast<uint8_t>(snap.mode));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.05f, snap.shuntResistance[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.10f, snap.shuntResistance[1]);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.20f, snap.shuntResistance[2]);
  TEST_ASSERT_FALSE(snap.conversionStarted);
  TEST_ASSERT_FALSE(snap.conversionReady);
  TEST_ASSERT_EQUAL_UINT32(0u, snap.conversionStartMs);
  TEST_ASSERT_EQUAL_HEX16(0u, snap.maskEnableWritableCache);
  TEST_ASSERT_FALSE(snap.hardwareConfigDirty);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::OK),
                          static_cast<uint8_t>(snap.hardwareConfigDirtyStatus.code));
}

// ============================================================================
// Lifecycle Tests
// ============================================================================

void test_begin_rejects_missing_callbacks() {
  INA3221::INA3221 dev;
  Config cfg;
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::UNINIT),
                          static_cast<uint8_t>(dev.state()));
}

void test_begin_rejects_invalid_address() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.i2cAddress = 0x50;  // invalid for INA3221
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG), static_cast<uint8_t>(st.code));
}

void test_begin_accepts_all_supported_addresses() {
  for (uint8_t address = 0x40U; address <= 0x43U; ++address) {
    FakeBus bus;
    INA3221::INA3221 dev;
    Config cfg = makeConfig(bus);
    cfg.i2cAddress = address;
    TEST_ASSERT_TRUE(dev.begin(cfg).ok());
    TEST_ASSERT_EQUAL_HEX8(address, dev.getConfig().i2cAddress);
  }
}

void test_begin_rejects_zero_shunt_resistance() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.shuntResistance[1] = 0.0f;
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG), static_cast<uint8_t>(st.code));
}

void test_begin_rejects_nan_shunt_resistance() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.shuntResistance[0] = std::numeric_limits<float>::quiet_NaN();
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG), static_cast<uint8_t>(st.code));
}

void test_begin_ignores_invalid_shunts_on_disabled_channels() {
  const float invalidValues[] = {
      0.0f, std::numeric_limits<float>::quiet_NaN(), 5000.0f};
  for (float invalid : invalidValues) {
    FakeBus bus;
    INA3221::INA3221 dev;
    Config cfg = makeConfig(bus);
    cfg.ch2Enable = false;
    cfg.ch3Enable = false;
    cfg.shuntResistance[1] = invalid;
    cfg.shuntResistance[2] = invalid;
    TEST_ASSERT_TRUE(dev.begin(cfg).ok());
    TEST_ASSERT_EQUAL_UINT32(
        0U, dev.deviceProfile().shunts[1].resistanceMicroOhms);
    TEST_ASSERT_EQUAL_UINT32(
        0U, dev.deviceProfile().shunts[2].resistanceMicroOhms);
  }
}

void test_begin_rejects_active_mode_with_all_channels_disabled() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.ch1Enable = false;
  cfg.ch2Enable = false;
  cfg.ch3Enable = false;
  cfg.mode = Mode::SHUNT_BUS_CONT;
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG), static_cast<uint8_t>(st.code));
}

void test_invalid_begin_preserves_existing_binding_and_runtime() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config good = makeConfig(bus);
  good.i2cAddress = 0x43;
  TEST_ASSERT_TRUE(dev.begin(good).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced recover timeout", -9);
  (void)dev.recover();
  TEST_ASSERT_GREATER_THAN_UINT32(0u, dev.totalFailures());

  Config bad = makeConfig(bus);
  bad.i2cTimeoutMs = 0;
  Status st = dev.begin(bad);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_TRUE(dev.isInitialized());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_NOT_NULL(dev.getConfig().i2cWrite);
  TEST_ASSERT_NOT_NULL(dev.getConfig().i2cWriteRead);
  TEST_ASSERT_EQUAL_HEX8(0x43, dev.getConfig().i2cAddress);
  TEST_ASSERT_EQUAL_UINT8(3u, dev.getConfig().offlineThreshold);
  TEST_ASSERT_GREATER_THAN_UINT32(0u, dev.totalFailures());
  TEST_ASSERT_GREATER_THAN_UINT32(0u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(bus.nowMs, dev.lastErrorMs());
}

void test_failed_first_begin_leaves_driver_unbound() {
  FakeBus bus;
  bus.registerData[0xFE][0] = 0x00;
  bus.registerData[0xFE][1] = 0x00;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.i2cAddress = 0x43;
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  cfg.offlineThreshold = 1;

  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::MANUFACTURER_ID_MISMATCH),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_FALSE(dev.isInitialized());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::UNINIT),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_FALSE(dev.isBound());
  TEST_ASSERT_NULL(dev.getConfig().i2cWrite);
  TEST_ASSERT_NULL(dev.getConfig().i2cWriteRead);
  TEST_ASSERT_EQUAL_HEX8(0x40, dev.getConfig().i2cAddress);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(dev.getConfig().mode));
  TEST_ASSERT_EQUAL_UINT8(5u, dev.getConfig().offlineThreshold);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalFailures());

  bus.registerData[cmd::REG_MANUFACTURER_ID][0] = 0x54;
  bus.registerData[cmd::REG_MANUFACTURER_ID][1] = 0x49;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(0u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalFailures());
}

void test_begin_normalizes_offline_threshold_on_stored_copy() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.offlineThreshold = 0;

  Status st = dev.begin(cfg);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(0u, cfg.offlineThreshold);
  TEST_ASSERT_EQUAL_UINT8(1u, dev.getConfig().offlineThreshold);
}

void test_begin_success_sets_ready_and_counters() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Status st = dev.begin(makeConfig(bus));
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_TRUE(dev.isOnline());
  TEST_ASSERT_EQUAL_UINT32(bus.readCalls + bus.writeCalls, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0u, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(0u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(bus.nowMs, dev.lastOkMs());
}

void test_driver_state_alias_matches_state() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.state()),
                          static_cast<uint8_t>(dev.driverState()));

  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.state()),
                          static_cast<uint8_t>(dev.driverState()));

  bus.readStatus = Status::Error(Err::I2C_TIMEOUT, "forced timeout", -21);
  uint16_t id = 0;
  Status st = dev.readManufacturerId(id);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.state()),
                          static_cast<uint8_t>(dev.driverState()));
}

// ============================================================================
// Probe / Recover Tests
// ============================================================================

void test_probe_failure_does_not_update_health() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint32_t beforeSuccess = dev.totalSuccess();
  const uint32_t beforeFailures = dev.totalFailures();
  const uint8_t beforeConsecutive = dev.consecutiveFailures();
  const DriverState beforeState = dev.state();

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced probe timeout", -7);
  Status st = dev.probe();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(beforeSuccess, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(beforeFailures, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(beforeConsecutive, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(beforeState),
                          static_cast<uint8_t>(dev.state()));
}

void test_probe_preserves_transport_error_matrix() {
  assertProbePreservesReadError(Err::TIMEOUT, -1);
  assertProbePreservesReadError(Err::I2C_TIMEOUT, -2);
  assertProbePreservesReadError(Err::I2C_BUS, -3);
  assertProbePreservesReadError(Err::I2C_NACK_ADDR, -4);
  assertProbePreservesReadError(Err::I2C_NACK_DATA, -5);
  assertProbePreservesReadError(Err::I2C_ERROR, -6);
  assertProbePreservesReadError(Err::DEVICE_NOT_FOUND, -7);
}

void test_begin_probe_preserves_transport_error() {
  FakeBus bus;
  bus.readStatus = Status::Error(Err::I2C_NACK_DATA, "forced begin probe nack", -12);
  INA3221::INA3221 dev;

  Status st = dev.begin(makeConfig(bus));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_NACK_DATA),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_INT32(-12, st.detail);
  TEST_ASSERT_FALSE(dev.isInitialized());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::UNINIT),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_NACK_DATA),
                          static_cast<uint8_t>(dev.lastError().code));
  TEST_ASSERT_EQUAL_INT32(-12, dev.lastError().detail);
}

void test_probe_detects_wrong_manufacturer_id() {
  FakeBus bus;
  bus.registerData[0xFE][0] = 0x00;  // wrong manufacturer ID
  bus.registerData[0xFE][1] = 0x00;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::MANUFACTURER_ID_MISMATCH),
                          static_cast<uint8_t>(st.code));
}

void test_probe_detects_wrong_die_id() {
  FakeBus bus;
  bus.registerData[0xFF][0] = 0x00;  // wrong die ID
  bus.registerData[0xFF][1] = 0x00;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  Status st = dev.begin(cfg);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::DIE_ID_MISMATCH),
                          static_cast<uint8_t>(st.code));
}

void test_recover_failure_updates_health() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced recover timeout", -9);
  Status st = dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(1u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT),
                          static_cast<uint8_t>(dev.lastError().code));
  TEST_ASSERT_EQUAL_UINT32(bus.nowMs, dev.lastErrorMs());
}

void test_recover_wrong_die_id_updates_health() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.registerData[0xFF][0] = 0x00;
  bus.registerData[0xFF][1] = 0x00;
  Status st = dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::DIE_ID_MISMATCH),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(1u, dev.totalFailures());
  TEST_ASSERT_EQUAL_UINT8(1u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(dev.state()));
}

void test_recover_success_returns_ready() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced recover timeout", -9);
  (void)dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(dev.state()));

  bus.nowMs = 4321;
  bus.readStatus = Status::Ok();
  Status st = dev.recover();
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(0u, dev.consecutiveFailures());
  TEST_ASSERT_EQUAL_UINT32(4321u, dev.lastOkMs());
}

void test_recover_reaches_offline_when_threshold_is_one() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.offlineThreshold = 1;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced timeout", -11);
  Status st = dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::OFFLINE),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_FALSE(dev.isOnline());
}

void test_offline_diagnostics_do_not_suppress_normal_owner_io() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.offlineThreshold = 1;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced timeout", -11);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT),
                          static_cast<uint8_t>(dev.recover().code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::OFFLINE),
                          static_cast<uint8_t>(dev.state()));

  bus.readStatus = Status::Ok();
  const uint32_t readsBefore = bus.readCalls;
  int16_t raw = 0;
  Status st = dev.readShuntRaw(Channel::CH1, raw);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT32(readsBefore + 1u, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));

  TEST_ASSERT_TRUE(dev.recover().ok());
  TEST_ASSERT_GREATER_THAN_UINT32(readsBefore, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));
}

void test_failed_recover_from_offline_remains_diagnostic_only() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.offlineThreshold = 3;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced timeout", -12);
  uint16_t reg = 0;
  for (uint8_t i = 0; i < 3; ++i) {
    Status st = dev.readRegister16(cmd::REG_CONFIG, reg);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT),
                            static_cast<uint8_t>(st.code));
  }
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::OFFLINE),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(3u, dev.consecutiveFailures());

  bus.readStatus = Status::Ok();
  bus.registerData[cmd::REG_DIE_ID][0] = 0x00;
  bus.registerData[cmd::REG_DIE_ID][1] = 0x00;
  Status st = dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::DIE_ID_MISMATCH),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::DEGRADED),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(1u, dev.consecutiveFailures());
  const uint32_t readsBefore = bus.readCalls;
  int16_t raw = 0;
  st = dev.readShuntRaw(Channel::CH1, raw);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT32(readsBefore + 1u, bus.readCalls);
}

void test_recover_mask_write_failure_marks_dirty_after_config_reapply() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());

  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_WEN);
  const uint32_t writesBefore = bus.writeCalls;
  bus.failWriteCall = writesBefore + 1U;  // read-first reconcile then mask write fails
  bus.failWriteStatus = Status::Error(Err::I2C_NACK_DATA, "forced mask failure", -41);

  Status st = dev.recover();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_NACK_DATA),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::UNKNOWN),
                          static_cast<uint8_t>(dev.alertConfigState()));
}

// ============================================================================
// Measurement Tests
// ============================================================================

void test_read_shunt_raw() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  // Set CH1 shunt register (0x01) to 0x0190 = 400 decimal
  // Data in bits [15:3]: 400 >> 3 = 50 -> shuntRawToMv = 50 * 0.04 = 2.0 mV
  bus.registerData[0x01][0] = 0x01;
  bus.registerData[0x01][1] = 0x90;

  int16_t raw = 0;
  Status st = dev.readShuntRaw(Channel::CH1, raw);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_INT16(0x0190, raw);
}

void test_read_bus_voltage() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  // Set CH2 bus register (0x04) to 0x1770 = 6000 decimal
  // Data in bits [15:3]: 6000 >> 3 = 750 -> busRawToVolts = 750 * 0.008 = 6.0 V
  bus.registerData[0x04][0] = 0x17;
  bus.registerData[0x04][1] = 0x70;

  float volts = 0.0f;
  Status st = dev.readBusVoltage(Channel::CH2, volts);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 6.0f, volts);
}

void test_disabled_channel_reads_reject_without_i2c() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.ch2Enable = false;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  const uint32_t readsAfterBegin = bus.readCalls;

  writeFakeRegister(bus, cmd::REG_CH2_SHUNT, 0x0190);
  writeFakeRegister(bus, cmd::REG_CH2_BUS, 0x1770);

  int16_t raw = 0;
  Status st = dev.readShuntRaw(Channel::CH2, raw);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_STRING("Channel disabled", st.msg);
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  float volts = 0.0f;
  st = dev.readBusVoltage(Channel::CH2, volts);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  ChannelMeasurement measurement;
  st = dev.readChannel(Channel::CH2, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);
}

void test_disabled_channel_triggered_read_does_not_poll_mask_enable() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  cfg.ch2Enable = false;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  bus.clearMaskEnableReadClearFlags = true;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CF1 | cmd::MASK_CVRF);
  bus.nowMs += 20;
  const uint32_t readsAfterBegin = bus.readCalls;
  const uint32_t maskReadsAfterBegin = bus.maskReadCalls;

  ChannelMeasurement measurement;
  Status st = dev.readChannel(Channel::CH2, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterBegin, bus.maskReadCalls);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_CF1 | cmd::MASK_CVRF,
                          readFakeRegister(bus, cmd::REG_MASK_ENABLE));
}

void test_mode_inactive_measurement_reads_reject_without_i2c() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_CONT;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  const uint32_t readsAfterBegin = bus.readCalls;

  float volts = 0.0f;
  Status st = dev.readBusVoltage(Channel::CH1, volts);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_STRING("Mode does not measure bus", st.msg);
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  ChannelMeasurement measurement;
  st = dev.readChannel(Channel::CH1, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);
}

void test_read_current() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.shuntResistance[0] = 0.1f;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  // CH1 shunt (0x01): 0x0190 -> shuntMv = 2.0 mV -> current = 2.0 / 0.1 = 20.0 mA
  bus.registerData[0x01][0] = 0x01;
  bus.registerData[0x01][1] = 0x90;

  float mA = 0.0f;
  Status st = dev.readCurrent(Channel::CH1, mA);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 20.0f, mA);
}

void test_read_channel_full() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.shuntResistance[2] = 0.05f;  // CH3 = 50 mOhm
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  // CH3 shunt (0x05): 0x00C8 = 200 -> 200>>3 = 25 -> 25*0.04 = 1.0 mV
  bus.registerData[0x05][0] = 0x00;
  bus.registerData[0x05][1] = 0xC8;
  // CH3 bus (0x06): 0x0BB8 = 3000 -> 3000>>3 = 375 -> 375*0.008 = 3.0 V
  bus.registerData[0x06][0] = 0x0B;
  bus.registerData[0x06][1] = 0xB8;

  ChannelMeasurement m;
  Status st = dev.readChannel(Channel::CH3, m);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.0f, m.shuntVoltage_mV);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.0f, m.busVoltage_V);
  // Current = 1.0 mV / 0.05 ohm = 20.0 mA
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 20.0f, m.current_mA);
  // Power = 3.0 V * 20.0 mA = 60.0 mW
  TEST_ASSERT_FLOAT_WITHIN(0.5f, 60.0f, m.power_mW);
}

void test_float_measurement_helpers_apply_profile_direction() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  DeviceProfile reversed = dev.deviceProfile();
  reversed.shunts[0].direction =
      CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT;
  TEST_ASSERT_TRUE(dev.startApplyProfile(reversed, 77U, UINT64_MAX).inProgress());
  PollContext context{};
  context.nowMs = bus.nowMs;
  context.deadlineMs = UINT64_MAX;
  context.transferTimeoutMs = 10U;
  context.maxTransfers = 33U;
  TEST_ASSERT_TRUE(dev.pollJob(context).ok());
  JobResult applied{};
  TEST_ASSERT_TRUE(dev.takeJobResult(applied).ok());

  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x00C8);
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x0BB8);
  float currentMilliAmps = 0.0f;
  float powerMilliWatts = 0.0f;
  ChannelMeasurement measurement{};
  TEST_ASSERT_TRUE(dev.readCurrent(Channel::CH1, currentMilliAmps).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -10.0f, currentMilliAmps);
  TEST_ASSERT_TRUE(dev.readPower(Channel::CH1, powerMilliWatts).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, -30.0f, powerMilliWatts);
  TEST_ASSERT_TRUE(dev.readChannel(Channel::CH1, measurement).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -10.0f, measurement.current_mA);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, -30.0f, measurement.power_mW);
}

void test_remaining_measurement_convenience_apis() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x00C8);
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x0BB8);
  float powerMilliWatts = 0.0f;
  TEST_ASSERT_TRUE(dev.readPower(Channel::CH1, powerMilliWatts).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.1f, 30.0f, powerMilliWatts);

  writeFakeRegister(bus, cmd::REG_SHUNT_SUM, 0x0032);
  float sumMilliVolts = 0.0f;
  const uint32_t readsBeforeInvalidSum = bus.readCalls;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::INVALID_CONFIG),
      static_cast<uint8_t>(dev.readShuntSumVoltage(sumMilliVolts).code));
  TEST_ASSERT_EQUAL_UINT32(readsBeforeInvalidSum, bus.readCalls);
  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, false).ok());
  TEST_ASSERT_TRUE(dev.readShuntSumVoltage(sumMilliVolts).ok());
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.0f, sumMilliVolts);

  TEST_ASSERT_TRUE(dev.writeRegister16(cmd::REG_CH1_CRIT_LIMIT, 0U).ok());
  const uint32_t readsBeforeUnknownSum = bus.readCalls;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
      static_cast<uint8_t>(dev.readShuntSumVoltage(sumMilliVolts).code));
  TEST_ASSERT_EQUAL_UINT32(readsBeforeUnknownSum, bus.readCalls);
}

void test_explicit_trigger_mode_and_boolean_ready_wrapper() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint32_t writesAfterBegin = bus.writeCalls;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::INVALID_PARAM),
      static_cast<uint8_t>(dev.startConversion(Mode::SHUNT_BUS_CONT).code));
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin, bus.writeCalls);

  const uint32_t readsBeforeTrigger = bus.readCalls;
  TEST_ASSERT_TRUE(dev.startConversion(Mode::BUS_TRIG).inProgress());
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin + 1U, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(readsBeforeTrigger + 1U, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::BUS_TRIG),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  bus.nowMs += 10U;
  TEST_ASSERT_TRUE(dev.conversionReady());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
}

void test_triggered_direct_read_requires_verified_profile() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  const uint32_t readsAfterBegin = bus.readCalls;
  ChannelMeasurement measurement{};
  Status st = dev.readChannel(Channel::CH1, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONVERSION_NOT_READY),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  const uint32_t readsAfterTrigger = bus.readCalls;
  st = dev.readChannel(Channel::CH1, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONVERSION_NOT_READY),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterTrigger, bus.readCalls);
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());

  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  bus.nowMs += 10U;
  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x00C8);
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x0BB8);
  TEST_ASSERT_TRUE(dev.readChannel(Channel::CH1, measurement).ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
}

void test_poll_single_shot_is_atomic_and_skips_disabled_channel() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.ch2Enable = false;
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x0110);
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x2220);
  writeFakeRegister(bus, cmd::REG_CH2_SHUNT, 0x3330);
  writeFakeRegister(bus, cmd::REG_CH2_BUS, 0x4440);
  writeFakeRegister(bus, cmd::REG_CH3_SHUNT, 0x0550);
  writeFakeRegister(bus, cmd::REG_CH3_BUS, 0x6660);
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  bus.clearReadLog();

  TEST_ASSERT_TRUE(dev.startSingleShot(true).inProgress());
  bool complete = false;
  for (uint8_t poll = 0; poll < 16U && !complete; ++poll) {
    const uint32_t operationsBefore = bus.readCalls + bus.writeCalls;
    const Status st = dev.pollSingleShot(bus.nowMs, 1U);
    TEST_ASSERT_TRUE(st.ok() || st.inProgress());
    const uint32_t operationsThisPoll =
        bus.readCalls + bus.writeCalls - operationsBefore;
    TEST_ASSERT_TRUE(operationsThisPoll <= 1U);
    if (st.ok()) {
      complete = true;
      break;
    }
    PollJobSnapshot pending{};
    TEST_ASSERT_TRUE(dev.getPollJobSnapshot(pending).ok());
    TEST_ASSERT_FALSE(pending.complete);
    TEST_ASSERT_FALSE(pending.channels[0].shuntValid);
    TEST_ASSERT_FALSE(pending.channels[2].busValid);
    bus.nowMs += 10U;
  }
  TEST_ASSERT_TRUE(complete);

  PollJobSnapshot snapshot{};
  TEST_ASSERT_TRUE(dev.getPollJobSnapshot(snapshot).ok());
  TEST_ASSERT_TRUE(snapshot.complete);
  TEST_ASSERT_TRUE(snapshot.channels[0].channelEnabled);
  TEST_ASSERT_FALSE(snapshot.channels[1].channelEnabled);
  TEST_ASSERT_TRUE(snapshot.channels[2].channelEnabled);
  TEST_ASSERT_TRUE(snapshot.channels[0].shuntValid);
  TEST_ASSERT_TRUE(snapshot.channels[0].busValid);
  TEST_ASSERT_TRUE(snapshot.channels[2].shuntValid);
  TEST_ASSERT_TRUE(snapshot.channels[2].busValid);
  TEST_ASSERT_EQUAL_INT16(0x0110, snapshot.channels[0].shuntRaw);
  TEST_ASSERT_EQUAL_INT16(0x2220, snapshot.channels[0].busRaw);
  TEST_ASSERT_EQUAL_INT16(0x0550, snapshot.channels[2].shuntRaw);
  TEST_ASSERT_EQUAL_INT16(0x6660, snapshot.channels[2].busRaw);
  TEST_ASSERT_EQUAL_UINT16(6U, snapshot.totalInstructions);
  TEST_ASSERT_EQUAL_UINT8(5U, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_MASK_ENABLE, bus.readRegs[0]);
  for (uint8_t i = 0; i < bus.readRegCount; ++i) {
    TEST_ASSERT_NOT_EQUAL(cmd::REG_CH2_SHUNT, bus.readRegs[i]);
    TEST_ASSERT_NOT_EQUAL(cmd::REG_CH2_BUS, bus.readRegs[i]);
  }
}

void test_poll_single_shot_ready_step_reads_and_clears_mask_enable() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  TEST_ASSERT_TRUE(dev.startSingleShot(Mode::SHUNT_BUS_TRIG, true).inProgress());
  TEST_ASSERT_TRUE(dev.pollJob(bus.nowMs, 1).inProgress());

  bus.clearMaskEnableReadClearFlags = true;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    cmd::MASK_CF1 | cmd::MASK_WF2 | cmd::MASK_CVRF);
  bus.nowMs += 10;
  bus.clearReadLog();
  const uint32_t maskReadsBeforeReadyPoll = bus.maskReadCalls;

  Status st = dev.pollJob(bus.nowMs, 1);
  TEST_ASSERT_TRUE(st.inProgress());
  TEST_ASSERT_EQUAL_UINT8(0u, bus.readRegCount);
  bus.nowMs += 10;
  st = dev.pollJob(bus.nowMs, 1);
  TEST_ASSERT_TRUE(st.inProgress());
  TEST_ASSERT_EQUAL_UINT8(1u, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_MASK_ENABLE, bus.readRegs[0]);
  TEST_ASSERT_EQUAL_UINT32(maskReadsBeforeReadyPoll + 1u, bus.maskReadCalls);
  TEST_ASSERT_EQUAL_HEX16(0u, readFakeRegister(bus, cmd::REG_MASK_ENABLE));

  PollJobSnapshot snapshot;
  TEST_ASSERT_TRUE(dev.getPollJobSnapshot(snapshot).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(PollJobStage::READ_CHANNELS),
                          static_cast<uint8_t>(snapshot.stage));
  TEST_ASSERT_TRUE(snapshot.conversionStartMs != 0U);
  TEST_ASSERT_EQUAL_UINT8(1u, snapshot.lastInstructions);
  TEST_ASSERT_EQUAL_UINT16(2u, snapshot.totalInstructions);
}

void test_poll_single_shot_extends_uint32_time_across_wrap() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.nowMs = UINT32_MAX - 2U;
  TEST_ASSERT_TRUE(dev.startSingleShot(Mode::SHUNT_BUS_TRIG, true).inProgress());
  TEST_ASSERT_TRUE(dev.pollSingleShot(bus.nowMs, 1U).inProgress());
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  bus.clearReadLog();

  bus.nowMs += 5U;
  TEST_ASSERT_TRUE(dev.pollSingleShot(bus.nowMs, 1U).inProgress());
  TEST_ASSERT_EQUAL_UINT8(0U, bus.readRegCount);
  bus.nowMs += 10U;
  TEST_ASSERT_TRUE(dev.pollSingleShot(bus.nowMs, 1U).inProgress());
  TEST_ASSERT_EQUAL_UINT8(1U, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_MASK_ENABLE, bus.readRegs[0]);
  TEST_ASSERT_TRUE(dev.pollSingleShot(bus.nowMs, 6U).ok());
  TEST_ASSERT_TRUE(bus.nowMs < 32U);
}

void test_poll_continuous_read_uses_enabled_channel_registers_only() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.ch2Enable = false;
  cfg.mode = Mode::SHUNT_BUS_CONT;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x0100);
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x0200);
  writeFakeRegister(bus, cmd::REG_CH3_SHUNT, 0x0300);
  writeFakeRegister(bus, cmd::REG_CH3_BUS, 0x0400);
  bus.clearReadLog();

  TEST_ASSERT_TRUE(dev.startContinuousRead(false).inProgress());
  Status st = dev.pollContinuousRead(bus.nowMs, 2);
  TEST_ASSERT_TRUE(st.inProgress());
  PollJobSnapshot active{};
  TEST_ASSERT_TRUE(dev.getPollJobSnapshot(active).ok());
  TEST_ASSERT_EQUAL_UINT8(2U, active.nextChannel);
  TEST_ASSERT_EQUAL_UINT16(2U, active.totalInstructions);

  st = dev.pollContinuousRead(bus.nowMs, 8);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(4u, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH1_SHUNT, bus.readRegs[0]);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH1_BUS, bus.readRegs[1]);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH3_SHUNT, bus.readRegs[2]);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH3_BUS, bus.readRegs[3]);

  PollJobSnapshot snapshot;
  TEST_ASSERT_TRUE(dev.getPollJobSnapshot(snapshot).ok());
  TEST_ASSERT_TRUE(snapshot.complete);
  TEST_ASSERT_EQUAL_UINT16(4u, snapshot.totalInstructions);
  TEST_ASSERT_FALSE(snapshot.channels[1].channelEnabled);
}

void test_read_not_initialized() {
  INA3221::INA3221 dev;
  int16_t raw = 0;
  Status st = dev.readShuntRaw(Channel::CH1, raw);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::NOT_INITIALIZED), static_cast<uint8_t>(st.code));
}

// ============================================================================
// Configuration Tests
// ============================================================================

void test_set_mode() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setMode(Mode::SHUNT_TRIG);
  TEST_ASSERT_TRUE(st.inProgress());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_TRIG),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_TRUE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
}

void test_set_alternate_power_down_mode() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setMode(Mode::POWER_DOWN_ALT);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::POWER_DOWN_ALT),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CONFIG, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(0x7124, bus.lastWriteValue);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
}

void test_set_mode_rolls_back_cached_config_on_write_failure() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.writeStatus = Status::Error(Err::I2C_BUS, "forced write failure", -2);
  Status st = dev.setMode(Mode::BUS_CONT);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_BUS),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_FALSE(dev._conversionStarted);
}

void test_set_averaging() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setAveraging(Averaging::AVG_64);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_64),
                          static_cast<uint8_t>(dev.getAveraging()));
}

void test_set_averaging_rolls_back_cached_config_on_write_failure() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.writeStatus = Status::Error(Err::I2C_TIMEOUT, "forced write timeout", -3);
  Status st = dev.setAveraging(Averaging::AVG_1024);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1),
                          static_cast<uint8_t>(dev.getAveraging()));
}

void test_typed_config_setter_requires_matching_readback() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  bus.commitWrites = false;

  const uint32_t generationBefore = dev.profileGeneration();
  const Status st = dev.setAveraging(Averaging::AVG_64);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::PROFILE_MISMATCH),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1),
                          static_cast<uint8_t>(dev.getAveraging()));
  TEST_ASSERT_EQUAL_UINT32(generationBefore, dev.profileGeneration());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::DIRTY),
                          static_cast<uint8_t>(dev.measurementConfigState()));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
}

void test_definite_config_write_failure_preserves_legacy_conversion_state() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  const uint32_t startBefore = dev._conversionStartMs;
  const uint32_t delayBefore = dev._conversionReadyDelayMs;
  bus.writeStatus =
      Status::Error(Err::I2C_NACK_ADDR, "definite address NACK", -80);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_NACK_ADDR),
      static_cast<uint8_t>(dev.setAveraging(Averaging::AVG_4).code));
  TEST_ASSERT_TRUE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(startBefore, dev._conversionStartMs);
  TEST_ASSERT_EQUAL_UINT32(delayBefore, dev._conversionReadyDelayMs);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::APPLIED),
                          static_cast<uint8_t>(dev.measurementConfigState()));

  bus.writeStatus = Status::Ok();
  bus.nowMs += 20U;
  bool ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_TRUE(dev._conversionReady);

  bus.writeStatus =
      Status::Error(Err::DEVICE_NOT_FOUND, "definite missing device", -81);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::DEVICE_NOT_FOUND),
      static_cast<uint8_t>(dev.setAveraging(Averaging::AVG_16).code));
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_TRUE(dev._conversionReady);
}

void test_ambiguous_write_config_clears_legacy_conversion_state() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  bus.writeStatus =
      Status::Error(Err::I2C_TIMEOUT, "ambiguous raw config timeout", -83);
  const uint16_t rawTriggered = dev._buildConfigRegister(dev.deviceProfile());
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_TIMEOUT),
      static_cast<uint8_t>(dev.writeConfig(rawTriggered).code));
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionStartMs);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionReadyDelayMs);
}

void test_generic_config_write_clears_only_when_it_can_take_effect() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  const uint16_t rawTriggered = dev._buildConfigRegister(dev.deviceProfile());

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_TRUE(dev.writeRegister16(cmd::REG_CONFIG, rawTriggered).ok());
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionStartMs);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionReadyDelayMs);

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.writeStatus =
      Status::Error(Err::I2C_TIMEOUT, "ambiguous generic timeout", -84);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_TIMEOUT),
      static_cast<uint8_t>(
          dev.writeRegister16(cmd::REG_CONFIG, rawTriggered).code));
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionStartMs);
  TEST_ASSERT_EQUAL_UINT32(0U, dev._conversionReadyDelayMs);

  bus.writeStatus = Status::Ok();
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  const uint32_t startBefore = dev._conversionStartMs;
  const uint32_t delayBefore = dev._conversionReadyDelayMs;
  bus.writeStatus =
      Status::Error(Err::I2C_NACK_ADDR, "definite generic NACK", -85);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_NACK_ADDR),
      static_cast<uint8_t>(
          dev.writeRegister16(cmd::REG_CONFIG, rawTriggered).code));
  TEST_ASSERT_TRUE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT32(startBefore, dev._conversionStartMs);
  TEST_ASSERT_EQUAL_UINT32(delayBefore, dev._conversionReadyDelayMs);
}

void test_typed_alert_setter_requires_matching_readback() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  bus.commitWrites = false;

  const int32_t prior =
      dev.deviceProfile().alerts.criticalLimitMicroVolts[0];
  const uint32_t generationBefore = dev.profileGeneration();
  const Status st = dev.setCriticalAlertLimit(Channel::CH1, 0x0190);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::PROFILE_MISMATCH),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_INT32(
      prior, dev.deviceProfile().alerts.criticalLimitMicroVolts[0]);
  TEST_ASSERT_EQUAL_UINT32(generationBefore, dev.profileGeneration());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::DIRTY),
                          static_cast<uint8_t>(dev.alertConfigState()));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
}

void test_legacy_conversion_can_be_cancelled_or_abandoned_for_recovery() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::INVALID_PARAM),
      static_cast<uint8_t>(dev.startReconcile(0U, UINT64_MAX).code));
  TEST_ASSERT_TRUE(dev._conversionStarted);
  const uint32_t callsBeforeCancel = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_TRUE(dev.cancelConversion().ok());
  TEST_ASSERT_EQUAL_UINT32(callsBeforeCancel, bus.readCalls + bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::NO_ACTIVE_JOB),
      static_cast<uint8_t>(dev.cancelConversion().code));

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_TRUE(dev.recover().ok());
  TEST_ASSERT_FALSE(dev._conversionStarted);

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_TRUE(dev.powerDown().ok());
  TEST_ASSERT_FALSE(dev._conversionStarted);
}

void test_successful_rebind_discards_active_legacy_conversion_bus_silently() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  TransportConfig transport{};
  DeviceProfile profile{};
  TEST_ASSERT_TRUE(
      INA3221::INA3221::_legacyToContracts(cfg, transport, profile).ok());
  const uint32_t callsBefore = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_TRUE(dev.bind(transport, profile).ok());
  TEST_ASSERT_EQUAL_UINT32(callsBefore, bus.readCalls + bus.writeCalls);
  TEST_ASSERT_TRUE(dev.isBound());
  TEST_ASSERT_FALSE(dev.isInitialized());
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
}

void test_owner_admission_discards_completed_legacy_ready_evidence() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.nowMs += 20U;
  bool ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  TEST_ASSERT_TRUE(dev._conversionReady);

  DeviceProfile changed = dev.deviceProfile();
  changed.averaging = Averaging::AVG_4;
  TEST_ASSERT_TRUE(
      dev.startApplyProfile(changed, 91U, UINT64_MAX).inProgress());
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  PollContext context{};
  context.nowMs = bus.nowMs;
  context.deadlineMs = UINT64_MAX;
  context.transferTimeoutMs = 10U;
  context.maxTransfers = 33U;
  TEST_ASSERT_TRUE(dev.pollJob(context).ok());
  JobResult result{};
  TEST_ASSERT_TRUE(dev.takeJobResult(result).ok());

  const uint32_t readsBefore = bus.readCalls;
  int16_t raw = 0;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::CONVERSION_NOT_READY),
      static_cast<uint8_t>(dev.readShuntRaw(Channel::CH1, raw).code));
  TEST_ASSERT_EQUAL_UINT32(readsBefore, bus.readCalls);
}

void test_shunt_sum_rejects_bus_only_modes_without_i2c() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, false).ok());

  TEST_ASSERT_TRUE(dev.setMode(Mode::BUS_CONT).ok());
  uint32_t readsBefore = bus.readCalls;
  int16_t raw = 0;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::INVALID_CONFIG),
      static_cast<uint8_t>(dev.readShuntSumRaw(raw).code));
  TEST_ASSERT_EQUAL_UINT32(readsBefore, bus.readCalls);

  TEST_ASSERT_TRUE(dev.setMode(Mode::BUS_TRIG).inProgress());
  readsBefore = bus.readCalls;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::INVALID_CONFIG),
      static_cast<uint8_t>(dev.readShuntSumRaw(raw).code));
  TEST_ASSERT_EQUAL_UINT32(readsBefore, bus.readCalls);
}

void test_failed_config_write_marks_hardware_config_dirty_and_recover_clears() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());

  bus.writeStatus = Status::Error(Err::I2C_TIMEOUT, "forced config timeout", -31);
  Status st = dev.setAveraging(Averaging::AVG_1024);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1),
                          static_cast<uint8_t>(dev.getAveraging()));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(cmd::REG_CONFIG, dev.hardwareConfigDirtyStatus().detail);

  SettingsSnapshot snap;
  TEST_ASSERT_TRUE(dev.getSettings(snap).ok());
  TEST_ASSERT_TRUE(snap.hardwareConfigDirty);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(snap.hardwareConfigDirtyStatus.code));

  bus.writeStatus = Status::Ok();
  TEST_ASSERT_TRUE(dev.recover().ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::OK),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
}

void test_set_channel_enable() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setChannelEnable(Channel::CH2, false);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_FALSE(dev.getChannelEnable(Channel::CH2));
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH1));
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH3));
}

void test_set_channel_enable_rejects_disabling_last_active_channel() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.ch2Enable = false;
  cfg.ch3Enable = false;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  Status st = dev.setChannelEnable(Channel::CH1, false);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH1));
}

void test_set_shunt_resistance() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setShuntResistance(Channel::CH1, 0.05f);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.05f, dev.getShuntResistance(Channel::CH1));
}

void test_set_shunt_resistance_requires_begin() {
  INA3221::INA3221 dev;
  Status st = dev.setShuntResistance(Channel::CH1, 0.05f);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::NOT_INITIALIZED),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.1f, dev.getShuntResistance(Channel::CH1));
}

void test_set_shunt_resistance_rejects_zero() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setShuntResistance(Channel::CH1, 0.0f);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));
}

void test_set_shunt_resistance_rejects_nan() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.setShuntResistance(Channel::CH1,
                                     std::numeric_limits<float>::quiet_NaN());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM),
                          static_cast<uint8_t>(st.code));
}

void test_mask_enable_cache_survives_config_writes() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, true).ok());
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_SCC3, dev._maskEnableWritableCache);

  TEST_ASSERT_TRUE(dev.setAveraging(Averaging::AVG_4).ok());
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_SCC3, dev._maskEnableWritableCache);

  TEST_ASSERT_TRUE(dev.setAlertLatchEnable(true, false).ok());
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_MASK_ENABLE, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_SCC3 | cmd::MASK_WEN,
                          bus.lastWriteValue);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_SCC3 | cmd::MASK_WEN,
                          dev._maskEnableWritableCache);
}

void test_typed_mask_enable_setters_preserve_observed_conversion_ready() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.preserveMaskEnableReadOnlyBitsOnWrite = true;
  bus.clearMaskEnableReadClearFlags = true;

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.nowMs += 20U;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  const uint32_t callsBeforeSummation = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, false).ok());
  TEST_ASSERT_EQUAL_UINT32(callsBeforeSummation + 3U,
                          bus.readCalls + bus.writeCalls);

  const uint32_t maskReadsAfterSummation = bus.maskReadCalls;
  bool ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterSummation, bus.maskReadCalls);
  float shuntMilliVolts = 0.0f;
  TEST_ASSERT_TRUE(dev.readShuntVoltage(Channel::CH1, shuntMilliVolts).ok());
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterSummation, bus.maskReadCalls);

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.nowMs += 20U;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    cmd::MASK_SCC1 | cmd::MASK_CVRF);
  const uint32_t callsBeforeLatch = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_TRUE(dev.setAlertLatchEnable(true, false).ok());
  TEST_ASSERT_EQUAL_UINT32(callsBeforeLatch + 3U,
                          bus.readCalls + bus.writeCalls);

  const uint32_t maskReadsAfterLatch = bus.maskReadCalls;
  ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterLatch, bus.maskReadCalls);
}

void test_raw_mask_enable_read_preserves_observed_conversion_ready() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  bus.clearMaskEnableReadClearFlags = true;

  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.nowMs += 20U;
  const uint16_t observed = cmd::MASK_CVRF | cmd::MASK_CF1 | cmd::MASK_TCF;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, observed);
  uint16_t raw = 0;
  TEST_ASSERT_TRUE(dev.readRegister16(cmd::REG_MASK_ENABLE, raw).ok());
  TEST_ASSERT_EQUAL_HEX16(observed, raw);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_TCF,
                          readFakeRegister(bus, cmd::REG_MASK_ENABLE));

  const uint32_t maskReadsAfterObservation = bus.maskReadCalls;
  bool ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  float shuntMilliVolts = 0.0f;
  TEST_ASSERT_TRUE(dev.readShuntVoltage(Channel::CH1, shuntMilliVolts).ok());
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterObservation, bus.maskReadCalls);

  AlertSnapshot retained{};
  TEST_ASSERT_TRUE(dev.takeAlertEvents(retained).ok());
  TEST_ASSERT_BITS_HIGH(cmd::MASK_CVRF | cmd::MASK_CF1, retained.events);
}

void test_mask_enable_setter_retains_prior_events_before_write_failure() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  bus.nowMs += 20U;
  bus.clearMaskEnableReadClearFlags = true;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    cmd::MASK_CVRF | cmd::MASK_CF1 | cmd::MASK_TCF);
  bus.writeStatus = Status::Error(Err::I2C_NACK_ADDR, "address NACK");

  const uint32_t readsBefore = bus.readCalls;
  const uint32_t writesBefore = bus.writeCalls;
  const uint32_t generationBefore = dev.profileGeneration();
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_NACK_ADDR),
      static_cast<uint8_t>(dev.setSummationChannels(true, false, false).code));
  TEST_ASSERT_EQUAL_UINT32(readsBefore + 1U, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(writesBefore + 1U, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT8(0U, dev.deviceProfile().alerts.summationChannels);
  TEST_ASSERT_EQUAL_UINT32(generationBefore, dev.profileGeneration());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::APPLIED),
                          static_cast<uint8_t>(dev.alertConfigState()));

  bool ready = false;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_TRUE(ready);
  TEST_ASSERT_EQUAL_UINT32(readsBefore + 1U, bus.readCalls);
  AlertSnapshot retained{};
  TEST_ASSERT_TRUE(dev.takeAlertEvents(retained).ok());
  TEST_ASSERT_BITS_HIGH(cmd::MASK_CVRF | cmd::MASK_CF1, retained.events);
}

void test_mask_enable_setter_failed_pre_read_prevents_write() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  bus.readStatus = Status::Error(Err::I2C_TIMEOUT, "failed flag observation");
  const uint32_t writesBefore = bus.writeCalls;
  const uint32_t generationBefore = dev.profileGeneration();

  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::I2C_TIMEOUT),
      static_cast<uint8_t>(dev.setAlertLatchEnable(true, false).code));
  TEST_ASSERT_EQUAL_UINT32(writesBefore, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(generationBefore, dev.profileGeneration());
  TEST_ASSERT_FALSE(dev.deviceProfile().alerts.warningLatch);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::APPLIED),
                          static_cast<uint8_t>(dev.alertConfigState()));
  AlertSnapshot retained{};
  TEST_ASSERT_TRUE(dev.peekAlertEvents(retained).ok());
  TEST_ASSERT_TRUE(retained.evidenceUncertain);
}

void test_poll_apply_mask_enable_respects_budget_and_completes_profile_apply() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  const uint32_t writesAfterBegin = bus.writeCalls;

  Status st = dev.startApplyMaskEnable(cmd::MASK_SCC1 | cmd::MASK_WEN |
                                       cmd::MASK_CF1);
  TEST_ASSERT_TRUE(st.inProgress());

  st = dev.pollApplyMaskEnable(bus.nowMs, 0);
  TEST_ASSERT_TRUE(st.inProgress());
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin, bus.writeCalls);

  st = dev.pollApplyMaskEnable(bus.nowMs, 1);
  TEST_ASSERT_TRUE(st.inProgress());
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin, bus.writeCalls);

  st = dev.pollApplyMaskEnable(bus.nowMs, 64);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin + 1u, bus.writeCalls);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_MASK_ENABLE, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_WEN, bus.lastWriteValue);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_SCC1 | cmd::MASK_WEN,
                          dev._maskEnableWritableCache);

  PollJobSnapshot snapshot;
  TEST_ASSERT_TRUE(dev.getPollJobSnapshot(snapshot).ok());
  TEST_ASSERT_TRUE(snapshot.complete);
  TEST_ASSERT_GREATER_THAN_UINT8(0u, snapshot.lastInstructions);
  TEST_ASSERT_GREATER_THAN_UINT16(1u, snapshot.totalInstructions);
}

void test_failed_mask_enable_write_marks_hardware_config_dirty() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.writeStatus = Status::Error(Err::I2C_BUS, "forced mask write failure", -32);
  Status st = dev.setSummationChannels(true, false, true);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_BUS),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(cmd::REG_MASK_ENABLE,
                          dev.hardwareConfigDirtyStatus().detail);
  TEST_ASSERT_EQUAL_HEX16(0u, dev._maskEnableWritableCache);
}

void test_raw_cached_register_write_and_reset_remain_dirty_until_recover() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());

  Status st = dev.writeRegister16(cmd::REG_MASK_ENABLE, cmd::MASK_SCC1);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(cmd::REG_MASK_ENABLE,
                          dev.hardwareConfigDirtyStatus().detail);
  TEST_ASSERT_EQUAL_HEX16(0u, dev._maskEnableWritableCache);

  TEST_ASSERT_TRUE(dev.softReset().ok());
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(cmd::REG_CONFIG,
                          dev.hardwareConfigDirtyStatus().detail);

  TEST_ASSERT_TRUE(dev.recover().ok());
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
}

void test_write_config_with_reset_bit_syncs_cached_defaults() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(dev.setAveraging(Averaging::AVG_64).ok());
  TEST_ASSERT_TRUE(dev.setChannelEnable(Channel::CH2, false).ok());
  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, false).ok());

  Status st = dev.writeConfig(cmd::MASK_RST);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CONFIG, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_RST, bus.lastWriteValue);
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH1));
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH2));
  TEST_ASSERT_TRUE(dev.getChannelEnable(Channel::CH3));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1),
                          static_cast<uint8_t>(dev.getAveraging()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_1100US),
                          static_cast<uint8_t>(dev.getVBusConvTime()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_1100US),
                          static_cast<uint8_t>(dev.getVShuntConvTime()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_HEX16(0u, dev._maskEnableWritableCache);

  SettingsSnapshot snapshot{};
  TEST_ASSERT_TRUE(dev.getSettings(snapshot).ok());
  TEST_ASSERT_TRUE(snapshot.ch1Enable);
  TEST_ASSERT_TRUE(snapshot.ch2Enable);
  TEST_ASSERT_TRUE(snapshot.ch3Enable);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_1),
                          static_cast<uint8_t>(snapshot.averaging));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(snapshot.mode));
}

void test_raw_config_view_survives_host_updates_and_drives_readiness() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint16_t rawTriggered = static_cast<uint16_t>(
      cmd::MASK_CH1EN |
      (static_cast<uint16_t>(Averaging::AVG_4) << cmd::BIT_AVG) |
      (static_cast<uint16_t>(ConvTime::CT_204US) << cmd::BIT_VBUSCT) |
      (static_cast<uint16_t>(ConvTime::CT_332US) << cmd::BIT_VSHCT) |
      static_cast<uint16_t>(Mode::SHUNT_BUS_TRIG));
  TEST_ASSERT_TRUE(dev.writeConfig(rawTriggered).ok());
  TEST_ASSERT_TRUE(dev.setShuntResistance(Channel::CH1, 0.2f).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_TRIG),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Averaging::AVG_4),
                          static_cast<uint8_t>(dev.getAveraging()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_204US),
                          static_cast<uint8_t>(dev.getVBusConvTime()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(ConvTime::CT_332US),
                          static_cast<uint8_t>(dev.getVShuntConvTime()));

  SettingsSnapshot snapshot{};
  TEST_ASSERT_TRUE(dev.getSettings(snapshot).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.getMode()),
                          static_cast<uint8_t>(snapshot.mode));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.getAveraging()),
                          static_cast<uint8_t>(snapshot.averaging));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.getVBusConvTime()),
                          static_cast<uint8_t>(snapshot.vBusCt));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dev.getVShuntConvTime()),
                          static_cast<uint8_t>(snapshot.vShCt));
  TEST_ASSERT_FLOAT_WITHIN(0.000001f, dev.getShuntResistance(Channel::CH1),
                           snapshot.shuntResistance[0]);

  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF);
  bus.nowMs += 20U;
  const uint32_t readsBeforeTick = bus.readCalls;
  TEST_ASSERT_TRUE(dev.tickStatus(bus.nowMs).ok());
  TEST_ASSERT_EQUAL_UINT32(readsBeforeTick + 1U, bus.readCalls);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_TRUE(dev._conversionReady);

  TEST_ASSERT_TRUE(dev.writeConfig(rawTriggered).ok());
  bus.nowMs += 20U;
  AlertFlags flags{};
  TEST_ASSERT_TRUE(dev.readAlertFlags(flags).ok());
  TEST_ASSERT_TRUE(flags.conversionReady);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_TRUE(dev._conversionReady);
}

void test_start_conversion_restores_desired_view_and_delay_gate() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  const uint16_t rawContinuous = static_cast<uint16_t>(
      cmd::MASK_CH1EN | cmd::MASK_CH2EN | cmd::MASK_CH3EN |
      (static_cast<uint16_t>(ConvTime::CT_1100US) << cmd::BIT_VBUSCT) |
      (static_cast<uint16_t>(ConvTime::CT_1100US) << cmd::BIT_VSHCT) |
      static_cast<uint16_t>(Mode::SHUNT_BUS_CONT));
  TEST_ASSERT_TRUE(dev.writeConfig(rawContinuous).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_TRIG),
                          static_cast<uint8_t>(dev.getMode()));

  const uint32_t readsBeforeReady = bus.readCalls;
  bool ready = true;
  TEST_ASSERT_TRUE(dev.readConversionReady(ready).ok());
  TEST_ASSERT_FALSE(ready);
  TEST_ASSERT_EQUAL_UINT32(readsBeforeReady, bus.readCalls);
}

void test_ambiguous_reset_preserves_observed_mask_enable_cache() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(dev.setSummationChannels(true, false, true).ok());
  const uint16_t cacheBefore = dev._maskEnableWritableCache;

  bus.writeStatus =
      Status::Error(Err::I2C_TIMEOUT, "ambiguous reset timeout", -82);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(dev.softReset().code));
  TEST_ASSERT_EQUAL_HEX16(cacheBefore, dev._maskEnableWritableCache);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::UNKNOWN),
                          static_cast<uint8_t>(dev.alertConfigState()));
}

void test_managed_setter_preserves_prior_dirty_diagnostic() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  TEST_ASSERT_TRUE(
      dev.writeRegister16(cmd::REG_CH1_CRIT_LIMIT, 0x0190U).ok());
  const Status dirtyBefore = dev.hardwareConfigDirtyStatus();
  TEST_ASSERT_EQUAL_INT32(cmd::REG_CH1_CRIT_LIMIT, dirtyBefore.detail);

  TEST_ASSERT_TRUE(dev.setWarningAlertLimit(Channel::CH2, 0x0320).ok());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::UNKNOWN),
                          static_cast<uint8_t>(dev.alertConfigState()));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(dirtyBefore.code),
                          static_cast<uint8_t>(
                              dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(dirtyBefore.detail,
                          dev.hardwareConfigDirtyStatus().detail);
}

void test_soft_reset_preserves_real_retained_alert_evidence() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_TCF));
  AlertFlags flags{};
  TEST_ASSERT_TRUE(dev.readAlertFlags(flags).ok());

  AlertSnapshot before{};
  TEST_ASSERT_TRUE(dev.peekAlertEvents(before).ok());
  TEST_ASSERT_BITS_HIGH(cmd::MASK_CF1, before.events);
  TEST_ASSERT_TRUE(before.timingControl);
  TEST_ASSERT_FALSE(before.timingControlFault);

  TEST_ASSERT_TRUE(dev.softReset().ok());
  AlertSnapshot after{};
  TEST_ASSERT_TRUE(dev.peekAlertEvents(after).ok());
  TEST_ASSERT_EQUAL_HEX16(before.raw, after.raw);
  TEST_ASSERT_EQUAL_HEX16(before.events, after.events);
  TEST_ASSERT_EQUAL(before.timingControl, after.timingControl);
  TEST_ASSERT_EQUAL(before.timingControlFault, after.timingControlFault);
}

void test_alert_limit_writes_clear_reserved_bits() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint32_t operationsBefore = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_TRUE(dev.setCriticalAlertLimit(Channel::CH1, static_cast<int16_t>(0x1237)).ok());
  TEST_ASSERT_EQUAL_UINT32(operationsBefore + 2U,
                           bus.readCalls + bus.writeCalls);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH1_CRIT_LIMIT, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(0x1230, bus.lastWriteValue);

  TEST_ASSERT_TRUE(dev.setWarningAlertLimit(Channel::CH2, static_cast<int16_t>(0xC187)).ok());
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH2_WARN_LIMIT, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(0xC180, bus.lastWriteValue);

  TEST_ASSERT_TRUE(dev.setShuntSumLimit(static_cast<int16_t>(0x1235)).ok());
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_SHUNT_SUM_LIMIT, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(0x1234, bus.lastWriteValue);

  const uint32_t writesBeforeInvalidLimit = bus.writeCalls;
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::OUT_OF_RANGE),
                          static_cast<uint8_t>(dev.setPowerValidUpperLimit(
                              static_cast<int16_t>(0xFFFF)).code));
  TEST_ASSERT_EQUAL_UINT32(writesBeforeInvalidLimit, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(AppliedConfigState::APPLIED),
                          static_cast<uint8_t>(dev.alertConfigState()));
  TEST_ASSERT_FALSE(dev.hardwareConfigDirty());
}

// ============================================================================
// Utility Tests
// ============================================================================

void test_shunt_raw_to_mv() {
  // 0x0190 = 400 -> 400 >> 3 = 50 -> 50 * 0.04 = 2.0 mV
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, INA3221::INA3221::shuntRawToMv(0x0190));
}

void test_bus_raw_to_volts() {
  // 0x1770 = 6000 -> 6000 >> 3 = 750 -> 750 * 0.008 = 6.0 V
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 6.0f, INA3221::INA3221::busRawToVolts(0x1770));
}

void test_bus_raw_to_volts_boundaries() {
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 32.76f,
                           INA3221::INA3221::busRawToVolts(0x7FF8));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -0.008f,
                           INA3221::INA3221::busRawToVolts(-8));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, -32.768f,
                           INA3221::INA3221::busRawToVolts(
                               std::numeric_limits<int16_t>::min()));
}

void test_mv_to_shunt_raw() {
  // 2.0 mV -> 2.0 / 0.04 = 50 -> 50 << 3 = 400 = 0x0190
  TEST_ASSERT_EQUAL_INT16(0x0190, INA3221::INA3221::mvToShuntRaw(2.0f));
}

void test_volts_to_bus_raw() {
  // 6.0 V -> 6.0 / 0.008 = 750 -> 750 << 3 = 6000 = 0x1770
  TEST_ASSERT_EQUAL_INT16(0x1770, INA3221::INA3221::voltsToBusRaw(6.0f));
}

void test_volts_to_bus_raw_boundaries() {
  TEST_ASSERT_EQUAL_INT16(0x7FF8, INA3221::INA3221::voltsToBusRaw(32.76f));
  TEST_ASSERT_EQUAL_INT16(-8, INA3221::INA3221::voltsToBusRaw(-0.008f));
  TEST_ASSERT_EQUAL_INT16(std::numeric_limits<int16_t>::min(),
                          INA3221::INA3221::voltsToBusRaw(-32.768f));
  TEST_ASSERT_EQUAL_INT16(0x7FF8, INA3221::INA3221::voltsToBusRaw(40.0f));
  TEST_ASSERT_EQUAL_INT16(std::numeric_limits<int16_t>::min(),
                          INA3221::INA3221::voltsToBusRaw(-40.0f));
  TEST_ASSERT_EQUAL_INT16(0x7FF8,
                          INA3221::INA3221::voltsToBusRaw(
                              std::numeric_limits<float>::max()));
  TEST_ASSERT_EQUAL_INT16(std::numeric_limits<int16_t>::min(),
                          INA3221::INA3221::voltsToBusRaw(
                              std::numeric_limits<float>::lowest()));
  TEST_ASSERT_EQUAL_INT16(0x7FF8,
                          INA3221::INA3221::mvToShuntRaw(
                              std::numeric_limits<float>::max()));
  TEST_ASSERT_EQUAL_INT16(std::numeric_limits<int16_t>::min(),
                          INA3221::INA3221::mvToShuntRaw(
                              std::numeric_limits<float>::lowest()));
}

void test_conversion_time_us() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  // Default: SHUNT_BUS_CONT, vBusCt=CT_1100US, vShCt=CT_1100US
  // convTimeUs = 1100 + 1100 = 2200
  TEST_ASSERT_EQUAL_UINT32(2200u, dev.getConversionTimeUs());
}

void test_cycle_time_us() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  // All 3 channels enabled, each takes 2200 us
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_EQUAL_UINT32(6600u, dev.getCycleTimeUs());
}

void test_cycle_time_includes_averaging() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.averaging = Averaging::AVG_1024;
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  TEST_ASSERT_EQUAL_UINT32(2200u, dev.getConversionTimeUs());
  TEST_ASSERT_EQUAL_UINT32(6758400u, dev.getCycleTimeUs());
}

void test_start_conversion_rejects_power_down_mode() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::POWER_DOWN;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  Status st = dev.startConversion();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_CONFIG),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_FALSE(dev._conversionStarted);
}

void test_tick_before_conversion_delay_preserves_alert_flags() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());
  TEST_ASSERT_TRUE(dev._conversionStarted);
  TEST_ASSERT_FALSE(dev._conversionReady);

  bus.clearMaskEnableReadClearFlags = true;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    cmd::MASK_CF1 | cmd::MASK_WF2 | cmd::MASK_CVRF);
  const uint32_t readsAfterBegin = bus.readCalls;
  const uint32_t maskReadsAfterBegin = bus.maskReadCalls;

  dev.tick(bus.nowMs);
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterBegin, bus.maskReadCalls);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_HEX16(cmd::MASK_CF1 | cmd::MASK_WF2 | cmd::MASK_CVRF,
                          readFakeRegister(bus, cmd::REG_MASK_ENABLE));
}

void test_tick_after_conversion_delay_reads_and_clears_alert_flags() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  bus.clearMaskEnableReadClearFlags = true;
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE,
                    cmd::MASK_CF1 | cmd::MASK_WF2 | cmd::MASK_CVRF);
  const uint32_t readsAfterBegin = bus.readCalls;
  const uint32_t maskReadsAfterBegin = bus.maskReadCalls;

  bus.nowMs += 20;
  dev.tick(bus.nowMs);
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin + 1u, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(maskReadsAfterBegin + 1u, bus.maskReadCalls);
  TEST_ASSERT_FALSE(dev._conversionStarted);
  TEST_ASSERT_TRUE(dev._conversionReady);
  TEST_ASSERT_EQUAL_HEX16(0u, readFakeRegister(bus, cmd::REG_MASK_ENABLE));
}

void test_read_conversion_ready_propagates_i2c_error() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  bus.nowMs += 10;
  bus.readStatus = Status::Error(Err::I2C_TIMEOUT, "forced ready timeout", -4);
  bool ready = true;
  Status st = dev.readConversionReady(ready);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_FALSE(ready);
}

void test_tick_status_propagates_i2c_error_after_delay_gate() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  TEST_ASSERT_TRUE(dev.startConversion().inProgress());

  bus.nowMs += 10;
  bus.readStatus = Status::Error(Err::I2C_TIMEOUT, "forced tick timeout", -40);
  Status st = dev.tickStatus(bus.nowMs);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_INT32(-40, st.detail);
  TEST_ASSERT_FALSE(dev._conversionReady);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_TIMEOUT),
                          static_cast<uint8_t>(dev.lastError().code));
}

namespace {

constexpr ChannelMeasurement kSentinel = {-11.0f, -22.0f, -33.0f, -44.0f};
constexpr QuantityMask kShuntAndCurrent =
    static_cast<QuantityMask>(Quantity::SHUNT) | static_cast<QuantityMask>(Quantity::CURRENT);

Config blockingConfig(FakeBus& bus, Mode mode = Mode::SHUNT_BUS_CONT) {
  Config cfg = makeConfig(bus);
  cfg.ch2Enable = false;
  cfg.ch3Enable = false;
  cfg.mode = mode;
  if (mode == Mode::SHUNT_BUS_TRIG) bus.advanceOnYieldMs = 1U;
  return cfg;
}

void assertMeasurement(const ChannelMeasurement& expected, const ChannelMeasurement& actual) {
  TEST_ASSERT_EQUAL_FLOAT(expected.shuntVoltage_mV, actual.shuntVoltage_mV);
  TEST_ASSERT_EQUAL_FLOAT(expected.busVoltage_V, actual.busVoltage_V);
  TEST_ASSERT_EQUAL_FLOAT(expected.current_mA, actual.current_mA);
  TEST_ASSERT_EQUAL_FLOAT(expected.power_mW, actual.power_mW);
}

void assertBlockingRejected(INA3221::INA3221& dev, FakeBus& bus, Err expected,
                            ChannelMask requested = CHANNEL_1,
                            uint32_t timeoutMs = INA3221::INA3221::AUTO_BLOCKING_TIMEOUT_MS) {
  ChannelMeasurement ch1 = kSentinel;
  ChannelMeasurement ch2 = kSentinel;
  const uint32_t reads = bus.readCalls;
  const uint32_t writes = bus.writeCalls;
  const uint32_t maskReads = bus.maskReadCalls;
  const uint32_t successes = dev.totalSuccess();
  const uint32_t failures = dev.totalFailures();
  const Status st = dev.readBlocking((requested & CHANNEL_1) ? &ch1 : nullptr,
                                     (requested & CHANNEL_2) ? &ch2 : nullptr,
                                     nullptr, timeoutMs);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(expected), static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(reads, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(writes, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(maskReads, bus.maskReadCalls);
  TEST_ASSERT_EQUAL_UINT32(successes, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(failures, dev.totalFailures());
  assertMeasurement(kSentinel, ch1);
  assertMeasurement(kSentinel, ch2);
}

}  // namespace

void test_read_blocking_explicit_deadline_requires_clock() {
  for (bool allChannels : {false, true}) {
    FakeBus bus;
    INA3221::INA3221 dev;
    Config cfg = blockingConfig(bus);
    cfg.ch2Enable = cfg.ch3Enable = allChannels;
    cfg.nowMs = nullptr;
    TEST_ASSERT_TRUE(dev.begin(cfg).ok());
    bus.clearReadLog();
    bus.chargeReadTimeout = true;
    assertBlockingRejected(dev, bus, Err::INVALID_CONFIG, CHANNEL_1, 1U);
    assertBlockingRejected(dev, bus, Err::INVALID_CONFIG, CHANNEL_1, 100U);
    TEST_ASSERT_EQUAL_UINT32(0U, bus.chargedMs);
    assertBlockingRejected(dev, bus, Err::INVALID_PARAM, CHANNEL_1, 0U);
    assertBlockingRejected(dev, bus, Err::INVALID_PARAM, CHANNEL_1, INT32_MAX + 1U);
  }
}

void test_read_blocking_automatic_clockless_continuous_only() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = blockingConfig(bus);
  cfg.nowMs = nullptr;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  ChannelMeasurement m = kSentinel;
  TEST_ASSERT_TRUE(dev.readBlocking(&m).ok());
  assertMeasurement(ChannelMeasurement{}, m);
  TEST_ASSERT_TRUE(dev.readBlocking(&m, nullptr, nullptr,
                                   INA3221::INA3221::AUTO_BLOCKING_TIMEOUT_MS).ok());
  SampleBatch batch{};
  TEST_ASSERT_TRUE(dev.peekLastSample(batch).ok());
  TEST_ASSERT_EQUAL_UINT64(0U, batch.captureUptimeMs);
  dev.end();
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  assertBlockingRejected(dev, bus, Err::INVALID_CONFIG);
  const uint32_t reads = bus.readCalls;
  const uint32_t writes = bus.writeCalls;
  const uint32_t maskReads = bus.maskReadCalls;
  m = kSentinel;
  TEST_ASSERT_TRUE(dev.readBlocking(&m).code == Err::INVALID_CONFIG);
  assertMeasurement(kSentinel, m);
  TEST_ASSERT_EQUAL_UINT32(reads, bus.readCalls);
  TEST_ASSERT_EQUAL_UINT32(writes, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(maskReads, bus.maskReadCalls);
  assertBlockingRejected(dev, bus, Err::INVALID_CONFIG, CHANNEL_1, 100U);
  assertBlockingRejected(dev, bus, Err::INVALID_PARAM, CHANNEL_1, 0U);
}

void test_read_blocking_elapsed_budget_stops_before_second_read() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus)).ok());
  bus.clearReadLog();
  bus.chargeReadTimeout = true;
  ChannelMeasurement m = kSentinel;
  const Status st = dev.readBlocking(&m, nullptr, nullptr, 1U);
  TEST_ASSERT_TRUE(st.code == Err::DEADLINE_EXPIRED);
  TEST_ASSERT_EQUAL_UINT8(1U, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH1_SHUNT, bus.readRegs[0]);
  TEST_ASSERT_EQUAL_UINT32(1U, bus.readTimeouts[0]);
  TEST_ASSERT_EQUAL_UINT32(1U, bus.chargedMs);
  assertMeasurement(kSentinel, m);

  TEST_ASSERT_TRUE(dev.readBlocking(&m, nullptr, nullptr, INT32_MAX).ok());
  TEST_ASSERT_EQUAL_UINT8(3U, bus.readRegCount);
  TEST_ASSERT_EQUAL_HEX8(cmd::REG_CH1_BUS, bus.readRegs[2]);
  TEST_ASSERT_EQUAL_UINT32(10U, bus.readTimeouts[1]);
  TEST_ASSERT_EQUAL_UINT32(10U, bus.readTimeouts[2]);
  TEST_ASSERT_EQUAL_UINT32(21U, bus.chargedMs);

  bus.clearReadLog();
  const uint32_t before = bus.chargedMs;
  TEST_ASSERT_TRUE(dev.readBlocking(&m, nullptr, nullptr, 11U).ok());
  TEST_ASSERT_EQUAL_UINT8(2U, bus.readRegCount);
  TEST_ASSERT_EQUAL_UINT32(10U, bus.readTimeouts[0]);
  TEST_ASSERT_EQUAL_UINT32(1U, bus.readTimeouts[1]);
  TEST_ASSERT_EQUAL_UINT32(11U, bus.chargedMs - before);
}

void test_read_blocking_disabled_requests_are_bus_silent() {
  for (Mode mode : {Mode::SHUNT_BUS_CONT, Mode::SHUNT_BUS_TRIG}) {
    FakeBus bus;
    INA3221::INA3221 dev;
    TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus, mode)).ok());
    assertBlockingRejected(dev, bus, Err::INVALID_CONFIG, CHANNEL_2);
    assertBlockingRejected(dev, bus, Err::INVALID_CONFIG, CHANNEL_1 | CHANNEL_2);
    SampleBatch batch{};
    TEST_ASSERT_TRUE(dev.peekLastSample(batch).code == Err::NO_RESULT);
  }
}

void test_read_blocking_requires_both_quantities_without_restricting_owner() {
  for (Mode mode : {Mode::SHUNT_CONT, Mode::BUS_CONT, Mode::SHUNT_TRIG,
                    Mode::BUS_TRIG, Mode::POWER_DOWN, Mode::POWER_DOWN_ALT}) {
    FakeBus bus;
    INA3221::INA3221 dev;
    TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus, mode)).ok());
    assertBlockingRejected(dev, bus, Err::INVALID_CONFIG);
    if (mode == Mode::POWER_DOWN || mode == Mode::POWER_DOWN_ALT) continue;

    const bool triggered = mode == Mode::SHUNT_TRIG || mode == Mode::BUS_TRIG;
    const bool shunt = mode == Mode::SHUNT_CONT || mode == Mode::SHUNT_TRIG;
    const Status start = triggered ? dev.startTriggeredSample(mode, 1U, 1000U)
                                   : dev.startContinuousSample(1U, 1000U);
    TEST_ASSERT_TRUE(start.inProgress());
    PollContext poll{};
    poll.maxTransfers = 4U;
    if (triggered) {
      TEST_ASSERT_TRUE(dev.pollJob(poll).inProgress());
      poll.nowMs = 1U;
      TEST_ASSERT_TRUE(dev.pollJob(poll).inProgress());
      poll.nowMs = 100U;
    }
    TEST_ASSERT_TRUE(dev.pollJob(poll).ok());
    JobResult result{};
    TEST_ASSERT_TRUE(dev.takeJobResult(result).ok());
    TEST_ASSERT_TRUE(result.sampleValid);
    TEST_ASSERT_EQUAL_HEX8(CHANNEL_1, result.sample.validChannels);
    const QuantityMask expected =
        shunt ? kShuntAndCurrent : static_cast<QuantityMask>(Quantity::BUS);
    TEST_ASSERT_EQUAL_HEX8(expected, result.sample.channels[0].validQuantities);
  }
}

void test_read_blocking_full_measurements_and_slot_mapping() {
  for (Mode mode : {Mode::SHUNT_BUS_CONT, Mode::SHUNT_BUS_TRIG}) {
    FakeBus bus;
    INA3221::INA3221 dev;
    TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus, mode)).ok());
    writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x0050U);
    writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x1388U);
    ChannelMeasurement m = kSentinel;
    TEST_ASSERT_TRUE(dev.readBlocking(&m).ok());
    assertMeasurement({0.4f, 5.0f, 4.0f, 20.0f}, m);
    if (mode == Mode::SHUNT_BUS_TRIG) {
      AlertSnapshot retained{};
      TEST_ASSERT_TRUE(dev.takeAlertEvents(retained).ok());
      bus.clearMaskEnableReadClearFlags = true;
      writeFakeRegister(bus, cmd::REG_MASK_ENABLE, cmd::MASK_CVRF | cmd::MASK_CF1);
      writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x6598U);
      m = kSentinel;
      TEST_ASSERT_TRUE(dev.readBlocking(&m).code == Err::OUT_OF_RANGE);
      assertMeasurement(kSentinel, m);
      TEST_ASSERT_TRUE(dev.peekAlertEvents(retained).ok());
      TEST_ASSERT_BITS_HIGH(cmd::MASK_CVRF | cmd::MASK_CF1, retained.events);
      TEST_ASSERT_EQUAL_HEX16(0U, readFakeRegister(bus, cmd::REG_MASK_ENABLE));
    }
  }

  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = blockingConfig(bus);
  cfg.ch1Enable = false;
  cfg.ch3Enable = true;
  cfg.direction[2] = CurrentDirection::POSITIVE_SHUNT_IS_NEGATIVE_CURRENT;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  writeFakeRegister(bus, cmd::REG_CH3_SHUNT, 0x0050U);
  writeFakeRegister(bus, cmd::REG_CH3_BUS, 0x6590U);
  ChannelMeasurement m = kSentinel;
  TEST_ASSERT_TRUE(dev.readBlocking(nullptr, nullptr, &m).ok());
  assertMeasurement({0.4f, 26.0f, -4.0f, -104.0f}, m);
}

void test_read_blocking_invalid_later_slot_preserves_outputs_and_masked_batch() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = blockingConfig(bus);
  cfg.ch2Enable = true;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  writeFakeRegister(bus, cmd::REG_CH1_BUS, 0x1388U);
  const struct {
    uint16_t raw;
    int32_t milliVolts;
  } cases[] = {{0x6598U, 26008}, {0x7FF8U, 32760}, {0xFFF8U, -8}};
  for (const auto& test : cases) {
    writeFakeRegister(bus, cmd::REG_CH2_BUS, test.raw);
    ChannelMeasurement ch1 = kSentinel;
    ChannelMeasurement ch2 = kSentinel;
    const uint32_t successes = dev.totalSuccess();
    const Status st = dev.readBlocking(&ch1, &ch2);
    TEST_ASSERT_TRUE(st.code == Err::OUT_OF_RANGE);
    TEST_ASSERT_EQUAL_INT32(test.milliVolts, st.detail);
    assertMeasurement(kSentinel, ch1);
    assertMeasurement(kSentinel, ch2);
    TEST_ASSERT_EQUAL_UINT32(successes + 4U, dev.totalSuccess());
    TEST_ASSERT_EQUAL_UINT32(0U, dev.totalFailures());
    SampleBatch batch{};
    TEST_ASSERT_TRUE(dev.peekLastSample(batch).ok());
    TEST_ASSERT_EQUAL_HEX8(CHANNEL_1 | CHANNEL_2, batch.enabledChannels);
    TEST_ASSERT_EQUAL_HEX8(CHANNEL_1, batch.validChannels);
    TEST_ASSERT_EQUAL_INT32(test.milliVolts, batch.channels[1].busMilliVolts);
    TEST_ASSERT_EQUAL_HEX8(kShuntAndCurrent, batch.channels[1].validQuantities);
    TEST_ASSERT_TRUE(dev.readBlocking(&ch1).ok());
    assertMeasurement({0.0f, 5.0f, 0.0f, 0.0f}, ch1);
  }
}

void test_read_blocking_propagates_overflow_from_unrequested_channel() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = blockingConfig(bus);
  cfg.ch2Enable = true;
  cfg.shuntResistance[1] = 1.1e-6f;  // Rounds to 1 microohm.
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  writeFakeRegister(bus, cmd::REG_CH2_SHUNT, 0x7FF8U);
  writeFakeRegister(bus, cmd::REG_CH2_BUS, 0x6590U);
  ChannelMeasurement ch1 = kSentinel;
  const uint32_t successes = dev.totalSuccess();
  const Status st = dev.readBlocking(&ch1);
  TEST_ASSERT_TRUE(st.code == Err::ARITHMETIC_OVERFLOW);
  TEST_ASSERT_EQUAL_STRING("Power overflow", st.msg);
  assertMeasurement(kSentinel, ch1);
  TEST_ASSERT_EQUAL_UINT32(successes + 4U, dev.totalSuccess());
  TEST_ASSERT_EQUAL_UINT32(0U, dev.totalFailures());
  SampleBatch batch{};
  TEST_ASSERT_TRUE(dev.peekLastSample(batch).code == Err::NO_RESULT);
  writeFakeRegister(bus, cmd::REG_CH2_SHUNT, 0U);
  TEST_ASSERT_TRUE(dev.readBlocking(&ch1).ok());
}

void test_read_blocking_late_transport_error_preserves_prior_sample() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus)).ok());
  ChannelMeasurement m{};
  TEST_ASSERT_TRUE(dev.readBlocking(&m).ok());
  writeFakeRegister(bus, cmd::REG_CH1_SHUNT, 0x0050U);
  bus.failReadCall = bus.readCalls + 2U;
  bus.readStatus = Status::Error(Err::I2C_BUS, "late failure", -73);
  m = kSentinel;
  const Status st = dev.readBlocking(&m);
  TEST_ASSERT_TRUE(st.code == Err::I2C_BUS);
  TEST_ASSERT_EQUAL_INT32(-73, st.detail);
  TEST_ASSERT_EQUAL_STRING("late failure", st.msg);
  assertMeasurement(kSentinel, m);
  TEST_ASSERT_EQUAL_UINT32(1U, dev.totalFailures());
  TEST_ASSERT_TRUE(dev.state() == DriverState::DEGRADED);
  SampleBatch batch{};
  TEST_ASSERT_TRUE(dev.peekLastSample(batch).ok());
  TEST_ASSERT_EQUAL_INT32(0, batch.channels[0].shuntMicroVolts);
  TEST_ASSERT_TRUE(dev.readBlocking(&m).ok());
  TEST_ASSERT_TRUE(dev.state() == DriverState::READY);
  assertMeasurement({0.4f, 0.0f, 4.0f, 0.0f}, m);
}

void test_read_blocking_preserves_existing_ownership_and_certainty() {
  FakeBus bus;
  INA3221::INA3221 dev;
  assertBlockingRejected(dev, bus, Err::NOT_INITIALIZED);
  TEST_ASSERT_TRUE(dev.begin(blockingConfig(bus)).ok());
  TEST_ASSERT_TRUE(dev.startContinuousSample(42U, 1000U).inProgress());
  assertBlockingRejected(dev, bus, Err::JOB_BUSY);
  PollContext poll{};
  poll.maxTransfers = 2U;
  TEST_ASSERT_TRUE(dev.pollJob(poll).ok());
  assertBlockingRejected(dev, bus, Err::RESULT_PENDING);
  JobResult result{};
  TEST_ASSERT_TRUE(dev.takeJobResult(result).ok());
  TEST_ASSERT_EQUAL_UINT32(42U, result.requestId);
  TEST_ASSERT_TRUE(result.sampleValid);
  TEST_ASSERT_TRUE(dev.startConversion(Mode::SHUNT_BUS_TRIG).inProgress());
  assertBlockingRejected(dev, bus, Err::CONVERSION_BUSY);
  TEST_ASSERT_TRUE(dev.cancelConversion().ok());
  TEST_ASSERT_TRUE(dev.softReset().ok());
  assertBlockingRejected(dev, bus, Err::CONFIG_UNKNOWN);
  TEST_ASSERT_TRUE(dev.measurementConfigState() == AppliedConfigState::DIRTY);
}

void test_read_blocking_times_out_with_stalled_clock() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  ChannelMeasurement m = kSentinel;
  Status st = dev.readBlocking(&m, nullptr, nullptr, 5);
  assertMeasurement(kSentinel, m);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::DEADLINE_EXPIRED),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(0U, bus.yieldCalls);
}

void test_read_blocking_uses_wrap_safe_elapsed_time() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  bus.nowMs = UINT32_MAX - 2U;
  bus.advanceOnYieldMs = 1U;

  ChannelMeasurement measurement{};
  TEST_ASSERT_TRUE(dev.readBlocking(&measurement, nullptr, nullptr, 200U).ok());
  TEST_ASSERT_TRUE(bus.yieldCalls >= 3U);
  TEST_ASSERT_TRUE(bus.nowMs < 32U);
  SampleBatch sample{};
  TEST_ASSERT_TRUE(dev.peekLastSample(sample).ok());
  TEST_ASSERT_TRUE(sample.captureUptimeMs > UINT32_MAX);
}

void test_read_blocking_tolerates_many_spins_per_millisecond() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  bus.advanceOnYieldMs = 1U;
  bus.yieldsPerAdvance = 1000U;

  ChannelMeasurement measurement{};
  TEST_ASSERT_TRUE(dev.readBlocking(&measurement, nullptr, nullptr, 200U).ok());
  TEST_ASSERT_TRUE(bus.yieldCalls >= 5000U);
}

void test_read_blocking_stall_guard_cancels_feasible_wait() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  ChannelMeasurement measurement = kSentinel;
  const Status st = dev.readBlocking(&measurement, nullptr, nullptr, 200U);
  assertMeasurement(kSentinel, measurement);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CANCELLED),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_TRUE(bus.yieldCalls >= INA3221::INA3221::STALLED_CLOCK_SPIN_LIMIT);
}

void test_read_blocking_default_timeout_covers_default_transport_bound() {
  for (const Mode mode : {Mode::SHUNT_BUS_TRIG, Mode::SHUNT_BUS_CONT}) {
    FakeBus bus;
    INA3221::INA3221 dev;
    Config cfg = makeConfig(bus);
    cfg.mode = mode;
    cfg.i2cTimeoutMs = 50U;
    TEST_ASSERT_TRUE(dev.begin(cfg).ok());
    bus.advanceOnYieldMs = 1U;

    ChannelMeasurement ch1{};
    ChannelMeasurement ch2{};
    ChannelMeasurement ch3{};
    TEST_ASSERT_TRUE(dev.readBlocking(&ch1, &ch2, &ch3).ok());
    TEST_ASSERT_TRUE(bus.yieldCalls > 0U);
  }
}

void test_read_blocking_rejects_all_null_outputs_without_i2c() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  assertBlockingRejected(dev, bus, Err::INVALID_PARAM, 0U);
}

void test_read_blocking_rejects_oversized_timeout_without_i2c() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.mode = Mode::SHUNT_BUS_TRIG;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  assertBlockingRejected(dev, bus, Err::INVALID_PARAM, CHANNEL_1, INT32_MAX + 1U);

  dev.end();
  cfg.i2cTimeoutMs = INT32_MAX;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());
  assertBlockingRejected(dev, bus, Err::ARITHMETIC_OVERFLOW);
}

// ============================================================================
// Transport Wrapper Tests
// ============================================================================

void test_raw_transport_rejects_invalid_buffers() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  uint8_t byte = 0;
  uint8_t rx = 0;

  Status st = dev._i2cWriteRaw(nullptr, 1);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));

  st = dev._i2cWriteRaw(&byte, 0);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));

  st = dev._i2cWriteReadRaw(nullptr, 1, &rx, 1);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));

  st = dev._i2cWriteReadRaw(&byte, 0, &rx, 1);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));

  st = dev._i2cWriteReadRaw(&byte, 1, nullptr, 1);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));

  st = dev._i2cWriteReadRaw(&byte, 1, &rx, 0);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM), static_cast<uint8_t>(st.code));
}

void test_power_down_returns_status_and_keeps_driver_initialized() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  Status st = dev.powerDown();
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_TRUE(dev.isInitialized());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::READY),
                          static_cast<uint8_t>(dev.state()));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::POWER_DOWN),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_EQUAL_UINT8(cmd::REG_CONFIG, bus.lastWriteReg);
  TEST_ASSERT_EQUAL_HEX16(0x7120, bus.lastWriteValue);
}

void test_power_down_propagates_write_failure_and_preserves_mode() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  bus.writeStatus = Status::Error(Err::I2C_BUS, "forced power-down failure", -44);
  Status st = dev.powerDown();
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::I2C_BUS),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_TRUE(dev.isInitialized());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Mode::SHUNT_BUS_CONT),
                          static_cast<uint8_t>(dev.getMode()));
  TEST_ASSERT_TRUE(dev.hardwareConfigDirty());
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::CONFIG_UNKNOWN),
                          static_cast<uint8_t>(dev.hardwareConfigDirtyStatus().code));
  TEST_ASSERT_EQUAL_INT32(cmd::REG_CONFIG,
                          dev.hardwareConfigDirtyStatus().detail);
}

void test_register_access_after_end_does_not_touch_bus() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint32_t writesAfterBegin = bus.writeCalls;
  const uint32_t readsAfterBegin = bus.readCalls;

  dev.end();
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  uint16_t value = 0;
  Status st = dev.readRegister16(cmd::REG_CONFIG, value);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::NOT_INITIALIZED),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsAfterBegin, bus.readCalls);

  st = dev.writeRegister16(cmd::REG_CONFIG, cmd::CONFIG_DEFAULT);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::NOT_INITIALIZED),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(writesAfterBegin, bus.writeCalls);
}

void test_end_while_offline_does_not_touch_bus() {
  FakeBus bus;
  INA3221::INA3221 dev;
  Config cfg = makeConfig(bus);
  cfg.offlineThreshold = 1;
  TEST_ASSERT_TRUE(dev.begin(cfg).ok());

  bus.readStatus = Status::Error(Err::TIMEOUT, "forced timeout", -13);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::TIMEOUT),
                          static_cast<uint8_t>(dev.recover().code));
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::OFFLINE),
                          static_cast<uint8_t>(dev.state()));

  const uint32_t writesBefore = bus.writeCalls;
  dev.end();
  TEST_ASSERT_EQUAL_UINT32(writesBefore, bus.writeCalls);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(DriverState::UNINIT),
                          static_cast<uint8_t>(dev.state()));
}

void test_raw_mask_enable_read_has_read_clear_side_effect() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint16_t flags = static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_WF2 |
                                              cmd::MASK_CVRF | cmd::MASK_SCC1);
  bus.registerData[cmd::REG_MASK_ENABLE][0] = static_cast<uint8_t>((flags >> 8) & 0xFF);
  bus.registerData[cmd::REG_MASK_ENABLE][1] = static_cast<uint8_t>(flags & 0xFF);
  bus.clearMaskEnableReadClearFlags = true;

  uint16_t first = 0;
  Status st = dev.readRegister16(cmd::REG_MASK_ENABLE, first);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_BITS_HIGH(static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_WF2 |
                                             cmd::MASK_CVRF),
                        first);

  uint16_t second = 0;
  st = dev.readRegister16(cmd::REG_MASK_ENABLE, second);
  TEST_ASSERT_TRUE(st.ok());
  TEST_ASSERT_BITS_LOW(static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_WF2 |
                                            cmd::MASK_CVRF),
                       second);
  TEST_ASSERT_BITS_HIGH(cmd::MASK_SCC1, second);
}

void test_alert_clear_alias_and_raw_step_placeholder_are_bus_bounded() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  const uint16_t raw = static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_WF2 |
                                             cmd::MASK_CVRF | cmd::MASK_SCC3);
  writeFakeRegister(bus, cmd::REG_MASK_ENABLE, raw);
  bus.clearMaskEnableReadClearFlags = true;
  AlertFlags flags{};
  TEST_ASSERT_TRUE(dev.readAndClearAlertFlags(flags).ok());
  TEST_ASSERT_TRUE(flags.criticalCh1);
  TEST_ASSERT_TRUE(flags.warningCh2);
  TEST_ASSERT_TRUE(flags.conversionReady);
  TEST_ASSERT_BITS_LOW(static_cast<uint16_t>(cmd::MASK_CF1 | cmd::MASK_WF2 |
                                            cmd::MASK_CVRF),
                       readFakeRegister(bus, cmd::REG_MASK_ENABLE));
  TEST_ASSERT_BITS_HIGH(cmd::MASK_SCC3,
                        readFakeRegister(bus, cmd::REG_MASK_ENABLE));

  const uint32_t operationsBefore = bus.readCalls + bus.writeCalls;
  TEST_ASSERT_EQUAL_UINT8(
      static_cast<uint8_t>(Err::JOB_BUSY),
      static_cast<uint8_t>(dev.readChannelRawStep(Channel::CH1).code));
  TEST_ASSERT_EQUAL_UINT32(operationsBefore, bus.readCalls + bus.writeCalls);
}

void test_invalid_raw_register_address_does_not_touch_bus() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());
  const uint32_t readsBefore = bus.readCalls;
  const uint32_t writesBefore = bus.writeCalls;

  uint16_t value = 0;
  Status st = dev.readRegister16(0x12, value);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(readsBefore, bus.readCalls);

  st = dev.writeRegister16(0x12, 0x1234);
  TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(Err::INVALID_PARAM),
                          static_cast<uint8_t>(st.code));
  TEST_ASSERT_EQUAL_UINT32(writesBefore, bus.writeCalls);
}

// ============================================================================
// Build Config Register Test
// ============================================================================

void test_build_config_register() {
  FakeBus bus;
  INA3221::INA3221 dev;
  TEST_ASSERT_TRUE(dev.begin(makeConfig(bus)).ok());

  // Default config: CH1|CH2|CH3 EN, AVG_1, CT_1100US, CT_1100US, SHUNT_BUS_CONT
  // = 0x4000 | 0x2000 | 0x1000 | 0x0000 | 0x0100 | 0x0020 | 0x0007
  // = 0x7127
  uint16_t reg = dev._buildConfigRegister(dev.deviceProfile());
  TEST_ASSERT_EQUAL_HEX16(0x7127, reg);
}

// ============================================================================
// Main
// ============================================================================

int main() {
  UNITY_BEGIN();

  // Status
  RUN_TEST(test_status_ok);
  RUN_TEST(test_status_error);
  RUN_TEST(test_status_in_progress);

  // Config
  RUN_TEST(test_config_defaults);
  RUN_TEST(test_legacy_config_current_direction_round_trips_through_profile);
  RUN_TEST(test_get_settings_snapshot);

  // Lifecycle
  RUN_TEST(test_begin_rejects_missing_callbacks);
  RUN_TEST(test_begin_rejects_invalid_address);
  RUN_TEST(test_begin_accepts_all_supported_addresses);
  RUN_TEST(test_begin_rejects_zero_shunt_resistance);
  RUN_TEST(test_begin_rejects_nan_shunt_resistance);
  RUN_TEST(test_begin_ignores_invalid_shunts_on_disabled_channels);
  RUN_TEST(test_begin_rejects_active_mode_with_all_channels_disabled);
  RUN_TEST(test_invalid_begin_preserves_existing_binding_and_runtime);
  RUN_TEST(test_failed_first_begin_leaves_driver_unbound);
  RUN_TEST(test_begin_normalizes_offline_threshold_on_stored_copy);
  RUN_TEST(test_begin_success_sets_ready_and_counters);
  RUN_TEST(test_driver_state_alias_matches_state);

  // Probe / Recover
  RUN_TEST(test_probe_failure_does_not_update_health);
  RUN_TEST(test_probe_preserves_transport_error_matrix);
  RUN_TEST(test_begin_probe_preserves_transport_error);
  RUN_TEST(test_probe_detects_wrong_manufacturer_id);
  RUN_TEST(test_probe_detects_wrong_die_id);
  RUN_TEST(test_recover_failure_updates_health);
  RUN_TEST(test_recover_wrong_die_id_updates_health);
  RUN_TEST(test_recover_success_returns_ready);
  RUN_TEST(test_recover_reaches_offline_when_threshold_is_one);
  RUN_TEST(test_offline_diagnostics_do_not_suppress_normal_owner_io);
  RUN_TEST(test_failed_recover_from_offline_remains_diagnostic_only);
  RUN_TEST(test_recover_mask_write_failure_marks_dirty_after_config_reapply);

  // Measurements
  RUN_TEST(test_read_shunt_raw);
  RUN_TEST(test_read_bus_voltage);
  RUN_TEST(test_disabled_channel_reads_reject_without_i2c);
  RUN_TEST(test_disabled_channel_triggered_read_does_not_poll_mask_enable);
  RUN_TEST(test_mode_inactive_measurement_reads_reject_without_i2c);
  RUN_TEST(test_read_current);
  RUN_TEST(test_read_channel_full);
  RUN_TEST(test_float_measurement_helpers_apply_profile_direction);
  RUN_TEST(test_remaining_measurement_convenience_apis);
  RUN_TEST(test_explicit_trigger_mode_and_boolean_ready_wrapper);
  RUN_TEST(test_triggered_direct_read_requires_verified_profile);
  RUN_TEST(test_poll_single_shot_is_atomic_and_skips_disabled_channel);
  RUN_TEST(test_poll_single_shot_ready_step_reads_and_clears_mask_enable);
  RUN_TEST(test_poll_single_shot_extends_uint32_time_across_wrap);
  RUN_TEST(test_poll_continuous_read_uses_enabled_channel_registers_only);
  RUN_TEST(test_read_not_initialized);

  // Configuration
  RUN_TEST(test_set_mode);
  RUN_TEST(test_set_alternate_power_down_mode);
  RUN_TEST(test_set_mode_rolls_back_cached_config_on_write_failure);
  RUN_TEST(test_set_averaging);
  RUN_TEST(test_set_averaging_rolls_back_cached_config_on_write_failure);
  RUN_TEST(test_typed_config_setter_requires_matching_readback);
  RUN_TEST(test_definite_config_write_failure_preserves_legacy_conversion_state);
  RUN_TEST(test_ambiguous_write_config_clears_legacy_conversion_state);
  RUN_TEST(test_generic_config_write_clears_only_when_it_can_take_effect);
  RUN_TEST(test_typed_alert_setter_requires_matching_readback);
  RUN_TEST(test_legacy_conversion_can_be_cancelled_or_abandoned_for_recovery);
  RUN_TEST(test_successful_rebind_discards_active_legacy_conversion_bus_silently);
  RUN_TEST(test_owner_admission_discards_completed_legacy_ready_evidence);
  RUN_TEST(test_shunt_sum_rejects_bus_only_modes_without_i2c);
  RUN_TEST(test_failed_config_write_marks_hardware_config_dirty_and_recover_clears);
  RUN_TEST(test_set_channel_enable);
  RUN_TEST(test_set_channel_enable_rejects_disabling_last_active_channel);
  RUN_TEST(test_set_shunt_resistance);
  RUN_TEST(test_set_shunt_resistance_requires_begin);
  RUN_TEST(test_set_shunt_resistance_rejects_zero);
  RUN_TEST(test_set_shunt_resistance_rejects_nan);
  RUN_TEST(test_mask_enable_cache_survives_config_writes);
  RUN_TEST(test_typed_mask_enable_setters_preserve_observed_conversion_ready);
  RUN_TEST(test_raw_mask_enable_read_preserves_observed_conversion_ready);
  RUN_TEST(test_mask_enable_setter_retains_prior_events_before_write_failure);
  RUN_TEST(test_mask_enable_setter_failed_pre_read_prevents_write);
  RUN_TEST(test_poll_apply_mask_enable_respects_budget_and_completes_profile_apply);
  RUN_TEST(test_failed_mask_enable_write_marks_hardware_config_dirty);
  RUN_TEST(test_raw_cached_register_write_and_reset_remain_dirty_until_recover);
  RUN_TEST(test_write_config_with_reset_bit_syncs_cached_defaults);
  RUN_TEST(test_raw_config_view_survives_host_updates_and_drives_readiness);
  RUN_TEST(test_start_conversion_restores_desired_view_and_delay_gate);
  RUN_TEST(test_ambiguous_reset_preserves_observed_mask_enable_cache);
  RUN_TEST(test_managed_setter_preserves_prior_dirty_diagnostic);
  RUN_TEST(test_soft_reset_preserves_real_retained_alert_evidence);
  RUN_TEST(test_alert_limit_writes_clear_reserved_bits);

  // Utility
  RUN_TEST(test_shunt_raw_to_mv);
  RUN_TEST(test_bus_raw_to_volts);
  RUN_TEST(test_bus_raw_to_volts_boundaries);
  RUN_TEST(test_mv_to_shunt_raw);
  RUN_TEST(test_volts_to_bus_raw);
  RUN_TEST(test_volts_to_bus_raw_boundaries);
  RUN_TEST(test_conversion_time_us);
  RUN_TEST(test_cycle_time_us);
  RUN_TEST(test_cycle_time_includes_averaging);
  RUN_TEST(test_start_conversion_rejects_power_down_mode);
  RUN_TEST(test_tick_before_conversion_delay_preserves_alert_flags);
  RUN_TEST(test_tick_after_conversion_delay_reads_and_clears_alert_flags);
  RUN_TEST(test_read_conversion_ready_propagates_i2c_error);
  RUN_TEST(test_tick_status_propagates_i2c_error_after_delay_gate);
  RUN_TEST(test_read_blocking_explicit_deadline_requires_clock);
  RUN_TEST(test_read_blocking_automatic_clockless_continuous_only);
  RUN_TEST(test_read_blocking_elapsed_budget_stops_before_second_read);
  RUN_TEST(test_read_blocking_disabled_requests_are_bus_silent);
  RUN_TEST(test_read_blocking_requires_both_quantities_without_restricting_owner);
  RUN_TEST(test_read_blocking_full_measurements_and_slot_mapping);
  RUN_TEST(test_read_blocking_invalid_later_slot_preserves_outputs_and_masked_batch);
  RUN_TEST(test_read_blocking_propagates_overflow_from_unrequested_channel);
  RUN_TEST(test_read_blocking_late_transport_error_preserves_prior_sample);
  RUN_TEST(test_read_blocking_preserves_existing_ownership_and_certainty);
  RUN_TEST(test_read_blocking_times_out_with_stalled_clock);
  RUN_TEST(test_read_blocking_uses_wrap_safe_elapsed_time);
  RUN_TEST(test_read_blocking_tolerates_many_spins_per_millisecond);
  RUN_TEST(test_read_blocking_stall_guard_cancels_feasible_wait);
  RUN_TEST(test_read_blocking_default_timeout_covers_default_transport_bound);
  RUN_TEST(test_read_blocking_rejects_all_null_outputs_without_i2c);
  RUN_TEST(test_read_blocking_rejects_oversized_timeout_without_i2c);

  // Transport
  RUN_TEST(test_raw_transport_rejects_invalid_buffers);
  RUN_TEST(test_power_down_returns_status_and_keeps_driver_initialized);
  RUN_TEST(test_power_down_propagates_write_failure_and_preserves_mode);
  RUN_TEST(test_register_access_after_end_does_not_touch_bus);
  RUN_TEST(test_end_while_offline_does_not_touch_bus);
  RUN_TEST(test_raw_mask_enable_read_has_read_clear_side_effect);
  RUN_TEST(test_alert_clear_alias_and_raw_step_placeholder_are_bus_bounded);
  RUN_TEST(test_invalid_raw_register_address_does_not_touch_bus);

  // Config register
  RUN_TEST(test_build_config_register);

  // Cooperative owner API and deterministic fault injection
  runOwnerOperationTests();

  return UNITY_END();
}
