# INA3221 audit triage

## Independent re-audit, 2026-12-26

The completed implementation at `1c26ffe` passed 164 native tests. Running
that complete suite against the original `3647d51` driver reproduced six
failures. A separate probe confirmed that the old driver allowed two and
six callbacks on a clockless 1 ms budget with one and three channels enabled.
The blocking wrapper needs no further change.

Both CLIs discarded the error code in `stress_mix`. A host probe of each
function with the driver and `FakeBus` reproduced `I2C_ERROR` for invalid
configuration, out-of-range data and a transport timeout. Both now report
the first failure and preserve its code in the HIL frame. The core guard
also catches parenthesized calls and alternate direct include spellings.

All 165 native tests passed, including checks for a reduced final callback
budget, automatic timeout overflow and power overflow on an enabled channel
the caller omitted. A separate 2,624-case host probe covered all eight modes,
channel and output masks, clock and timeout choices, and out-of-range slots.
Both ESP32-S2 and ESP32-S3 built with Arduino and native ESP-IDF 6.0.1.
The 404 default and 407 benchmark dry-run commands matched `3647d51` exactly.
TIM-1 and HIL-1 remain open.

## Implementation update, 2026-12-26

The [implementation task](prompts/01-audit-corrections.md) started at
[`3647d51`](https://github.com/janhavelka/INA3221/tree/3647d51a603fedee98bb8430c3ee9e4b302d2a68)
with 155 passing native tests. The findings below describe the earlier revision.

- **December #1 fixed.** Without a clock, a 1 ms deadline allowed two or six
  1 ms reads. Explicit deadlines and triggered blocking reads now require a
  clock before I2C. Automatic continuous reads still work without one.
- **December #2 fixed.** Disabled, single-quantity and out-of-range requests
  could report success. The wrapper now checks every requested measurement
  before copying any output. The owner retains the batch and its validity masks.
- **May L3 fixed.** The core guard now checks direct framework includes,
  framework identifiers and common allocation constructs. Its lexical checks
  do not expand macros, resolve aliases or evaluate conditional compilation.
- **May M5 and December #3 documented.** See the [README](../README.md) for
  equal-shunt requirements and how to resume sampling after an ID mismatch.
  Recovery policy and timing are unchanged.

The first regression run exposed five failures on the original driver.
All 164 tests passed after the fixes, including nine new cases. Strict
compilation, static and metadata checks, the HIL parser, Doxygen and
packaging passed. Both ESP32-S2 and ESP32-S3 built with Arduino and
native ESP-IDF 6.0.1. Independent review confirmed all six
CLI callers handle errors. The 404 default and 407 benchmark dry-run commands
matched the starting revision. **TIM-1 and HIL-1 remain open** pending
analyzer measurements and identified-fixture testing.

## Original review

Reviewed on 2026-12-26 against [`main` at `e443cf6`](https://github.com/janhavelka/INA3221/tree/e443cf6c06dc05db1dbde5e909f75d9815842013)
(3.2.0). **Keep two functional findings, both in the synchronous
`readBlocking()` compatibility API.** The higher priority is silent loss of
measurement validity. These verdicts supersede the severity labels in the
source reports for this revision.

| Source | Entries reviewed | What remains |
|---|---:|---|
| [December functional audit](#december-functional-audit) | 3 | Fix unavailable outputs (#2) and explicit timeouts without a clock (#1). Treat recovery lockout (#3) as a policy choice. |
| [August code audit and September follow-ups](#august-code-audit-and-september-follow-ups) | 26 | No original defect needs reopening. C1 concerns early cancellation, a different failure from December #1. |
| [May exploration](#may-exploration) | 18 | L3 is a low-priority gap in automated checks. M5 merits a usage warning if deriving total current. |
| [Retained branch follow-ups](#retained-branch-follow-ups) | 3 | PV-1 is resolved. TIM-1 and HIL-1 still need physical evidence. |

These 50 entries include follow-ups and overlapping reports. IDs are local to
each report. A historical fix means the original failure is addressed in the
reviewed software. A reproducible observation counts as a current defect when
it conflicts with the API contract or loses required information.

## December functional audit

The [original assessment](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/docs/functional-audit-2026-12-25.md)
covered `365849e`. Driver, public headers, tests and README were unchanged at
`e443cf6`. A separate C++17 host probe used the register-backed `FakeBus` from
[test_basic.cpp](../test/test_basic.cpp) with a 10 ms transfer ceiling, CH1
enabled, 100 mΩ calibration and continuous shunt + bus mode unless stated.
The probe reset the transfer log after successful initialization.

### 1. Explicit timeout without a clock

**Keep as a contract defect, low severity.** The [public method](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/include/INA3221/INA3221.h#L675-L691)
calls this an overall timeout. [NowMsFn](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/include/INA3221/Config.h#L50-L55)
warns that blocking helpers cannot track wall time without a clock. The
continuous path accepts that combination. Each one-transfer poll sees zero
elapsed time, so [the timeout calculation](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L825-L845)
can grant the full budget again. Transfer progress resets the
[stall guard](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L2327-L2364).

The probe called `readBlocking(&ch1, nullptr, nullptr, 1)` and charged each
successful read its supplied timeout in a counter.
Only the clocked case exposed that counter through `nowMs`. The figures model
allowed transfer time and exclude scheduling and CPU overhead.

| Case with a 1 ms explicit limit | Reads | Modeled total | Outcome |
|---|---:|---:|---|
| CH1, no clock | 2 | 2 ms | `OK` |
| CH1, advancing clock | 1 | 1 ms | `DEADLINE_EXPIRED` before the second read |
| CH1, bus only, no clock | 1 | 1 ms | `OK` |
| All channels enabled, only CH1 requested, no clock | 6 | 6 ms | `OK` |

Individual transfers remain bounded. Triggered reads already reject a missing
clock, and [automatic timeout derivation](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L1240-L1270)
budgets the transfers together. Owner jobs receive time from the caller.
This limited exposure and the documented clock constraint justify lowering
the severity. A regression test should require the two-read case to reject
the request or stop before spending a second 1 ms. Requiring a clock for
explicit elapsed time limits would account for time between callbacks.

### 2. Unavailable measurements reported as successful

**Keep, medium severity.** The [owner path](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L1588-L1616)
skips disabled channels and sets validity masks. The
[blocking copy](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L2364-L2380) ignores both masks, and
`ChannelMeasurement` has no validity field. A real zero and missing data
can look identical. In [v2.0.0](https://github.com/janhavelka/INA3221/blob/bcf1abb62d453421f12847de873241963c32c79a/src/INA3221.cpp#L796-L859)
each requested output went through `readChannel()`, which checked the channel
and mode.

With CH1 registers `0x01 = 0x0050` and `0x02 = 0x1388`, the control yielded
0.4 mV, 5 V, 4 mA and 20 mW. Outputs started at −1 in every field. The probe
compared the outputs of `readBlocking()` with the batch from `peekLastSample()`.
The disabled-only call was `readBlocking(nullptr, &ch2, nullptr, 100)`.

| Request | Evidence in the batch or bus log | Blocking result |
|---|---|---|
| Disabled CH2 alone or with CH1 | `0x01` and `0x02` read, only CH1 valid | `OK`, four zeros for CH2 |
| Disabled CH2, triggered mode with advancing clock | Mask/Enable and CH1 read, only CH1 valid | `OK`, four zeros for CH2 |
| CH1, shunt only or bus only | CH1 valid for its mode, quantity mask `0x05` or `0x02` | `OK`, zeros in unmeasured fields |
| CH1, injected bus word `0x7FF8` | [Conversion](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L463-L480) leaves bus and power validity unset, channel mask zero | `OK`, 32.76 V and 0 mW |

Direct `readChannel(Channel::CH2, out)` returned `INVALID_CONFIG` without I2C
and preserved the sentinel. Both the [Arduino](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/examples/01_basic_bringup_cli/main.cpp#L1148-L1163)
and [IDF](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/examples/esp_idf/basic/main/main.cpp#L535-L551) examples omit
disabled output pointers but print every field of a successful result.

Single-quantity modes are valid owner operations, so checking `validChannels`
alone would still lose information. For the wrapper, validate each requested
channel and its required quantities before copying any output. Cover mixed
requests and unchanged outputs on failure in regression tests.

### 3. Sampling after an identity mismatch

**Remove from the defect list. Preserve as optional hardening.** After a
successful initialization, the probe changed either ID word to zero. Both
`recover()` and the completed `startInitialize()` job reported the corresponding
mismatch. With the test threshold of three failures, health became `DEGRADED`.
Both previously verified register families remained `APPLIED`. A new continuous job read
only CH1, committed a valid batch and restored `READY`. A subsequent
`startReconcile()` read the eleven managed registers without reading either
ID. A failed first `begin()` left sampling unavailable.

[Identity checks](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/src/INA3221.cpp#L1302-L1340) fail before any profile
write. [Configuration certainty](../README.md#alert-evidence-and-configuration-certainty) records register
verification, [health](../README.md#error-and-health-model) tracks communication, and
[`sampleValid`](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/include/INA3221/INA3221.h#L265) indicates a committed batch.
None guarantees renewed identity. The [existing test](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/test/test_basic.cpp#L693-L725)
explicitly permits a direct read after a mismatch. It leaves managed sample
admission unspecified. The probe changed only the ID response, so it cannot
establish that a different physical device supplied the sample.

An application requiring positive identification after a mismatch should
withhold samples until full initialization succeeds. A mandatory driver
lockout would change the admission contract. Configuration-only reconciliation
cannot establish identity.

## August code audit and September follow-ups

Checked the [original findings](https://github.com/janhavelka/INA3221/blob/0c7e6a40ef08bc09c34ff6607afea70e3454952e/docs/CODE_AUDIT.md)
against the [closeout and its named regression tests](CODE_AUDIT.md).
The first 23 IDs refer to the audit of `9c18102`. F1–F3 arose during repair.
Source references below use [INA3221.cpp](../src/INA3221.cpp) at the reviewed revision.

| ID | Verdict | Decisive evidence or correction |
|---|---|---|
| C1 | Fixed | `readBlocking()` extends elapsed time across wrap and resets the spin guard on progress. The fast-polling test covers premature cancellation with a working clock. |
| C2 | Fixed | Typed Configuration setters verify readback before committing the candidate. Full reconciliation was also a recovery route, so “until recover” was too narrow. |
| C3 | Fixed, scope overstated | A stale trigger blocked recovery and direct rebind. Calling `unbind()` or `end()` first was still possible. `cancelConversion()` and lifecycle takeover now clear it without I2C. |
| H1 | Fixed | `readCurrent()`, `readPower()` and `readChannel()` apply direction while preserving fractional milliamps. Legacy configuration carries the sign. |
| H2 | Partly correct, fixed | Sticky OR could hide a later low TCF. Raw polarity was correct. `_retainMaskEnable()` keeps the latest level and its inverse. Neither a second latch nor an assumption of a write on every initialization is justified. |
| H3 | Partly correct, fixed | `_lastCallbackInvoked` rules out an uncertain write on driver-side rejection. Injecting an invalid-parameter status alone never proved a physical attempt. Adapter-local validation must precede bus access. |
| H4 | Fixed with a freshness condition | `readShuntSumRaw()` gates on shunt mode, selection and certainty. A bus-only profile can retain a selection for later use. After changing it, the caller must allow a new cycle. |
| H5 | Fixed in the Arduino example | A fixed Wire timeout justifies refusing a tighter request. `validateTransferContext()` now reports local rejection as `INVALID_CONFIG`. See F3 for budget handling. |
| M1 | Fixed | `writeConfig()` and reset update the legacy view used by readiness checks. The retained desired profile remains available for reconciliation. Arbitrary diagnostic reads do not refresh that view. |
| M2 | Fixed | Typed alert setters verify one register without promoting the whole family. Profile, power-down and typed Mask/Enable pre-reads invalidate observed drift. Full verification can restore certainty. |
| M3 | Fixed | `_finishJobFailure()` maps an interior deadline to `TIMED_OUT` while keeping the write effect separate. Transfer errors have their own classifications. |
| M4 | Fixed, title overstated | Tracked transport outcomes now update counters before initialization. As the original body observed, ID mismatches already had `_recordFailure()`. State transitions still require initialization. |
| M5 | Fixed | `_handleResetWriteEffect()` updates known defaults while preserving real untaken alerts. Clearing all evidence would discard observations. |
| M6 | Fixed for triggered jobs | Low CVRF schedules a 50 ms recheck after a fresh poll origin. Insufficient time forces bus-silent waiting. Direct readiness queries remain caller-paced. |
| M7 | Fixed for the bundled example | The [component shim](../examples/esp_idf/basic/components/INA3221/CMakeLists.txt) supplies a stable name. CI mounts the checkout at `/component-source`. |
| L1 | Fixed, magnitude corrected | `encodeSignedField()` bounds finite inputs before rounding. For a 32-bit `long`, the shunt overflow scale was roughly 85,900 V. The original 85 V estimate was off by three orders of magnitude. |
| L2 | Cleanup complete | Mask `0x7FF8` strips the sign bit. The deleted negative-value branch could never fire. |
| L3 | Fixed | The legacy conversion normalizes invalid disabled shunts. `_validateProfile()` requires positive calibration for enabled channels. |
| L4 | Partly incorrect | [Status.h](../include/INA3221/Status.h) preserves transport and reserved values. `MEASUREMENT_NOT_READY` aliases the live `CONVERSION_NOT_READY` value. No renumbering is needed. |
| L5 | Cleanup complete | The three write-only job fields are gone. `_finishJob()` writes the terminal result directly. |
| L6 | Hardening complete | The [original L6](https://github.com/janhavelka/INA3221/blob/0c7e6a40ef08bc09c34ff6607afea70e3454952e/docs/CODE_AUDIT.md?plain=1#L911-L939) acknowledged the dirty-state warning. Both Mask/Enable setters now compose desired bits from the profile. |
| L7 | Intentional | Successful power-down updates the retained mode. Reconcile and recover keep it. Applying a measurement profile wakes the device. |
| L8 | Resolved individually below | The [consolidated review](https://github.com/janhavelka/INA3221/blob/8b89b4f4b67e40b88b44722e2f8a8f89a8e370b8/docs/CODE_AUDIT.md?plain=1#L583-L591) groups seven items under this ID. |
| F1 | Fixed | Successful Mask/Enable reads, including raw reads and verifier reads, hand observed CVRF to a pending legacy conversion before returning. |
| F2 | Fixed within scope | The [timing guard](../tools/check_core_timing_guard.py) handles the reported literal, digit separator and line-splice cases. It performs lexical checks only. See May L3. |
| F3 | Fixed | Automatic service, manual step and stress polling all call `wireSafeTransferBudget()` in the [Arduino CLI](../examples/01_basic_bringup_cli/main.cpp). The checker counts occurrences, so the three call sites were inspected directly. |

### L8 details

| Item | Disposition |
|---|---|
| Capture time | With a clock, the blocking path uses start plus extended elapsed time. The wrap test checks absolute capture uptime. |
| Callback counts | The [compatibility table](../README.md#legacy-synchronous-compatibility) covers verification and readiness reads. Cached readiness can avoid a new Mask/Enable read. |
| Clock documentation | `NowMsFn` and the README describe health timestamps and the missing-clock limitation. December #1 is the separate overall timeout issue. |
| Comment stripping | The lexer treats `//` inside a literal as data. F2 covers the additional bypasses. |
| Build leftovers | Ignored packages and generated Doxygen pages were local artifacts. Exclude from source defects. |
| Bind postconditions | `bind()` rejects an active job or pending result before clearing prior state on success. |
| Snapshot cursor | The compatibility path saves cursor, timing and readiness evidence before taking the result, including upon cancellation. |

## May exploration

Checked the [18 original findings](https://github.com/janhavelka/INA3221/blob/70e563301dd85845c3a20a6d91d10f8decb43b59/docs/INA3221_INDUSTRY_READINESS_EXPLORATION.md)
against their [source baseline](https://github.com/janhavelka/INA3221/tree/6b17a1b6c58b14df014c879e71fc4ac5e3a25651)
and the [retained branch review](RETAINED_BRANCH_AUDIT.md). These IDs
have different meanings from the August IDs.

| ID | Verdict | Decisive evidence or correction |
|---|---|---|
| H1 | Fixed within a binding | `_readMaskEnableWithTimeout()` retains destructive events and records ambiguous loss. `takeAlertEvents()` acknowledges them. Unbinding explicitly discards cached evidence. |
| H2 | Conditional integration risk | The old `begin()` wrote Configuration after probing. A write before the startup sequence completes **can** disable TC. The current profile job skips matching writes. The [startup warning](../README.md#alert-evidence-and-configuration-certainty) still matters when settings differ. |
| H3 | Resolved by PV-1 | Millivolt limits and verification cover the register window. Mode, wiring and observation age determine whether a product can use PV. No blanket ban on setting thresholds in shunt-only mode is warranted. |
| H4 | Fixed by explicit recovery | `_desiredRegister()` covers all eleven managed registers. Confirmed reset makes both families dirty. Reconcile or recover restores the desired limits. Automatic replay on reset is outside the contract. |
| H5 | Unproven | `maximumCycleTimeUs()` deliberately includes averaging in its scheduling bound. Filter behavior alone cannot establish earliest triggered CVRF. See TIM-1. |
| M1 | Fixed | The [driver](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/include/INA3221/INA3221.h#L289-L302) deletes copy and move construction and assignment. Owner tests assert all four traits. |
| M2 | Compatibility limitation | `tickStatus()`, `readConversionReady()` and `powerDown()` report errors. `end()` performs no I2C. Legacy `tick()`, `conversionReady()` and invalid-channel scalar getters still omit status. |
| M3 | Fixed | `probe()` and initialization preserve transport errors and distinguish the two ID mismatches. December #3 concerns what happens after that error. |
| M4 | Fixed | `writeRegister16()` checks `isWritableRegisterAddress()` before I2C. The register classification test covers the address space. |
| M5 | Narrow to usage guidance | The API returns a shunt-voltage sum. TI §7.3.2.1 calls for equal shunts when using that sum or its limit for total current. Document this constraint if presenting a current calculation. A voltage read alone needs no resistance check. |
| M6 | Fixed for production profiles | Enabled `DeviceProfile` channels require calibration. Legacy `Config` retains 0.1 Ω defaults, so users must check them against the board. |
| M7 | Original partly incorrect | The [old README](https://github.com/janhavelka/INA3221/blob/6b17a1b6c58b14df014c879e71fc4ac5e3a25651/README.md?plain=1#L230) already required a single context. The class now explicitly excludes reentrancy and ISR calls. |
| M8 | Reject as a defect | The [native adapter contract](IDF_PORT.md#ownership-contract) assigns serialization to the application. An ambiguous NACK maps to `I2C_ERROR` with native detail. Guessing the phase could misclassify write effects. |
| M9 | Narrow historical gap fixed | The original ESP32 setup configured a bus timeout but ignored tighter callback requests. The [Wire adapter](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/examples/common/I2cTransport.h#L62-L81) now rejects them before backend access. |
| M10 | Test gap addressed | [ScriptedTransport](../test/support/ScriptedTransport.h) verifies address, timeout, shape and sequence and models destructive reads and injected failures. The simpler fake remains useful for other tests. |
| L1 | Main concern addressed | [Board guidance](../README.md#hardware-and-address-selection) covers Kelvin routing and calibration. [PV guidance](../README.md#power-valid-integration) states the 0–26 V measurement range and separate pin limits. Board qualification remains necessary. |
| L2 | Clarified | [Raw read contracts](https://github.com/janhavelka/INA3221/blob/e443cf6c06dc05db1dbde5e909f75d9815842013/include/INA3221/INA3221.h#L534-L542) specify 16-bit register words. Scaling helpers extract bits 15 through 3. Additional method aliases are optional. |
| L3 | **Keep, low-priority tooling gap** | The timing guard checks five timing calls and `Arduino.h`. September F2 improved parsing. The wider framework and heap checks requested here remain absent. No corresponding use was found in the core. |

For L3, running the guard against individual in-memory snippets flagged
`delay(2)` and `#include <Arduino.h>`. It accepted includes for `Wire.h`,
`driver/i2c_master.h` and `freertos/task.h`, plus `String`, `new`, `malloc`,
`std::vector` and `std::string`. This measures that script alone. Other
compilation checks can catch some of these cases.

## Retained branch follow-ups

| ID | Verdict | Evidence needed or already present |
|---|---|---|
| PV-1 | Documentation resolved | [Power-valid integration](../README.md#power-valid-integration) covers startup, hysteresis, unused inputs, conversion cadence and electrical limits. Product-specific validation stays with HIL-1. |
| TIM-1 | Open timing question | The largest software gate is 9,068 µs × 6 × 1,024 = 55,713,792 µs before margin. Compare repeated trigger-to-CVRF measurements across averaging, modes and channel counts before shortening it. |
| HIL-1 | Open qualification gap | The [hardware ledger](HIL.md#evidence-ledger) records 379 steps on 3.1.0. The current 404-step suite still needs an identified fixture and separate board, pin and target coverage. |

## Verification boundary

Hardware citations follow the [bundled TI SBOS576C, September 2025](INA3221_datasheet.pdf).
Relevant sections are 6.5 for conversion timing, 7.3.2.1–7.3.2.4 for alerts,
7.3.3 for reset, 7.4.1–7.4.2 for averaging and scanning, and 7.6.2.1,
7.6.2.14–7.6.2.20 for registers, including Table 7-36 for flag behavior.
[TI's online SBOS576C](https://www.ti.com/lit/ds/symlink/ina3221.pdf)
checked on the review date carries September 2026 on its pages and moves
the register descriptions to §8.2, including Table 8-34 for Mask/Enable.
Both describe CVRF after conversions complete. Neither supplies the
trigger-to-CVRF measurements sought in TIM-1.

At `e443cf6`, 155/155 native tests passed through `scripts/pio.cmd test -e native`.
The focused probes used g++ 15.2.0 separately from that suite. Strict host
compilation, timing, CLI and IDF contracts, generated version and metadata
checks, and the HIL parser self-test passed. Dry runs listed 404 default
steps and 407 with benchmarking. No firmware builds or physical tests were
performed for this review.
