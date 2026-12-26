# 01 — Implement and independently verify the INA3221 audit corrections

Execute this as one implementation task on the current branch. Deliver working
code, registered tests, documentation, verification and synchronized commits.
Start with [AGENTS.md](../../AGENTS.md), [CONTRIBUTING.md](../../CONTRIBUTING.md),
[CI](../../.github/workflows/ci.yml) and the [individual audit verdicts](../AUDIT_TRIAGE.md).
The review was committed at `8e998c5941e87fdd074034ff3062f4a3e229811d` on
`main`. Recheck the live tree. Never reset to that commit.

| Source in the review | Deliverable |
|---|---|
| December #2 | Make `readBlocking()` publish complete valid measurements or leave all requested outputs untouched. |
| December #1 | Enforce the explicit timeout contract while preserving automatic continuous reads without a clock. |
| May L3 | Extend the core timing guard's framework checks and add allocation checks. |
| May M5 and December #3 | Document the equal-shunt condition and application-owned recovery decision. Preserve runtime policy. |
| TIM-1 and HIL-1 | Preserve the timing model and report the remaining physical evidence separately. |

The [December report](../functional-audit-2026-12-25.md) contains original
proposals alongside the revised verdicts. Follow the verdicts. Keep the 26
[closed code audit items](../CODE_AUDIT.md) and PV-1 closed unless a fresh
reproduction contradicts the record. IDs repeat across reports.

## Lead and subagents

1. Before editing, fetch and inspect the branch, upstream, divergence, worktree,
   applicable instructions and checks. Fast-forward only when safe. Keep all
   work on the existing branch and worktree. Preserve unrelated work, including
   concurrent changes in the same file. Never stash or overwrite it.
2. **Spawn subagents.** Give one read-only reviewer the lifecycle, deadline,
   measurement and example paths. Give a second the native test coverage,
   checker, CI and documentation contracts. Ask each for a reproduction or
   counterexample per assigned item, the smallest remedy, risks and exact
   source/test references. Have them read the repository rules. The lead
   independently traces the code and reconciles disagreements against evidence.
3. The lead owns integration, shared build directories, all Git mutations and
   CI. Assign disjoint files explicitly if delegating edits. Serialize PlatformIO
   builds and tests. Reserve an independent reviewer for the completed diff.
   If a tool limits concurrency, sequence the reviews and disclose any review
   that could not be obtained. Still perform the self-audit below.
4. Record the starting SHA and baseline results. Add focused failing regression
   cases before the fixes and demonstrate the failure mechanism. If the current
   tree already handles a case, verify it and avoid redundant changes.

## Correct the blocking wrapper

Inspect [the driver](../../src/INA3221.cpp), [public API](../../include/INA3221/INA3221.h),
[configuration](../../include/INA3221/Config.h) and [errors](../../include/INA3221/Status.h).
Trace `readBlocking()` through `_compatibilityDurationMs()`, `_nowMs()`,
`_clampedTransferTimeout()`, both sample starts, `_pollSampleOperation()`,
`convertRawChannel()`, `_finishJobSuccess()` and `takeJobResult()`. Compare
`readChannel()` and `validateMeasurementRead()`. Search all call sites in
both example trees, including aggregate reads, stress and benchmark paths.

Keep the public signature, enum values, data layouts, fixed-unit arithmetic,
direction, rounding and units. Work in the existing wrapper and reuse its
helpers. Preserve the single-owner engine, application-owned bus and clock,
tracked one-attempt transfers, bounded polling and allocation-free core.
Do not add a framework clock, retries, extra register reads, global state,
logging or a second acquisition path.

### Before admitting a job

- Preserve `NOT_INITIALIZED`. Reject all-null outputs and invalid explicit
  timeouts (`0` or above `INT32_MAX`) with `INVALID_PARAM`. Distinguish the
  `AUTO_BLOCKING_TIMEOUT_MS` sentinel (`UINT32_MAX`) **before** normalizing it.
  Keep checked automatic duration derivation and overflow handling.
- Require a monotonic `nowMs` hook for any explicit overall timeout and for
  every triggered blocking read. Return `INVALID_CONFIG` before I2C if absent.
  Keep automatic continuous operation without a hook under its calculated
  callback bounds. Do not tighten `bind()`, `begin()` or owner job requirements.
- Treat each non-null pointer as a request for all four fields. Validate every
  requested slot against the retained `_profile` before starting a sample.
  Reuse `validateMeasurementRead(..., true, true)` or its equivalent. Return
  `INVALID_CONFIG` for disabled requests, either power-down mode, and shunt-only
  or bus-only modes. Preserve these modes for the owner and quantity-specific
  APIs. Never silently enable channels or change the device mode.
- Keep existing job, pending result, legacy conversion and configuration
  certainty guards. A local rejection must neither start nor consume a job,
  disturb an outstanding conversion, touch the bus, acknowledge alerts, change
  cached samples or health, nor modify caller outputs.

### During acquisition and publication

- Preserve one transfer per internal poll, deadline clamping, wrap-safe
  elapsed time, absolute capture time, cooperative yields, the progress-aware
  stall guard and bounded cancellation. Keep existing triggered admission,
  CVRF timing and destructive-read retention. A caller-owned callback or
  yield can overrun its contract. Do not promise preemption or hard real time.
- Take the wrapper's terminal result exactly once. Propagate actual start,
  transfer, deadline, cancellation, arithmetic and result errors unchanged,
  including detail. Never drain a result that predated the call.
- On successful acquisition, **validate all requested outputs before writing
  the first one**. Require a committed batch (`sampleValid`), each requested
  bit in both `enabledChannels` and `validChannels`, and all `Quantity` bits
  for shunt, bus, current and power in each requested `validQuantities`.
  Use named masks. A measured zero is valid. Return `OUT_OF_RANGE` for a
  requested bus result outside 0–26,000 mV, even when that also clears the
  channel bit. Use `NO_RESULT` for an absent batch or otherwise missing
  required data. Check the existing masks and avoid a second conversion formula.
- Apply these extra completeness checks only to requested slots. Keep the
  engine's acquisition of enabled channels and propagation of real job
  failures. Preserve the actual committed batch exposed by `peekLastSample()`
  even if the wrapper cannot represent it. Do not roll back real transfers,
  invent health failures or erase retained alerts. Copy only after all checks
  pass, in the existing mV, V, mA and mW units.

## Regression matrix

Use [FakeBus and the Unity entry point](../../test/test_basic.cpp). Reuse
[owner tests](../../test/test_owner_operations.cpp) and
[ScriptedTransport](../../test/support/ScriptedTransport.h) for exact
sequences where useful. Register every new test through `RUN_TEST` in the
appropriate runner. Keep fake behavior deterministic, opt-in and test-only.
Use a register log and modeled elapsed time instead of sleeping.

Start with CH1 enabled, CH2/CH3 disabled, 100 mΩ, `SHUNT_BUS_CONT`, a working
`nowMs` hook and a 10 ms transfer ceiling unless a row specifies otherwise.
For triggered tests use `begin(cfg)` in the desired mode with an advancing
clock and controlled CVRF. `setMode()` can itself start a legacy conversion.

Seed each output field with a distinct sentinel and check all of them on
failure. After setup, snapshot `readCalls`, `writeCalls` and `maskReadCalls`.
Assert zero deltas on preflight rejection. `FakeBus::clearReadLog()` only
clears the register history. For the timing cases record each callback's
supplied timeout and charge successful reads that duration in a separate
counter. Expose it through `nowMs` only for the clocked control. Enable this
model after setup and keep yield time at zero for these continuous reads.

| Case | Expected result |
|---|---|
| No clock, explicit 1 ms, CH1 requested with one then three channels enabled | First reproduce the old reuse of the 1 ms budget for two then six attempts. After the fix expect `INVALID_CONFIG` before any attempt. Include a larger explicit timeout. |
| Advancing clock, explicit 1 ms | Charge the first successful read 1 ms. Expect one callback bounded to 1 ms and `DEADLINE_EXPIRED` before the second. Check a sufficient deadline succeeds. |
| Automatic timeout, no clock | Continuous full-mode read succeeds. Triggered read returns `INVALID_CONFIG`. Test omitted and explicit sentinel forms. Also reject an explicit triggered timeout without a hook. |
| Range and timing controls | Zero and `INT32_MAX + 1U` reject as invalid arguments. Check the valid upper boundary. Retain wrap, many polls per tick, stalled-clock and default-timeout tests. |
| Only CH2 requested, then CH1 plus disabled CH2 | `INVALID_CONFIG` in continuous and triggered modes. CH1 remains untouched in the mixed request. Include an enabled CH3-only success to catch slot errors. |
| Shunt-only and bus-only, continuous and triggered, plus both power-down encodings | Full blocking request returns `INVALID_CONFIG`. Confirm owner single-quantity samples still have the appropriate validity masks. |
| CH1 shunt word `0x0050`, bus word `0x1388` | Both full modes yield 0.4 mV, 5 V, 4 mA, 20 mW. Check genuine zero, reverse direction and the valid 26 V boundary `0x6590`. |
| Inject bus words `0x6598`, `0x7FF8`, `0xFFF8` | Requested out-of-range data returns `OUT_OF_RANGE`. With two requested enabled channels, make the later one invalid and check atomic publication. Request only the good one and verify success despite the other slot's missing validity. Inspect the cached batch masks. |
| Transport failure after earlier successful reads | Preserve the exact error, prior good sample and real health accounting. No partial output, leaked job or pending result. The next valid read succeeds. |
| Active owner job, untaken result, outstanding legacy trigger, unverified measurement profile | With otherwise valid inputs exercise `JOB_BUSY`, `RESULT_PENDING`, `CONVERSION_BUSY` and `CONFIG_UNKNOWN` respectively. Preserve each prior state and the owner's ability to finish or take its own result. |

Keep existing alert handoff, cancellation, recovery and passive-health tests.
The reviewed baseline had 155 passing native tests. Verify the added cases
actually execute and report the new total.

## Finish the other software follow-ups

### May L3 — extend the existing guard

Extend [check_core_timing_guard.py](../../tools/check_core_timing_guard.py)
in place, using Python 3.11 and the standard library. Keep scanning `src/`
and `include/` only. Retain the five timing-call checks, Arduino include check,
existing lexer tests, failing exit status and actionable file/rule diagnostics.
Exercise the actual production detection logic in the script's self-tests.

- Detect direct quoted and angle includes of `Arduino.h`, `Wire.h`, `driver/…`
  and `freertos/…`. Handle whitespace, comments and line splices. The existing
  lexer masks quoted literals, so preserve real include operands without
  matching a commented-out directive or a line inside a raw string.
- Detect standalone `String`, `Serial`, `TwoWire`, allocation with `new`,
  calls to `malloc`, `calloc` and `realloc`, and qualified `std::vector` and
  `std::string` with optional token spacing. Respect token boundaries.
- Include positive cases for each rule and negative controls for near-miss
  identifiers, `std::string_view`, `= delete`, Doxygen, ordinary and prefixed
  literals, raw strings and continued comments. Exercise split identifiers
  and a real violation after a literal. Keep existing digit-separator cases.
  Explain the lexical limits. No preprocessor, new dependency or CI job is needed.

### Guidance and evidence

- Update [README](../../README.md), public Doxygen for `readBlocking()`,
  `ChannelMeasurement` and the timing hooks, and
  [Unreleased](../../CHANGELOG.md#unreleased). Explain the tighter preconditions,
  statuses, atomic outputs, remaining clockless option, and migration to
  `SampleBatch` with validity masks for partial data. Check both example CLIs
  propagate errors without printing or accumulating invalid measurements.
  Change examples only where a real caller needs it. Keep IDF native.
- **May M5.** Add concise guidance near the shunt-sum reads and limit and in
  the README. Check [bundled TI SBOS576C](../INA3221_datasheet.pdf), September
  2025, §§7.3.2.1 and 7.6.2.14–15. The device sums shunt voltages. Interpreting
  that sum or threshold as total current requires equal shunt resistances.
  Preserve voltage sums with unequal shunts and existing freshness constraints.
- **December #3.** Explain that an ID mismatch during `recover()` or an
  `INITIALIZE` job is reported and counted. Diagnostic `probe()` uses raw reads
  and leaves health unchanged. After prior initialization, a mismatch can
  leave previously verified configuration in place. Applications requiring
  renewed identity should withhold samples until full initialization succeeds.
  Reconciliation alone does not check IDs. Preserve passive health and current
  admission behavior. Do not add a lockout, retries, extra ID reads or
  certainty changes.
- **TIM-1 and HIL-1.** Keep both [follow-ups](../RETAINED_BRANCH_AUDIT.md)
  open. Preserve maximum cycle timing, averaging, wake margin, CVRF gate and
  rechecks. Host tests cannot establish earliest silicon readiness. Leave
  analyzer measurements at AVG 1/4/16/1024 and the identified-fixture
  [hardware procedure](../HIL.md) to physical qualification. Do not select
  a serial port, flash a board or claim hardware results from a dry run.

## Verification

Re-read the live CI commands and run the applicable checks from the root.
On Windows use the repository PlatformIO wrapper exclusively. If it cannot
find the VS Code-managed installation, stop and report that per `AGENTS.md`.
Never install another Core.

```powershell
python tools/check_core_timing_guard.py
.\scripts\pio.cmd test -e native
python tools/check_strict_compile.py
python tools/check_cli_contract.py
python tools/check_idf_example_contract.py
python scripts/generate_version.py check
python tools/check_metadata_consistency.py
python tools/hil_cli_runner.py --parser-self-test
python tools/hil_cli_runner.py --dry-run
python tools/hil_cli_runner.py --dry-run --sample-benchmark
doxygen Doxyfile
.\scripts\pio.cmd run -e esp32s3dev
.\scripts\pio.cmd run -e esp32s2dev
.\scripts\pio.cmd pkg pack
git diff --check
```

Check exit codes individually. Validate documentation links. Compare the
HIL command lists with the baseline (404 default, 407 with benchmarking),
especially aggregate reads, triggered reads and single-quantity polling.
Run native ESP-IDF 6.0.1 S3 and S2 builds as in CI when available. Report
unavailable local checks as `NOT RUN` with reasons. Keep generated output
and private evidence out of commits.

## Self-audit, independent review and delivery

1. Record the actual dispositions and verification in a short dated update
   to [the audit review](../AUDIT_TRIAGE.md) and refresh stale status in the
   [docs index](../README.md). Preserve original reports, baselines and
   hardware evidence. No release, tag, version bump or manual `Version.h` edit.
2. **Audit your own final diff.** Review every changed hunk against the
   regression matrix and `AGENTS.md`. Trace preflight, first and last callback,
   timeout, cancellation, failed transfer and late invalid data. Check busy and
   pending ownership, clock wrap, real zeros, untouched outputs, retained alerts,
   cached masks and test registration. Check every caller of `readBlocking()`
   and verify the guard's new positive and negative controls.
3. **Spawn a fresh read-only subagent to challenge the integrated diff.**
   Give it this prompt, the starting SHA, owned paths and test evidence. Ask it
   to try to disprove each fix, identify regressions or overreach and return
   file/function evidence. Resolve each objection on its merits. Fix confirmed
   problems, repeat affected checks and review the resulting diff again.
4. After relevant checks pass, the lead stages only owned changes, inspects
   the staged diff, runs `git diff --cached --check`, commits and pushes each
   meaningful completed chunk per repository policy. Verify upstream
   synchronization. Never force-push, bypass hooks or weaken tests.
5. Treat the combined runtime and checker changes as substantial. Verify
   the existing CI workflow through terminal results for the **exact final
   pushed SHA**. Use `gh run list --workflow ci.yml --commit <sha>` and
   `gh run watch <run-id> --exit-status` or equivalent. Confirm the run's
   head SHA and all jobs. The current workflow runs on pushes and PRs to
   `main` and has no manual dispatch. Do not change triggers. Diagnose and
   fix failures at their cause, push and recheck the new SHA. If CI cannot
   run or be observed, state the blocker and leave CI explicitly unverified.
6. Report each item's disposition, observed failures before the fixes, tests
   and counts after them, review findings and resolutions, compatibility
   changes, commit IDs, final CI link/status and upstream state. Separate
   software results from outstanding physical qualification.
