# INA3221 functional bug audit

2026-12-25 · [`main` at `365849e325c6`](https://github.com/janhavelka/INA3221/commit/365849e325c6ee4169fa15e4de4224b120aefc98)

**2026-12-26 review — two actionable defects.** The
[individual verdicts and reproductions](AUDIT_TRIAGE.md#december-functional-audit)
retain #2, narrow #1 to explicit timeouts without a clock, and classify #3 as
optional recovery policy. Each section opens with the current verdict,
followed by the original observations, estimate and proposals.

## Scope and evidence

Core owner lifecycle and configuration certainty, fixed-unit and floating-point measurement conversions, alert retention, deadline handling, legacy blocking and staged sampling, relevant contracts and native test coverage.

Compiled the production core with g++ in C++17 mode and a focused deterministic register-backed transport probe. With CH1 enabled, continuous conversion and no clock hook, two conforming 1 ms callback attempts consumed a modeled 2 ms yet readBlocking with a 1 ms overall deadline returned OK. A disabled-only CH2 output returned OK with zero volts despite no CH2 read. After successful begin, changing die ID to zero caused recover to return DIE_ID_MISMATCH while measurement configuration remained APPLIED. The subsequent continuous owner job completed successfully with sampleValid true and channel 1 valid. No physical device or full suite was run.

[`src/INA3221.cpp:364-481`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L364-L481) · [`src/INA3221.cpp:675-846`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L675-L846) · [`src/INA3221.cpp:871-942`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L871-L942) · [`src/INA3221.cpp:1302-1762`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1302-L1762) · [`src/INA3221.cpp:1892-2063`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1892-L2063) · [`src/INA3221.cpp:2297-2380`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L2297-L2380) · [`src/INA3221.cpp:3077-3214`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L3077-L3214) · [`src/INA3221.cpp:3333-3458`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L3333-L3458) · [`include/INA3221/INA3221.h:24-30`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/INA3221.h#L24-L30) · [`include/INA3221/INA3221.h:675-691`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/INA3221.h#L675-L691) · [`test/test_basic.cpp:614-628`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/test/test_basic.cpp#L614-L628) · [`test/test_basic.cpp:693-725`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/test/test_basic.cpp#L693-L725) · [`README.md:291-304`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/README.md#L291-L304) · [`README.md:518-525`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/README.md#L518-L525)

## 1. Blocking continuous reads can exceed the explicit overall timeout without a clock hook

**Keep, low severity.** [The clocked control](AUDIT_TRIAGE.md#1-explicit-timeout-without-a-clock)
stopped at the deadline. The defect requires a tight explicit timeout,
multiple transfers and no clock hook.

**Original estimate — medium.** A host probe charged each successful callback its assigned budget and measured a combined 2 ms against a 1 ms limit. Each callback remains bounded. This affects the no-clock compatibility path.

[`src/INA3221.cpp:2327-2354`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L2327-L2354) · [`src/INA3221.cpp:825-845`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L825-L845) · [`src/INA3221.cpp:3454-3458`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L3454-L3458) · [`include/INA3221/INA3221.h:675-686`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/INA3221.h#L675-L686) · [`include/INA3221/Config.h:174`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/Config.h#L174)

**Reproduction** Configure a continuous shunt-plus-bus profile with only CH1 enabled and omit the optional nowMs hook. Call readBlocking for CH1 with a 1 ms timeout. Both transfer callbacks consume the 1 ms timeout supplied to each.

**Observed behavior** The driver returns OK after a modeled 2 ms of transfer time, exceeding the documented overall timeout. With no clock hook, every poll sees time zero and allows the entire remaining timeout again. The progress-based stall guard does not stop successful transfers.

**Recommended fix** Require a monotonic clock for blocking reads with elapsed-time deadlines, or conservatively debit the complete callback timeout bound on each attempt when a clock is unavailable.

**Regression test** Exercise a continuous one-channel two-register read without nowMs using a fake bus that models each callback consuming its full assigned timeout. A 1 ms overall deadline must reject admission or terminate before a second 1 ms attempt.

## 2. Blocking reads return success and zeros for requested disabled channels

**Keep, medium severity.** [Additional cases](AUDIT_TRIAGE.md#2-unavailable-measurements-reported-as-successful)
show the same loss of validity for individual quantities and an out-of-range bus word.

**Original estimate — medium.** The blocking wrapper overwrote a sentinel with zero and returned success for a disabled output. The staged API exposes channel validity, but the compatibility result has no such mask.

[`include/INA3221/INA3221.h:24-30`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/INA3221.h#L24-L30) · [`include/INA3221/INA3221.h:675-691`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/include/INA3221/INA3221.h#L675-L691) · [`src/INA3221.cpp:1588-1616`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1588-L1616) · [`src/INA3221.cpp:2301-2306`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L2301-L2306) · [`src/INA3221.cpp:2366-2380`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L2366-L2380) · [`src/INA3221.cpp:107-125`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L107-L125)

**Reproduction** Initialize continuous shunt-plus-bus operation with CH1 enabled and CH2 disabled. Call readBlocking(nullptr, &ch2, nullptr, 100).

**Observed behavior** The driver reads the enabled CH1 and returns OK with an all-zero CH2 measurement, although no CH2 measurement exists. The owner result has a valid-channel mask, but the blocking compatibility wrapper discards it and copies the default slot. This can be mistaken for real zero rail voltage or current.

**Recommended fix** Validate every non-null requested channel against the profile and check required quantity validity before populating any output. Return a meaningful error for unavailable requested measurements.

**Regression test** Request only a disabled channel and then request enabled and disabled channels together. Both must report unavailable data and preserve the caller's output on failure. Also cover a mode that cannot supply all ChannelMeasurement quantities.

## 3. Failed identity verification during recovery leaves sampling enabled

**Optional hardening.** [The admission contract](AUDIT_TRIAGE.md#3-sampling-after-an-identity-mismatch)
leaves this decision to the application. The proposed lockout and test below
would require a new policy.

**Original estimate — medium.** A host probe returned a die-ID mismatch and then admitted another sample without rechecking identity. The caller sees the recovery error. The mismatched read alone cannot establish that the physical device was replaced.

[`src/INA3221.cpp:1305-1338`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1305-L1338) · [`src/INA3221.cpp:1063-1101`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1063-L1101) · [`src/INA3221.cpp:774-799`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L774-L799) · [`src/INA3221.cpp:1103-1137`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/src/INA3221.cpp#L1103-L1137) · [`README.md:291-304`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/README.md#L291-L304) · [`test/test_basic.cpp:614-628`](https://github.com/janhavelka/INA3221/blob/365849e325c6ee4169fa15e4de4224b120aefc98/test/test_basic.cpp#L614-L628)

**Reproduction** Successfully initialize the device, then change the responder's die ID to zero. Call recover, which returns DIE_ID_MISMATCH. Submit a continuous production sample job and let its register reads succeed.

**Observed behavior** `recover()` reports `DIE_ID_MISMATCH`. Because identification fails before any profile write, the previous `APPLIED` state remains in place. The next continuous job can publish `sampleValid=true` without another identity check. Successful transfers can also restore `READY`. The probe changed only the returned ID register.

**Recommended fix** Invalidate configuration certainty and production admission on a definite identity mismatch, retaining a recovery path that requires both identity checks and full profile verification before managed sampling resumes. Raw diagnostic access can remain available.

**Regression test** After an initial successful owner initialization, inject each wrong ID independently during reinitialization. Assert sample admission is rejected without register I/O and cannot be restored by a configuration-only reconcile. Restore IDs, initialize successfully and verify sampling resumes.
