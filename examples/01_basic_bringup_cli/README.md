# Arduino/PlatformIO Bring-up CLI

[Back to project README](../../README.md)

This example is a bring-up and diagnostic application for ESP32-S2/S3 using
Arduino under PlatformIO. It demonstrates the production cooperative owner API
at startup and exposes both production-job and legacy diagnostic commands.

The helper files under `examples/common/` belong to the example only. They are
not installed library code and should not become transport or board policy in
the driver core.

## Configure hardware

Review `examples/common/BoardConfig.h` before building. Its defaults are
reference values, not universal board assignments:

| Setting | Example default |
|---|---:|
| SDA | GPIO 8 |
| SCL | GPIO 9 |
| I2C frequency | 400 kHz |
| Transfer timeout | 50 ms |
| INA3221 address | `0x40` |

The `esp32s3dev` environment additionally assumes 4 MB QIO flash, 2 MB QSPI
PSRAM, and USB Serial/JTAG HWCDC. Adjust or remove the flash/PSRAM settings and
`BOARD_HAS_PSRAM` for a different module; a successful compile does not prove
that the selected memory geometry matches the board.

Confirm voltage levels, pull-ups, A0 address selection, shunt values, and load
limits on the actual fixture before connecting it. Change only the example
configuration for board wiring; the library must not own pins or bus setup.

## Build and run

From the repository root:

```powershell
.\scripts\pio.cmd run -e esp32s3dev
.\scripts\pio.cmd run -e esp32s3dev -t upload
.\scripts\pio.cmd device monitor -e esp32s3dev
```

Use `esp32s2dev` in the same commands for the ESP32-S2 target. The monitor is
configured for 115200 baud and LF line endings in the root `platformio.ini`.
The S3 environment uses USB Serial/JTAG HWCDC. Confirm the fixture's port
before uploading and close the monitor before starting automated tests.

The [HIL guide](../../docs/HIL.md) gives the pinned framework versions,
fixture requirements and commands for a bounded run or a timed soak.

## Startup flow

1. Configure the application-owned bus and probe addresses.
2. Build the transport and a triggered device profile, then call `bind()`.
3. Start initialization with an absolute deadline. The job checks both
   identity registers at the configured address and reconciles the profile.
4. Poll with a budget of one callback per loop pass and take the result.
5. On success, start and consume a fixed-unit triggered sample.

The adapter can reject unsupported parameters before touching the bus.
Otherwise it makes one bounded attempt and keeps the pointer write and read
together. The application owns retries, recovery and scheduling.

ESP32 `TwoWire` exposes a fixed bus-level timeout rather than a tighter timeout
for each callback. Every Arduino owner poll path applies the same admission
rule: automatic service and the `stress_owner` sampler pause bus traffic during
the last fixed-timeout window before a deadline, while `job step` also caps an
oversized budget to `remainingMs / configuredTimeoutMs` and prints the
adjustment. This prevents the driver from requesting a callback bound the
backend cannot honor; a zero safe budget is a deliberate bus-silent poll.

## CLI use

Type `help` or `?` for the authoritative command list. Particularly useful
production-flow commands are:

| Command | Purpose |
|---|---|
| `job progress` / `job result` | Show full cooperative progress or the retained terminal result |
| `job init` / `job apply` / `job reconcile` | Admit lifecycle/profile jobs |
| `job sample` | Sample in the active triggered or continuous mode |
| `job continuous [0\|1]` | Sample a continuous profile, optionally consuming alert flags |
| `job powerdown` | Admit verified power-down |
| `job step <0..255>` / `job auto <0\|1>` | Request a manual transfer budget (capped for the fixed Wire timeout) or select loop servicing |
| `job cancel` | Cancel the active job without I2C |
| `cancel` | Abandon an outstanding legacy conversion without I2C |
| `job lastsample` / `job alerts [take]` | Inspect retained sample and alert evidence |
| `scanina` / `addr` / `init` / `end` | Discover, select, bind, initialize, and unbind addresses `0x40`-`0x43` |
| `freq [10000..400000]` | Inspect or change the bus clock. An initialized device gets an ID check and rollback on failure |
| `profile` / `direction` | Inspect the complete desired profile or set host current polarity |
| `settings` / `drv` / `diag` | Show configuration certainty, complete health, and cache-only aggregate diagnostics |
| `verify` / `mismatch` | Read all 11 managed registers (consumes Mask/Enable flags) or replay a retained mismatch |
| `probe` | Perform raw identity diagnostics |
| `selftest` | Run bounded safe command checks |
| `stress [N]` | Run bounded measurement cycles |
| `stress_mix [N]` | Exercise a bounded mixed-operation sequence |
| `stress_owner [N]` / `stress_freq [N]` | Stress cooperative jobs or alternate 100/400 kHz with ID checks |
| `hilrun` / `hilmark` / `xfer_*` | Frame commands and count adapter operations |

A manual job start turns automatic polling off. Use `job step 1` repeatedly
or `job auto 1` after admission. The deadline runs while the CLI waits for input.

Use `scan` for the bus map and INA3221 identity checks, or `scanina` for
just the four candidate addresses. The `xfer_*` counters report adapter
activity. Use a logic analyzer to verify physical bus traffic.

Both `read` and `stress` need a combined shunt and bus mode. For `stress_mix`,
use `mode sbc` with CH1 and CH2 enabled. Its six operations include a CH1
shunt read and a CH2 bus read. The summary reports the first error.

Raw writes and configuration mutation are diagnostic tools. They can make the
managed profile `DIRTY` or `UNKNOWN`; do not treat the result as production
state until it has been reconciled and verified.

## Validation boundary

A successful build proves compilation for the selected Arduino target. It does
not prove INA3221 identity, scaling, alert wiring, shunt safety, or recovery on
the connected fixture. Use the CLI and a controlled load for those checks, and
retain the exact target/configuration with any HIL evidence. The automated
coverage and explicit non-claims are maintained in the [HIL guide](../../docs/HIL.md).
