# Native ESP-IDF integration

[Documentation index](https://github.com/janhavelka/INA3221/blob/main/docs/README.md) · [Project README](../README.md)

The repository is an ESP-IDF component and its core remains framework-neutral.
The production API is the same under Arduino and ESP-IDF: an application-owned
transport, a complete `DeviceProfile`, and a cooperative job engine. The native
example targets ESP-IDF 6.0.1 and uses the new I2C master driver.
This native target is independent of ESP-IDF `5.5.5` bundled with the
pioarduino/Arduino-ESP32 example build.

## Component boundary

The root `CMakeLists.txt` registers `src/INA3221.cpp` and exports `include/`.
Core headers and source do not include ESP-IDF, FreeRTOS, Arduino, or Wire
headers. `idf_component.yml` declares ESP-IDF component metadata and supported
targets. A consumer that adds the repository root directly through
`EXTRA_COMPONENT_DIRS` must keep the checkout leaf directory named `INA3221`
when its project declares `REQUIRES INA3221`, or supply a fixed-name wrapper.

The repository example uses a fixed-name shim at
`examples/esp_idf/basic/components/INA3221/CMakeLists.txt`. It references the
root source/include paths without deriving the component name from the checkout
directory, so a renamed checkout still satisfies `REQUIRES INA3221`.

The example-local adapter is under
`examples/esp_idf/basic/main/Ina3221IdfI2cTransport.*`. Applications should
normally own an equivalent context alongside their central I2C manager instead
of copying the example singleton.

## Ownership contract

Only the application bus owner calls the driver. It must serialize all API
calls and callbacks in one non-ISR context. The object is non-copyable,
non-movable, non-reentrant, and not ISR-safe. It creates no task or lock and
does not configure pins, clock, pull-ups, or controller timeouts.

Callbacks may reject unsupported parameters with `INVALID_CONFIG` or
`INVALID_PARAM` before backend access. Otherwise, each `I2cWriteFn` callback is
exactly one physical transmit attempt and each `I2cWriteReadFn` callback is one
non-interleaved pointer-write/read attempt. Success means the requested lengths
completed. Callbacks must not retry, recover, reconfigure the bus, interleave a
second device, or call back into the INA3221 object. Owner transfer counters
count callback invocations, including a callback-local validation rejection.

The native adapter:

- uses `i2c_master_transmit()` once for a write;
- uses `i2c_master_transmit_receive()` once for a register read;
- passes the supplied finite millisecond timeout to IDF after rejecting values
  outside the signed IDF range;
- maps `ESP_ERR_TIMEOUT` to `I2C_TIMEOUT` and retains `esp_err_t` in
  `Status::detail`;
- maps other bus failures without hidden retries or recovery.

`ESP_ERR_INVALID_RESPONSE` does not reliably identify the NACK phase of a
combined transfer, so the example maps it to a general I2C error and preserves
the native detail.

Some other backends expose only one bus-level timeout rather than a true
per-call timeout. An owner using such an adapter must cap `maxTransfers` so the
remaining deadline divided across the budget is never tighter than that fixed
timeout, or poll with a zero transfer budget to advance deadline processing
without bus traffic. Waiting does not increase the remaining deadline budget.
The Arduino example demonstrates that admission rule. The native
IDF adapter accepts the driver's per-call timeout directly and needs no such
cap.

## Production flow

1. The application creates and owns the IDF bus/device handles.
2. Fill `TransportConfig` with the single-attempt callbacks, context pointer,
   and default transfer timeout.
3. Fill the complete `DeviceProfile`, including a nonzero fixed-unit shunt
   calibration for every enabled channel.
4. Call `bind()`. It validates and stores the contracts without I2C.
5. Call `startInitialize(nonzeroRequestId, absoluteDeadlineMs)`.
6. From the bus-owner loop, call `pollJob()` with a current monotonic time,
   effective deadline, finite timeout, and normally `maxTransfers = 1`.
7. Inspect cache-only `JobProgress`. When `resultPending` is true, call
   `takeJobResult()` exactly once before starting another job.
8. Use `startTriggeredSample()`, `startContinuousSample()`,
   `startApplyProfile()`, `startReconcile()`, or `startPowerDown()` under the
   same admission policy.

`cancelJob()` publishes a terminal result without using the bus. Take that
result and inspect `HardwareEffect` before calling `unbind()`, which discards
pending results and cached samples without powering down the device. Reconcile
a `DIRTY` or `UNKNOWN` measurement configuration before sampling. Check alert
certainty separately before relying on alert limits or summation settings.
Health is passive telemetry.

The authoritative successful-path callback maxima, triggered-conversion wake
margin, and deadline admission rules are maintained in the root README's
[deterministic-bounds section](https://github.com/janhavelka/INA3221/blob/main/README.md#deterministic-bounds). Budget one
limits each normal service call to one synchronous backend callback.

## Native example

The [native CLI](https://github.com/janhavelka/INA3221/blob/main/examples/esp_idf/basic/README.md)
uses `app_main`, `driver/i2c_master.h`, monotonic time from
`esp_timer_get_time()`, FreeRTOS waits and a fixed 128-byte command buffer.
It demonstrates initialization, sampling, configuration and diagnostics from
one owner. Startup probes bus addresses. The `scan` and `scanina` commands
limit INA3221 identity reads to responding addresses in `0x40` through `0x43`.

## ESP-IDF 6.0.1 build

From the repository root:

```bash
idf.py -C examples/esp_idf/basic set-target esp32s3 build
idf.py -C examples/esp_idf/basic set-target esp32s2 build
```

Do not use the removed command-link driver (`driver/i2c.h`,
`i2c_cmd_link_*`, or `i2c_driver_install`). The example component declares the
split IDF driver dependencies it uses.

## Validation meaning

Static checks verify source contracts only:

```bash
python tools/check_idf_example_contract.py
python tools/check_core_timing_guard.py
python tools/check_metadata_consistency.py
```

CI builds the native example for ESP32-S3 and ESP32-S2 in the ESP-IDF
6.0.1 container. Check the build logs for the exact revision and both targets.
The static checks above cover source contracts only.

Validate identity, scaling, read-clear flags, reconciliation, fault reporting
and recovery separately on an identified native fixture. See the
[hardware validation boundary](HIL.md).

Official references:

- [ESP-IDF 6.0.1 I2C master driver](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32/api-reference/peripherals/i2c.html)
- [ESP-IDF 6.0 peripheral migration guide](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32c6/migration-guides/release-6.x/6.0/peripherals.html)
