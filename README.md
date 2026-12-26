# INA3221 Driver Library

Framework-neutral, production-oriented INA3221 triple-channel voltage/current
monitor driver for ESP32-S2 and ESP32-S3 projects using Arduino, PlatformIO, or
native ESP-IDF.

Library version: `v3.2.0`

This guide describes `main`. The installation example pins the
published `v3.2.0` tag. The stricter `readBlocking()` checks,
`stress_mix` error reporting and scanner changes described here are
[unreleased](CHANGELOG.md). Physical qualification of the
expanded HIL suite remains [outstanding](docs/HIL.md).

**Upgrading from 3.1**

`AlertSnapshot::timingControl` now holds the latest observed TCF level.
`true` means TC high (no fault). Use `timingControlFault` for the inverse
condition and review any code that relied on the former sticky OR.

The v3 production API separates application-owned I2C transport from a complete
device profile and executes hardware work through one cooperative,
deadline-aware job engine. The core does not own or configure the bus, create a
task, take a lock, retry a transfer, recover a bus, log, or allocate in steady
operation.

## Features

- Three independently enabled shunt/bus-voltage channels.
- All INA3221 averaging settings, conversion times, triggered/continuous modes,
  software reset, identity checks, and power-down behavior.
- Per-channel critical and warning limits, shunt summation, power-valid window,
  latch policy, CVRF readiness, and retained destructive alert evidence.
- Correct signed 13-bit decoding with 40 µV shunt and 8 mV bus LSBs.
- Host-side fixed-unit current and power calculation with explicit shunt
  resistance and current-direction calibration.
- Strict per-poll transfer budgets, absolute deadlines, take-once results,
  configuration certainty, and passive transport-health telemetry.
- No Arduino or ESP-IDF headers in public/core library code; application
  adapters provide the actual I2C callbacks.
- Bounded synchronous compatibility API for standalone bring-up and diagnostics.

The library requires C++17. CI builds the examples for ESP32-S2 and ESP32-S3;
hardware qualification is recorded separately in [HIL.md](docs/HIL.md).
Other targets are not claimed by the package metadata.

## Hardware and address selection

The library never selects SDA/SCL pins, bus frequency, pull-ups, or controller
timeouts. Configure those in the application. `DeviceProfile::i2cAddress` is a
seven-bit address determined by the INA3221 A0 connection:

| A0 connection | Address |
|---|---:|
| GND | `0x40` |
| VS | `0x41` |
| SDA | `0x42` |
| SCL | `0x43` |

Use Kelvin connections at each shunt and choose a resistance/power rating that
keeps the expected shunt voltage inside the device range. The resistance in the
profile is host-side calibration; it does not program an INA3221 calibration
register.

## Production API

Use `TransportConfig`, `DeviceProfile`, and the cooperative owner methods for
new integrations.

### Transport contract

`TransportConfig` is non-owning. Both callbacks are required, and
`defaultTransferTimeoutMs` must be non-zero. A callback may reject unsupported
parameters locally with `INVALID_CONFIG`/`INVALID_PARAM`; otherwise it
represents exactly one synchronous physical attempt and must:

- transfer the exact requested lengths before returning `OK`;
- return no later than the supplied timeout;
- map backend failures to `Status` without leaking framework-specific types;
- avoid hidden retry, recovery, bus reconfiguration, or interleaving; and
- avoid calling back into the same `INA3221` object.

`nowMs` supplies the health timestamps exposed as `lastOkMs()` / `lastErrorMs()`.
Provide this monotonic clock for every triggered `readBlocking()` call and
whenever you pass an explicit overall timeout. Keep transport callbacks and
the optional `cooperativeYield` bounded. The driver cannot preempt either.
The production job API receives 64-bit monotonic time through `PollContext`.

The driver records whether it invoked a callback before classifying an owner
deadline failure or possible write effect. Callback-local validation should
return `INVALID_CONFIG` or `INVALID_PARAM`; actual bus failures should use the
most accurate transport error available. In particular, a deadline that rounds
to zero inside the driver is bus-silent and cannot make a write indeterminate.

A phase-definite address NACK, `DEVICE_NOT_FOUND`, or a callback-local
`INVALID_CONFIG`/`INVALID_PARAM` rejection is treated as definitely not having
reached the device: such a failure never makes a write indeterminate and never
sets `AlertSnapshot::evidenceUncertain`. Callback invocation alone cannot prove
a physical transfer occurred inside an adapter, so adapters must report an
accurate failure phase for that classification to hold.

### Complete device profile

`DeviceProfile` is the desired state of every managed volatile register plus
host calibration. A default-constructed profile intentionally has zero shunt
resistance: set `resistanceMicroOhms` for every enabled channel before `bind()`.

Important validation rules include:

- address must be `0x40` through `0x43`;
- channel masks may use only bits 0 through 2;
- every enabled channel needs a non-zero shunt calibration;
- a non-power-down mode needs at least one enabled channel;
- summation channels must be a subset of enabled channels;
- alert limits must fit their register formats; and
- the power-valid lower limit must be below the upper limit, with both no
  greater than 26,000 mV.

The initial defaults are:

| Profile field | Default |
|---|---|
| Enabled channels | CH1, CH2, CH3 |
| Averaging | 1 sample |
| Bus/shunt conversion time | 1.1 ms each |
| Mode | Continuous shunt + bus |
| Shunt resistance | 0 µΩ; must be configured for enabled channels |
| Critical/warning limits | 163,800 µV per channel |
| Summation channels | None |
| Shunt-sum limit | 655,320 µV |
| Power-valid window | 9,000–10,000 mV |
| Warning/critical latch | Disabled |
| Current direction | Positive shunt is positive current |

The PV defaults do not qualify a board's power-good signal. See
[Power-valid integration](#power-valid-integration) before using PV/PVF.

### Job lifecycle

The normal lifecycle is:

1. `bind()` validates and stores the transport/profile without I2C.
2. `startInitialize()` admits identity verification and full profile
   reconciliation.
3. The bus owner calls `pollJob()` from one serialized, non-ISR context.
4. Cache-only `getJobProgress()` reports the current stage and whether a result
   is pending.
5. `takeJobResult()` consumes every terminal result exactly once.
6. Start sample, profile, reconcile, or power-down jobs under the same policy.
7. If shutdown requires power-down, run `startPowerDown()` through completion
   and check its result. Then call `unbind()`. It performs no I2C and discards
   any pending result, cached sample and retained alerts.

A successful power-down replaces the retained desired mode with `POWER_DOWN`.
`startReconcile()` and `recover()` consequently keep the device powered down;
wake it by applying a profile with a measurement mode.

Every start call requires a non-zero request ID and a non-zero absolute deadline
in the same monotonic millisecond domain as `PollContext::nowMs`. `IN_PROGRESS`
means admission, not completion. A pending result blocks admission of another
job, including after cancellation or failure.

`PollContext::deadlineMs` may be zero to use the job deadline or may shorten it.
`transferTimeoutMs` may be zero to use the configured default or may shorten it.
Set `maxTransfers` to at least one to make progress; a shared-bus owner normally
uses exactly one.

### Minimal owner loop

The transport functions below are application adapters. See the complete
[Arduino example](https://github.com/janhavelka/INA3221/blob/main/examples/01_basic_bringup_cli/README.md) and
[native ESP-IDF example](https://github.com/janhavelka/INA3221/blob/main/examples/esp_idf/basic/README.md) for real
single-attempt implementations.

```cpp
#include "INA3221/INA3221.h"

INA3221::INA3221 monitor;

INA3221::TransportConfig makeTransport() {
  INA3221::TransportConfig transport{};
  transport.i2cWrite = appI2cWrite;
  transport.i2cWriteRead = appI2cWriteRead;
  transport.i2cUser = &applicationBus;
  transport.defaultTransferTimeoutMs = 20;
  transport.offlineThreshold = 5;  // Passive telemetry only.
  return transport;
}

INA3221::DeviceProfile makeProfile() {
  INA3221::DeviceProfile profile{};
  profile.i2cAddress = 0x40;
  profile.enabledChannels = INA3221::ALL_CHANNELS;
  profile.mode = INA3221::Mode::SHUNT_BUS_TRIG;
  for (auto& shunt : profile.shunts) {
    shunt.resistanceMicroOhms = 100000;  // 100 mΩ.
  }
  return profile;
}

INA3221::Status start(uint64_t nowMs) {
  INA3221::Status status = monitor.bind(makeTransport(), makeProfile());
  if (!status.ok()) return status;
  return monitor.startInitialize(1, nowMs + 1000);
}

INA3221::Status service(uint64_t nowMs, INA3221::JobResult& result) {
  INA3221::PollContext poll{};
  poll.nowMs = nowMs;
  poll.maxTransfers = 1;
  INA3221::Status status = monitor.pollJob(poll);
  if (status.inProgress()) return status;

  // Take the terminal result even when the job failed.
  status = monitor.takeJobResult(result);
  if (!status.ok()) return status;
  if (!result.status.ok()) return result.status;

  if (result.kind == INA3221::JobKind::INITIALIZE) {
    return monitor.startTriggeredSample(
        INA3221::Mode::SHUNT_BUS_TRIG, 2, nowMs + 1000);
  }
  return result.status;
}
```

Supply the two transport callbacks and `applicationBus`. Call `start()` once.
While the returned status is `IN_PROGRESS`, schedule `service()` with a fresh
monotonic timestamp and an application-owned `JobResult`. On success, check
`result.sampleValid` and the channel and quantity masks before using the sample.
On failure, report the status and inspect the failed job's hardware effect
before deciding how to recover. The one-second deadlines assume the example
profile and frequent polling.

For mixed-age continuous reads, first apply a continuous-mode
profile, then use `startContinuousSample(id, deadline, consumeAlerts)`.
The triggered example needs repeated application-scheduled acquisitions to
keep PV current; the default PV window also needs board-specific review.

## Samples, units, and provenance

`SampleBatch` contains exactly three fixed channel slots. Always inspect
`enabledChannels`, `validChannels`, and each reading's `validQuantities`; zero is
a valid measurement and is not itself a validity signal.

| Field | Unit | Source |
|---|---|---|
| `shuntMicroVolts` | µV | Signed 13-bit shunt register |
| `busMilliVolts` | mV | Bus register; physical range checked through validity |
| `currentMilliAmps` | mA | Shunt voltage / calibrated resistance |
| `powerMilliWatts` | mW | Bus voltage × current |

Each committed batch also carries coherence, capture uptime, request ID, and
profile generation. Triggered samples use `TRIGGERED_ATOMIC`; continuous reads
use `CONTINUOUS_MIXED_AGE` because channel registers are read sequentially.
A failed job preserves the previous sample. A completed job can still have
invalid quantities, so check the masks even when `sampleValid` is true.
`peekLastSample()` performs no I2C.

The shunt-sum register adds shunt **voltages**. Treat the sum or its alert
limit as total current only when all selected channels have equal shunt
resistances. With unequal shunts the voltage sum is still usable. For total
current, add the individually calibrated currents instead. See the bundled
TI SBOS576C (September 2025), §§7.3.2.1 and 7.6.2.14–15.

## Alert evidence and configuration certainty

Reading Mask/Enable is destructive for CVRF and latched CF/SF/WF events. Every
library read retains those event bits before exposing the current value.
`peekAlertEvents()` is non-consuming; `takeAlertEvents()` acknowledges the
retained events after copying them. `AlertSnapshot` separately exposes the raw
read, writable SCC/WEN/CEN bits, condition-level PVF, the latest raw TCF level,
a derived `timingControlFault` condition (TCF low), CVRF, and
`evidenceUncertain`.

The timing-control function is enabled by the INA3221 power-up/reset sequence.
A Configuration-register write before that sequence completes disables the
function until the next power cycle or reset; applications that depend on TC
must account for when initialization writes occur.

The device latches TCF low in hardware until a power cycle or software reset,
so `timingControl` is the latest observed level rather than a second software
latch, and `timingControlFault` is that level inverted. Neither is part of the
read-clear `events` bitmap, because TCF is a device-latched condition and not
an event a host read consumes.

If a failed or short transport attempt may already have reached a destructive
read, `evidenceUncertain` remains set until the application takes the retained
record. The library never fabricates alert evidence that could have been lost.

Every terminal `JobResult` includes its `HardwareEffect`. Inspect that together
with `measurementConfigState()` and `alertConfigState()`:

| State | Meaning for the register family |
|---|---|
| `APPLIED` | The driver verified the desired state by readback. |
| `DIRTY` | A managed write or observed drift requires reconciliation. |
| `UNKNOWN` | Hardware acceptance or retained state is ambiguous. |

Owner samples require `measurementConfigState() == APPLIED`. They can still
run while the alert family needs reconciliation. Verify `alertConfigState()`
before relying on programmed limits, latches or summation settings.

`HardwareEffect::PARTIAL` and `INDETERMINATE` deliberately avoid claiming
rollback after confirmed or ambiguous writes.

The measurement family is the Configuration register alone, so one verified
write restores it to `APPLIED`. The alert family spans ten registers, so a
single verified typed alert setter preserves the family's prior certainty
instead of promoting it; run `startReconcile()` to reach `APPLIED`.

A reconciliation read that proves drift invalidates the affected family's
certainty immediately, even if cancellation or a failed write prevents repair.
An ordinary profile change compares this observation with the retained profile,
so merely requesting a different candidate does not invalidate verified state.

Profile application is verified register by register, but is not an atomic
hardware transaction. A live apply can transiently expose the newly written
Configuration register alongside older alert limits until the job completes;
admit it only under application policy appropriate for the connected load.

If a profile or power-down verification read completes and the masked values
differ, `JobResult::mismatchValid` is true. The result records the first
`mismatchRegister`, `mismatchExpected`, `mismatchActual` and `mismatchMask`.
A transport failure leaves `mismatchValid` false because there was no
comparison. Check `result.status` in both cases.

<a id="power-valid-integration"></a>

### Power-valid integration

PV starts low. It goes high when the monitored bus rails exceed the upper
threshold, stays high through the hysteresis band, and goes low if any rail
falls below the lower threshold. It then requires the upper condition again.
The 10 V upper / 9 V lower values are register defaults, not safe settings for
every board. This contract follows the bundled **TI SBOS576C, September 2025**,
[section 7.3.2.3, Figures 7-1 and 7-2, printed pages 13–14](https://github.com/janhavelka/INA3221/blob/8b2fc66068ead8631e5eaa0b4ca9188c89294a46/docs/INA3221_datasheet.pdf#page=13).

Bus-voltage conversions must run periodically: use a continuous bus mode or
schedule repeated bus-inclusive triggered conversions. Power-down, shunt-only
operation, or stopping subsequent triggers can leave PV stale. Reading alerts
does not acquire a new bus measurement, and a threshold setter does not start
monitoring. The application owns conversion cadence, successful completion and
subsequent PVF observation, and the maximum observation age it can accept for a
power-good decision. The driver supplies no PVF freshness timestamp or expiry;
its conservative conversion scheduling bound is not proof of current rails.

The datasheet narrative requires all three rails; Figure 7-1 describes the
transitions in terms of enabled channels. Follow its explicit wiring rule when
using PV with fewer rails: connect each unused-channel IN− to a used rail and
leave its IN+ floating. Clearing `enabledChannels` bits alone does not qualify
arbitrary floating inputs. Check the selected measurement channels and actual
rail topology together before trusting PV.

Figure 7-2 shows the PV open-drain output stage, pull-up network and optional
divider; the high output depends on VPU and that network. Check the board's
input and output voltages, loading and receiving GPIO limits against
[sections 6.1, 6.3 and 6.5, printed pages 4–5](https://github.com/janhavelka/INA3221/blob/8b2fc66068ead8631e5eaa0b4ca9188c89294a46/docs/INA3221_datasheet.pdf#page=4).
The bus measurement range is 0–26 V; **VPU's 26 V and PV's 6 V absolute maxima
are different stress limits**, not operating targets. Neither an I2C read nor
the 26 V threshold check establishes a GPIO-safe PV level.

`validatePowerValidWindow()` checks requested `lower < upper`, the 0–26,000 mV
range and encodability only. Profile thresholds round to the nearest 8 mV;
distinct requested limits can encode to the same value, so choose encoded
limits that retain the intended hysteresis. Valid shunt-only, power-down and
partially enabled profiles remain supported when PV is not used. Threshold
getters read configuration, and typed setters write/read back a threshold;
neither qualifies wiring, current rails or the complete alert configuration.

`AlertFlags::powerValid` and `AlertSnapshot::powerValid` expose observed PVF:
`true` means PV high, the device's power-valid condition. PVF follows the pin
condition and is not cleared by a Mask/Enable read
([section 7.6.2.16, Table 7-36, printed page 34](https://github.com/janhavelka/INA3221/blob/8b2fc66068ead8631e5eaa0b4ca9188c89294a46/docs/INA3221_datasheet.pdf#page=34)).
The retained snapshot replaces PVF on each successful alert read; it does not
OR-latch it into the CF/SF/WF/CVRF `events`. Cache-only peek/take calls do not
refresh PVF, and taking events leaves that observation cached. Its initial
`false` is not evidence of an observed low pin. Keep the destructive-read and
configuration-certainty rules above: even `APPLIED` verifies register state,
not a fresh board-level power-good decision.

## Deterministic bounds

`maximumJobTransfers()` returns the successful-path ceiling for a valid profile
when triggered CVRF is high on its first eligible check. With all three channels
enabled:

| Job | Maximum callbacks |
|---|---:|
| `INITIALIZE` | 35 |
| `APPLY_PROFILE` | 33 |
| `RECONCILE` | 33 |
| `TRIGGERED_SAMPLE` | 8 |
| `CONTINUOUS_SAMPLE` | 7 |
| `POWER_DOWN` | 3 |

For `N` enabled channels, triggered sampling is bounded by `2 + 2N` on this
success path and continuous sampling by `1 + 2N`. Profile jobs conservatively
count read, optional write, and readback verification for every managed
register; already-matching profiles use fewer calls.

If triggered CVRF is low at the first eligible check, the engine retains the
observed alert bits. A strictly later poll starts a 50 ms wait before the
next check. If another bounded read cannot fit, the engine remains bus-silent
until the absolute deadline.
The fault-path read count is therefore bounded by that deadline, not by the
eight-callback success figure.

With `maxTransfers = 1`, one `pollJob()` call performs at most one synchronous
callback. For a larger budget, the driver divides the remaining effective
deadline across the requested transfers and caps each callback timeout. If the
share rounds to zero, the job terminalizes with `DEADLINE_EXPIRED` without
starting another transfer.

### Conversion timing

`conversionTiming()` exposes datasheet-typical and driver scheduling-maximum
values for one conversion:

| Setting | Typical (µs) | Maximum (µs) |
|---|---:|---:|
| `CT_140US` | 140 | 154 |
| `CT_204US` | 204 | 224 |
| `CT_332US` | 332 | 365 |
| `CT_588US` | 588 | 646 |
| `CT_1100US` | 1,100 | 1,210 |
| `CT_2116US` | 2,116 | 2,328 |
| `CT_4156US` | 4,156 | 4,572 |
| `CT_8244US` | 8,244 | 9,068 |

`maximumCycleTimeUs()` multiplies the applicable shunt/bus maximum by enabled
channel count and averaging sample count. After the trigger callback returns, a
strictly later poll timestamp becomes the conversion-wait origin. The job waits
the maximum cycle plus a fixed 100 µs wake margin, rounded up to milliseconds,
before its first CVRF/alert read. The [HIL guide](docs/HIL.md) explains how
to measure the earliest ready indication separately on hardware.

Before writing the trigger, the driver rejects a deadline that cannot contain
the one-tick origin advance, maximum conversion wait, and successful-path
callback bounds. For the largest three-channel shunt+bus, 1024-sample profile,
the typical cycle is 50,651,136 µs and the scheduling maximum is 55,713,792 µs
before the wake margin. A 1,000 ms deadline is rejected before I2C.

INA3221 registers are volatile and the device has no EEPROM/NVM. There are no
hidden erase, program, or persistence waits.

## Error and health model

All fallible APIs return `Status` with a stable `Err`, an optional numeric
detail, and a static-lifetime message. Transport adapters should preserve a
useful backend code in `detail`. Validation and precondition failures do not
count as transport-health failures.

Tracked initialization transfers do count before `begin()` succeeds, so a
failed first bring-up still preserves `lastError`, timestamps, and counters
while `DriverState` remains `UNINIT`.

`READY`, `DEGRADED`, and `OFFLINE` are passive diagnostics only. `OFFLINE` never
suppresses an admitted transfer; the application owns admission, backoff,
retry, and recovery policy. A tracked success returns health to `READY` and
clears consecutive failures. Totals saturate and remain object-lifetime
diagnostics across bind/unbind cycles.

An identity mismatch during `INITIALIZE` or `recover()` is reported and counted
as a failure. Diagnostic `probe()` uses raw reads and leaves health unchanged.
After a previous successful initialization, an ID mismatch can leave verified
configuration `APPLIED`. If your application requires renewed identity, withhold
samples until a full initialization succeeds. `startReconcile()` skips ID checks.

Do not automatically retry `PARTIAL` or `INDETERMINATE` writes as though no
hardware change occurred. Take the result, inspect certainty/effect, and run
`startReconcile()` or `startInitialize()` under application policy.

## Ownership and concurrency

- One application context owns each object and its bus admission.
- Serialize every method, cache access, and transport callback in that context.
- The class is non-copyable, non-movable, non-reentrant, and not ISR-safe.
- Do not call any driver method from a transport callback.
- The driver owns no I2C instance, task, mutex, queue, retry/recovery policy,
  scheduling policy, or deadline renewal.
- No public method is safe to race with `pollJob()`, `cancelJob()`, `unbind()`,
  or result/cache access.

## Legacy synchronous compatibility

`Config`, `begin()`, direct getters/setters, raw register access,
`readBlocking()`, `probe()`, and `recover()` remain bounded compatibility tools
for standalone bring-up and diagnostics. They are not the recommended
shared-I2C-owner steady path.

`Config` carries per-channel `direction` alongside `shuntResistance`. `begin()`
maps both onto `DeviceProfile::shunts[i]`, and `getConfig()` reports them back,
so `readCurrent()`, `readPower()` and `readChannel()` apply the same sign
convention as the fixed-unit owner path. These direct getters preserve
fractional current.

`getConfig()` returns a cached compatibility view. A successful `writeConfig()`
updates this view, and a confirmed reset restores its hardware defaults.
Both can leave it different from the retained `deviceProfile()`.
`readConfig()`, generic reads and non-reset generic writes leave the view
unchanged. Reconcile to restore and verify the retained profile.

| Compatibility operation | Worst-case transfer behavior |
|---|---|
| `begin()` / `recover()` | Up to 35 synchronous callbacks in one call |
| `probe()` | Two synchronous raw identity reads; no health update |
| Direct measurement read | One callback per data register. Triggered reads can also consume Mask/Enable when readiness is uncached. |
| Typed Configuration or alert-limit setter | Two callbacks: write plus verification readback |
| Summation-channel or alert-latch setter | Three callbacks: consume prior Mask/Enable flags, write, then verify |
| `powerDown()` | Up to three callbacks for read/write/verify |
| `readBlocking()` | Budget-one internal polling plus bounded cooperative polls until timeout |
| Legacy staged APIs | Caller-supplied instruction budget and a derived finite deadline |

Repeated typed setters intentionally keep the same two-/three-callback cost,
even when the requested value is unchanged. The shared verifier also serves
conversion triggers, where an identical Configuration write starts a new
conversion. Reconciliation can skip an already-matching write. Configuration
reads themselves have no side effects (datasheet section 7.6.2.1), so verifying
the trigger write does not consume conversion readiness.

Each callback still has its configured timeout, so a multi-transfer synchronous
call can block for the sum of callback bounds plus local work. Compatibility
calls reject an active production job. Production sample jobs reject a legacy
conversion in progress; lifecycle/recovery jobs abandon that legacy bookkeeping
bus-silently as they take over Configuration reconciliation. Already-matching
registers can skip writes. The `cancelConversion()`
compatibility method provides an explicit bus-silent escape. Diagnostic writes
can make profile certainty `DIRTY` or `UNKNOWN`; reconcile before returning to
the production engine.

The two Mask/Enable setters consume and retain flags before changing settings,
as required by datasheet section 7.6.2.16, and again during verification. A failed
pre-read prevents the write. Writing Mask/Enable does not clear flag status,
so writing zero in its flag positions does not acknowledge events. Every
successful Mask/Enable read, including raw diagnostic reads, hands observed
CVRF to an outstanding legacy conversion.

The staged compatibility methods extend their 32-bit monotonic time input
through one wrap for the active job. Poll at least once per 32-bit clock period.

### Blocking reads

Each non-null `readBlocking()` output requests shunt voltage, bus voltage,
current and power. Its floating-point fields retain the owner sample's
whole-milliamp and whole-milliwatt rounding.
Pass pointers only for enabled channels in `SHUNT_BUS_CONT`
or `SHUNT_BUS_TRIG`. Disabled requests, other modes and missing required clocks
return `INVALID_CONFIG` before I2C. Passing no outputs or an invalid explicit
timeout returns `INVALID_PARAM`.

All requested outputs stay unchanged on any error. A requested bus voltage
outside 0–26,000 mV returns `OUT_OF_RANGE`. Other missing required data returns
`NO_RESULT`. A successful acquisition remains available via `peekLastSample()`
even when the wrapper rejects its data. For single-quantity or partial data,
use the owner jobs and check `enabledChannels`, `validChannels` and each
channel's `validQuantities` in the resulting `SampleBatch`.

For `readBlocking()`, supply the transport's `nowMs` callback for every
triggered acquisition and any explicit timeout of 1 through `INT32_MAX` ms.
Owner jobs use `PollContext::nowMs`. Omitting the timeout or passing `AUTO_BLOCKING_TIMEOUT_MS`
derives a bound from the profile, maximum conversion time, successful-path
transfer count and per-transfer ceiling. Automatic continuous reads can run
without a clock under those callback bounds, with zero capture uptime.
With a clock, elapsed time is wrap-safe and capture uptime stays in the
caller's absolute monotonic domain. Time or transfer progress resets the
stalled-clock guard.

## Installation and integration

### PlatformIO / Arduino

Pin a release tag:

```ini
lib_deps =
  https://github.com/janhavelka/INA3221.git#v3.2.0
```

Then include the public umbrella header:

```cpp
#include "INA3221/INA3221.h"
```

The repository's Arduino example uses project-local glue under
`examples/common/`; that directory is not part of the library API. Adjust
`BoardConfig.h` for the actual board instead of copying its reference pins into
library code.

Repository example and HIL builds exact-pin pioarduino
[`platform-espressif32` `55.03.311`](https://github.com/pioarduino/platform-espressif32/releases/tag/55.03.311),
which supplies Arduino-ESP32 `3.3.11` and ESP-IDF `5.5.5` and requires
PlatformIO Core `6.1.19` or newer. These pins define the repository's example
build inputs. Consuming applications own their platform selection and must
verify their own toolchain and hardware.

### Native ESP-IDF

Add this repository as a component through `EXTRA_COMPONENT_DIRS`, a project
component checkout, or equivalent component-manager integration. The root
`CMakeLists.txt` exports `include/`, compiles `src/INA3221.cpp`, and requests
C++17. With a direct `EXTRA_COMPONENT_DIRS` integration, ESP-IDF derives the
component name from the checkout directory: keep that leaf directory named
`INA3221` when consumers declare `REQUIRES INA3221`, or provide an equivalent
fixed-name wrapper. The native example already uses such an example-local
component shim, so its build does not depend on the checkout directory name.
It is independently compiled with ESP-IDF `6.0.1` and
`driver/i2c_master.h`; that is separate from IDF `5.5.5` bundled inside the
Arduino build above.

See the [native ESP-IDF integration guide](docs/IDF_PORT.md).

## Examples

Both examples probe the bus at startup and verify the selected device during
initialization. The `scan` command displays responding bus addresses and checks
INA3221 identity at `0x40` through `0x43`. Use `scanina` to probe only those
four addresses. Verify that register-pointer writes are safe for devices
sharing those addresses before using either command.

- [Arduino/PlatformIO bring-up CLI](https://github.com/janhavelka/INA3221/blob/main/examples/01_basic_bringup_cli/README.md):
  complete cooperative job control, address/frequency lifecycle, all chip
  setters, retained sample/alert/register-mismatch evidence, adapter
  counters, full diagnostics, framed HIL, stress, and self-test commands.
- [Native ESP-IDF application](https://github.com/janhavelka/INA3221/blob/main/examples/esp_idf/basic/README.md): native
  `app_main`, `driver/i2c_master.h`, `esp_timer`, FreeRTOS waits, fixed C
  buffers, and the same owner-safe workflow without Arduino facades.
- [`examples/common/`](https://github.com/janhavelka/INA3221/tree/main/examples/common): Arduino-example glue only, not
  installed library code.

## Validation

The authoritative local validation matrix is in [CONTRIBUTING.md](CONTRIBUTING.md).
For a quick build smoke check, run the native tests and both Arduino target
builds from the root:

```powershell
.\scripts\pio.cmd test -e native
.\scripts\pio.cmd run -e esp32s3dev
.\scripts\pio.cmd run -e esp32s2dev
```

CI runs native tests and strict host checks, and builds both Arduino targets
and both native ESP-IDF targets.
A static source-contract check is not an ESP-IDF compile. When `idf.py` is not
available, report the corresponding local build as not run.

The reviewed 379-step Arduino HIL result covers a historical **3.1.0** fixture
build. It predates the 3.2.0 fixes and expanded 404-step suite, whose physical
qualification remains **NOT RUN**. See [docs/HIL.md](docs/HIL.md) for exact
source/fixture identity and the separate native-IDF and ESP32-S2 evidence limits.

Doxygen HTML is generated at `docs/doxygen/html/index.html` and is intentionally
ignored by Git. Public headers are checked for undocumented symbols and missing
parameter documentation with warnings treated as errors.

## Documentation map

- [Documentation index](https://github.com/janhavelka/INA3221/blob/main/docs/README.md) — maintained guides and the
  bundled device datasheet.
- [Changelog](CHANGELOG.md) — release history and unreleased changes.
- [Public API header](https://github.com/janhavelka/INA3221/blob/main/include/INA3221/INA3221.h) — authoritative Doxygen contract.
- [Native ESP-IDF integration](docs/IDF_PORT.md) — bus ownership and adapter rules.
- [Hardware-in-the-loop validation](docs/HIL.md) — reproducible fixture run and
  reviewed evidence ledger.
- [INA3221 datasheet](https://github.com/janhavelka/INA3221/blob/8b2fc66068ead8631e5eaa0b4ca9188c89294a46/docs/INA3221_datasheet.pdf) — authoritative
  bundled device reference.

## License

MIT License. See [LICENSE](https://github.com/janhavelka/INA3221/blob/main/LICENSE).
