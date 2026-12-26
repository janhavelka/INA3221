# Documentation

The library contract lives in the [project README](../README.md) and public
headers under [`include/INA3221/`](../include/INA3221/INA3221.h). This directory
contains maintained integration guidance and the primary device datasheet.

## Maintained guides

- [Native ESP-IDF integration](IDF_PORT.md) documents transport ownership,
  deadlines, cooperative jobs, and the native example.
- [Hardware-in-the-loop validation](HIL.md) defines the bounded fixture run,
  coverage boundary, and reviewed evidence ledger.
- The <a href="INA3221_datasheet.pdf">INA3221 datasheet</a> is the authoritative
  bundled device reference (TI SBOS576C, September 2025).
- The [Arduino CLI](../examples/01_basic_bringup_cli/README.md) and
  [ESP-IDF CLI](../examples/esp_idf/basic/README.md) guides cover wiring,
  builds and diagnostic commands.

The [HIL guide](HIL.md#outstanding-hardware-checks) lists the outstanding timing
and hardware checks. Historical reports and completed prompts remain available
in [Git history](https://github.com/janhavelka/INA3221/tree/0915216f815ffcbbb0365e2f17659345ab09c311/docs).

## Generated and validation output

Doxygen HTML is generated under `docs/doxygen/` and is ignored by Git. Generated
HIL reports, serial transcripts, logs, and other run-specific artifacts belong
in a temporary or external directory. The compact reviewed evidence ledger and
reproducible commands are maintained in [HIL.md](HIL.md). Release-relevant
behavior changes belong in the [changelog](../CHANGELOG.md).
