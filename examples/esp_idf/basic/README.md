# Native ESP-IDF Bring-up CLI

[Back to project README](../../../README.md) ·
[Native integration guide](../../../docs/IDF_PORT.md)

This is a native ESP-IDF application. It uses `app_main`, the ESP-IDF `6.0.1`
`driver/i2c_master.h` API, `esp_timer`, FreeRTOS waits, and fixed C buffers. It
does not include Arduino, Wire, `String`, `Serial`, or a compatibility facade.
This native stack is separate from ESP-IDF `5.5.5` bundled with the repository's
Arduino-ESP32 `3.3.11` build.

## Configure hardware

The example-local defaults are declared near the top of `main/main.cpp`:

| Setting | Example default |
|---|---:|
| SDA | GPIO 8 |
| SCL | GPIO 9 |
| I2C frequency | 400 kHz |
| Transfer timeout | 50 ms |
| INA3221 address | `0x40` |
| CLI line buffer | 128 bytes |

Adjust them for the actual board. Confirm A0 selection, pull-ups, voltage
levels, shunt values, and load limits before connecting a fixture.

## Build and flash

From the repository root:

```bash
idf.py -C examples/esp_idf/basic set-target esp32s3
idf.py -C examples/esp_idf/basic build
idf.py -C examples/esp_idf/basic flash monitor
```

Replace `esp32s3` with `esp32s2` for that target. Running `set-target` rewrites
the example's generated build configuration; retain each target's build log
before switching. Artifacts in the build directory belong to the last target
built, while saved logs retain evidence for their recorded target and revision.

The example-local `components/INA3221/CMakeLists.txt` shim loads the root source
and public include directory under a fixed component name. The build therefore
does not depend on the checkout directory being named `INA3221`. The main
component explicitly depends on the INA3221 core, I2C/GPIO drivers, timer, and
FreeRTOS.

## Demonstrated ownership model

`main/Ina3221IdfI2cTransport.*` is an example-local adapter. After parameter
validation, each library callback makes one `i2c_master_transmit()` or
`i2c_master_transmit_receive()` attempt using the supplied timeout. It preserves
`esp_err_t` in `Status::detail` and performs no hidden retry or recovery.

The application owns bus/device handles and drives zero-I2C bind, budget-one
initialization, triggered fixed-unit sampling, progress inspection, bus-silent
cancellation, and take-once results from one serialized context. Reusable
applications should own their own adapter context beside the central I2C
manager instead of copying the example singleton.

## CLI use

Type `help` for the full command list. Startup probes bus addresses and the
initialization job checks the selected device. The `scan` command also checks
identity at responding addresses from `0x40` through `0x43`. Use `scanina`
for just those addresses. The `freq` command takes hertz from 10000 to 400000. When
initialized, the example verifies identity after changing frequency and
attempts rollback on failure.

`job sample` follows the active triggered or continuous mode. Manual job
starts turn automatic polling off. Use `job step 1` repeatedly or `job auto 1`
after admission. The deadline runs while the console waits for input.

Use a combined shunt and bus mode for `read` and `stress`. For `stress_mix`,
select `mode sbc` with CH1 and CH2 enabled. The summary reports the first
error. Use `diag` to inspect cached evidence and `verify` to check managed
registers on the device. Verification reads Mask/Enable and consumes its
read-clear flags. Adapter counters measure software operations.

## Validation boundary

The repository's static IDF contract check does not compile ESP-IDF:

```bash
python tools/check_idf_example_contract.py
```

Only a successful `idf.py build` transcript proves compiler/linker success for
the selected target and exact revision. Hardware behavior is a separate HIL
claim. See the [integration guide](../../../docs/IDF_PORT.md) for detailed
ownership, timeout mapping, and evidence rules.
The [HIL guide](../../../docs/HIL.md) documents the Arduino fixture workflow;
its COM-port result must not be presented as native-IDF hardware evidence.
