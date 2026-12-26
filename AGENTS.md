# AGENTS.md - INA3221 Production Embedded Guidelines

## Standards and technical references

The owner authorizes agents to find, read and download standards and
specifications from the owner's accessible Google Drive, local files and
online sources without further approval. For internal project work, agents
may unpack, convert, OCR, annotate and compare copies and extract text,
tables, figures and technical facts. Preserve originals and follow source
terms. Keep restricted material and private links out of Git and uploads.

Verify the edition and amendments. Cite relevant clauses or tables in
original notes. Do not purchase material, bypass access controls or
redistribute restricted content. Record unavailable inputs and continue
independent work.

## CI and local verification

- Work with CI in mind from the start: inspect the relevant workflows and checks
  before implementation, reuse their commands, and keep changes compatible with
  their platforms, pinned dependencies, generated files and test registration.
- Run focused local checks for each change. Reserve remote CI dispatch and waiting
  for major changes: substantial behavior/API changes, cross-module integration,
  persistence/security changes, build/toolchain/dependency/workflow changes, and
  release or major integration milestones. Judge impact, not just diff size.
- Small documentation, comment, formatting and low-risk isolated edits need
  appropriate local verification, not a CI run after every commit or push. Batch
  related work before requesting CI; do not repeatedly dispatch unchanged suites.
- For major changes, use existing CI and verify the exact final commit through
  terminal results; dispatch it if needed. Fix confirmed failures without weakening
  checks. Report checks not run, blocked or failed honestly; never claim an older
  green run verifies a new commit. Honor required merge/release checks and existing
  hooks; do not change workflow triggers or bypass checks to avoid CI.
- Before tagging a release, check CI for every commit pushed for the release
  and for the exact commit to tag. Fix each failure at its cause without
  weakening checks, push the fix and tag only a commit whose complete CI run
  passed. After pushing the tag, confirm its own CI run passes. If a run fails
  before the release is published, fix it and move the unpublished tag to the
  fixed commit. Report each failed run with its cause and fixing commit.

## Git workflow

- Before editing, fetch and inspect the current branch and upstream; fast-forward
  only when safe.
- Keep the whole promptset on its existing branch. Do not create a branch or
  worktree per prompt or agent unless the user asks.
- Assume concurrent agents. Preserve unrelated changes; never stash, discard,
  overwrite, or commit them. A dirty worktree alone is not a blocker.
- After relevant checks pass, stage only your own files or hunks, then commit
  and push each meaningful completed chunk, including multiple times within
  one prompt and before finishing. No further permission is needed.
- When using subagents, the lead owns Git mutations for their shared work.
- Confirm upstream synchronization. Follow the CI and local verification policy
  above; report conflicts or sync failures and never force-push to resolve them.

## PlatformIO

On Windows, use `.\scripts\pio.cmd <arguments>`; it selects the current user's
VS Code-managed installation. Never install another PlatformIO Core; if the
wrapper cannot find it, stop and report the missing installation.

## Role and Target
You are a professional embedded software engineer building a production-grade INA3221 triple-channel power monitor library.

- Target: ESP32-S2 / ESP32-S3, Arduino and ESP-IDF examples, PlatformIO / ESP-IDF component use.
- Goals: deterministic behavior, long-term stability, clean API contracts, portability, no surprises in the field.
- These rules are binding.

---

## Repository Model (Single Library)

```
include/INA3221/         - Public API headers only (Doxygen)
  CommandTable.h         - Register addresses and bit masks
  Status.h               - Err enum and Status
  Config.h               - TransportConfig, DeviceProfile, legacy Config
  INA3221.h              - Driver class and public data types
  Version.h              - Auto-generated (do not edit)
src/INA3221.cpp          - The whole implementation
test/                    - Native (host) Unity tests and ScriptedTransport fake
examples/
  01_basic_bringup_cli/  - Arduino/PlatformIO diagnostic CLI
  esp_idf/basic/         - Native ESP-IDF application and its I2C adapter
  common/                - Arduino-example-only helpers (Log.h, BoardConfig.h,
                           BuildConfig.h, I2cTransport.h, I2cScanner.h, CliStyle.h)
tools/                   - Static contract checkers and the HIL runner
scripts/                 - Version generator, PlatformIO wrapper and hooks
docs/                    - Maintained guides and the bundled datasheet
.github/workflows/ci.yml - Build, native test, contract, Doxygen and IDF jobs
CMakeLists.txt           - ESP-IDF component registration
idf_component.yml        - ESP-IDF component metadata
Doxyfile                 - API documentation configuration
platformio.ini
library.json             - Version source of truth
README.md CHANGELOG.md CONTRIBUTING.md SECURITY.md AGENTS.md LICENSE CODEOWNERS
```

Rules:
- `examples/common/` is NOT part of the library. It simulates project glue and keeps examples self-contained.
- No board-specific pins/bus in library code; only in the application's `TransportConfig`/`DeviceProfile`.
- Public headers only in `include/INA3221/`.
- Examples demonstrate usage and may use `examples/common/BoardConfig.h`.
- Public/core library headers and `src/` must not include Arduino or ESP-IDF framework headers.
- ESP-IDF examples must be native IDF applications using `app_main`,
  `driver/i2c_master.h`, `esp_timer`, FreeRTOS waits/yields, and fixed C
  buffers or native console APIs.
- ESP-IDF examples must not include Arduino CLI sources and must not use
  `Arduino.h`, `Wire.h`, `String`, `Serial`, `TwoWire`, `ArduinoCompat`, or
  `IdfArduinoCompat` facades.
- `examples/common/` remains Arduino-example glue; IDF-only adapters live under
  `examples/esp_idf/`.
- Keep the layout boring and predictable.

---

## Core Engineering Rules (Mandatory)

- Prefer simplicity, clarity, correctness, robustness, safety, and readability over clever abstractions or speculative flexibility.
- Before coding, inspect whether existing code can be simplified, reused, or deleted.
- Prefer deleting unnecessary code over adding new code.
- Keep changes tightly scoped to the user's request.
- Preserve dirty user changes and never revert unrelated work.
- Prefer extending existing owners/modules/contracts over creating parallel abstractions.
- Before adding a new service, class, file, interface, or abstraction, check whether an existing owner/module is the correct home.
- Add abstractions only for a concrete current need with a clear caller or test.
- Do not add placeholder classes, future stubs, empty managers, broad frameworks, plugin systems, service registries, generic layers, or speculative extension points.
- Deterministic: no unbounded loops/waits; all timeouts via deadlines, never `delay()` in library code.
- No unbounded retries, allocations, queues, or buffers in steady paths.
- Every hardware operation that can block must have a timeout and an observable failure path.
- Recovery logic must be bounded, deterministic, and testable.
- Prefer explicit state, explicit ownership, and small local helpers over hidden global state.
- Do not hide hardware failures behind silent retries or fake success.
- Non-blocking lifecycle: `bind()`, `start*()`, `pollJob(const PollContext&)`, `takeJobResult()`, `unbind()`.
- Any I/O that can exceed ~1-2 ms must be split into cooperative job stages driven by `pollJob()`.
- No heap allocation in steady state (no `String`, `std::vector`, `new` in normal ops).
- Avoid dynamic allocation in steady embedded paths unless it is already an accepted local pattern and the bound is clear.
- No logging in library code; examples may log.
- No macros for constants; use `static constexpr`. Macros only for conditional compile or logging helpers.

---

## I2C Manager + Transport (Required)

- The I2C bus must have one clear owner.
- The library MUST NOT own I2C. It never touches `Wire` directly.
- Device drivers must not directly own or reconfigure a shared bus unless this repository's architecture explicitly says so.
- `TransportConfig` (and the legacy `Config`) MUST accept a transport adapter (function pointers or abstract interface).
- A transport callback may reject unsupported parameters before backend access;
  otherwise it is exactly one physical attempt. Retry, recovery, and bus
  reconfiguration are application policy.
- I2C transactions MUST be timeout-bounded and report errors clearly.
- Transport errors MUST map to `Status` (no leaking `Wire`, `esp_err_t`, etc.).
- The library MUST NOT configure bus timeouts or pins.
- Keep chip-level protocol code inside the driver/wrapper; keep application policy outside the chip driver.
- Do not reimplement another chip protocol manually if an existing hardened project library already provides the needed timeout, recovery, and testability behavior.
- Do not add fake devices, simulated buses, or test doubles to production paths.

---

## Status / Error Handling (Mandatory)

All fallible APIs return `Status`:

```cpp
struct Status {
  Err code;
  int32_t detail;
  const char* msg;  // static string only
};
```

- Silent failure is unacceptable.
- No exceptions.

---

## INA3221 Driver Requirements

- I2C address configurable: 0x40 (A0->GND), 0x41 (A0->VS), 0x42 (A0->SDA), 0x43 (A0->SCL).
- Check device presence in `begin()` by reading Manufacturer ID (0x5449) and Die ID (0x3220).
- Support 3 independent channels, each with shunt voltage and bus voltage measurement.
- Configurable channel enable/disable (CH1en, CH2en, CH3en).
- Configurable averaging: 1, 4, 16, 64, 128, 256, 512, 1024 samples.
- Configurable conversion times: 140µs, 204µs, 332µs, 588µs, 1.1ms, 2.116ms, 4.156ms, 8.244ms.
- Support operating modes:
  - **Power-down mode**: Minimum power consumption
  - **Single-shot mode**: Shunt only, bus only, or shunt+bus, then power-down
  - **Continuous mode**: Shunt only, bus only, or shunt+bus
- Alert support:
  - Critical alert limits per channel (compared against single conversion)
  - Warning alert limits per channel (compared against averaged value)
  - Shunt-voltage summation with selectable channels and sum limit
  - Power-valid upper/lower limits for bus voltage monitoring
- Conversion ready detection via CVRF flag in Mask/Enable register.
- Proper 13-bit signed result handling (two's complement, data in bits [15:3]).
- Shunt voltage LSB = 40µV, Bus voltage LSB = 8mV.
- Current and power calculation in host (no internal power register).
- Software reset via bit 15 of Configuration register.
- All registers volatile — no EEPROM/NVM.

---

## Driver Architecture: Cooperative Owner Engine

The driver is a **single-owner cooperative job engine** with passive health telemetry:

- The application owns the bus, the clock, the deadlines, and the poll cadence.
  `bind()` stores a `TransportConfig` and a complete `DeviceProfile` without I2C.
- All hardware work runs as one cooperative job (`INITIALIZE`, `APPLY_PROFILE`,
  `RECONCILE`, `TRIGGERED_SAMPLE`, `CONTINUOUS_SAMPLE`, `POWER_DOWN`) advanced by
  `pollJob(const PollContext&)` under a strict per-call transfer budget and an
  absolute deadline. Every terminal outcome publishes a take-once `JobResult`.
- Managed-register certainty is explicit: `measurementConfigState()` and
  `alertConfigState()` are `APPLIED` / `DIRTY` / `UNKNOWN`, and every job result
  carries a `HardwareEffect`.
- Health is tracked via **tracked transport wrappers** -- public API never calls `_updateHealth()` directly.
- Recovery is **manual** via `startReconcile()`/`startInitialize()` (or the
  synchronous `recover()` facade) - the application controls retry strategy.
- `Config`, `begin()`, `tick()`, `end()`, `readBlocking()`, the direct
  getters/setters and the staged `start*/poll*` helpers are a **bounded
  synchronous compatibility facade** for standalone bring-up and diagnostics.
  Lifecycle/blocking/staged operations share the owner engine; direct
  register/getter/setter calls use the same tracked transport and certainty
  contracts without becoming owner jobs. None is the shared-bus steady path.

### DriverState (4 states only)

```cpp
enum class DriverState : uint8_t {
  UNINIT,    // begin() not called or end() called
  READY,     // Operational, consecutiveFailures == 0
  DEGRADED,  // 1 <= consecutiveFailures < offlineThreshold
  OFFLINE    // consecutiveFailures >= offlineThreshold
};
```

State transitions:
- `begin()` success -> READY
- Any I2C failure in READY -> DEGRADED
- Success in DEGRADED/OFFLINE -> READY
- Failures reach `offlineThreshold` -> OFFLINE
- `end()` -> UNINIT

### Transport Wrapper Architecture

All I2C goes through layered wrappers:

```
Public API (pollJob, readShuntVoltage, readBusVoltage, etc.)
    ↓
Register helpers (_jobReadRegister/_jobWriteRegister, readRegister16, writeRegister16)
    ↓
TRACKED wrappers (_i2cWriteReadTracked, _i2cWriteTracked)
    ↓  <- _updateHealth() called here ONLY
RAW wrappers (_i2cWriteReadRaw, _i2cWriteRaw)
    ↓
Transport callbacks (TransportConfig::i2cWrite, i2cWriteRead)
```

**Rules:**
- Public API methods NEVER call `_updateHealth()` directly
- `readRegister16()`/`writeRegister16()` and every cooperative job transfer use
  TRACKED wrappers -> health updated automatically
- `probe()` uses RAW wrappers -> no health tracking (diagnostic only)
- `recover()` runs a full `INITIALIZE` job through tracked transfers, so its
  failures do count

### Health Tracking Rules

- `_updateHealth()` called ONLY inside tracked transport wrappers.
- State transitions guarded by `_initialized` (no DEGRADED/OFFLINE before `begin()` succeeds).
- Counters, `lastError`, and timestamps DO update for tracked transfers made before `begin()` succeeds; only the `DriverState` transition is suppressed.
- NOT called for config/param validation errors (INVALID_CONFIG, INVALID_PARAM).
- NOT called for precondition errors (NOT_INITIALIZED).
- `probe()` uses raw I2C and does NOT update health (diagnostic only).

### Health Tracking Fields

- `_lastOkMs` - timestamp of last successful I2C operation
- `_lastErrorMs` - timestamp of last failed I2C operation
- `_lastError` - most recent error Status
- `_consecutiveFailures` - failures since last success (resets on success)
- `_totalFailures` / `_totalSuccess` - object-lifetime counters that saturate at max

---

## Versioning and Releases

Single source of truth: `library.json`. `Version.h` is auto-generated and must never be edited.

SemVer:
- MAJOR: breaking API/Config/enum changes.
- MINOR: new backward-compatible features or error codes (append only).
- PATCH: bug fixes, refactors, docs.

Release steps:
1. Update `library.json`.
2. Update `CHANGELOG.md` (Added/Changed/Fixed/Removed).
3. Update `README.md` if API or examples changed.
4. Commit and tag: `Release vX.Y.Z`.

---

## Naming Conventions

- Member variables: `_camelCase`
- Methods/Functions: `camelCase`
- Constants: `CAPS_CASE`
- Enum values: `CAPS_CASE`
- Locals/params: `camelCase`
- Config fields: `camelCase`

## Commit and pull request attribution

Credit human contributors for their work. Omit AI co-author trailers, AI-generated
signatures or sign-offs, generated-by footers, session links, and other AI
attribution from commit messages and pull request titles and descriptions.
