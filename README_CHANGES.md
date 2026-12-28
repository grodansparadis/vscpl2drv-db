# Changes in vscpl2drv-db

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- Docs: link to the documentation at the top of the README
- vscp library b77097bc: VSCP event dates read from JSON and XML were one month late, and the legacy JSON key `vscpObId` is read
- Docs: install with apt from the VSCP apt repository, https://apt.vscp.org
- `changed-only`: save a measurement only when its value has changed from the last one saved for the sensor; `min-change` (smallest change saved) and `max-interval` (save an unchanged value when the last one saved is this old). Other events are always saved, and aggregates still use every value. The log statistics show how many were not saved. See docs/configure.md
- Aggregates: the last value of each period (the one with the latest time): new column `value_last` in `vscp_aggregate` and its view, placeholders `:last` and `:last_timestamp` for `aggregate-insert`
- Aggregates: statistics of the measurements over periods (`aggregate.periods`, for example `"15m"`, `"1h"`, `"1d"`), saved per sensor when a period is done: count, mean, median, sample standard deviation, sum, min and max. New table `vscp_aggregate` and view `vscp_aggregate_view`, new SQL item `aggregate-insert`. Each aggregate can have its own `include`/`exclude` and `include-guids`/`exclude-guids`. `aggregate.save-events: false` saves only the aggregates. Periods are done after `aggregate.delay` seconds, also when the events come from the spool after the database was down. See docs/aggregates.md
- The Linux packages install the SQL files and the sample configuration under /usr/share/vscpl2drv-db, as the documentation says (they went to /usr/local/share)

## 26.12.3 — 2026-12-01

- Built with vscp v26.12.1.3 (was b1a9447a). Its `vscp_getMeasurementZone()` gives the right zone for CLASS2.MEASUREMENT_STR/FLOAT, so the driver no longer reads zone and subzone of these from the data itself

## 26.12.2 — 2026-12-01

- Classes and types in `include`, `exclude` and the class and type of `filter.in-filter` can be the tokens of vscp-class.h and vscp-type.h (`VSCP_CLASS1_MEASUREMENT:VSCP_TYPE_MEASUREMENT_TEMPERATURE`), in any case. The table is generated from the headers of the vscp version the driver is built with
- `include-guids` and `exclude-guids`: lists of GUIDs to save events from, or not; a byte can be `*` (any value), so one entry can cover all nodes of an interface

## 26.12.1 — 2026-12-01

- Windows package: the DLLs the driver needs (libpq, libmariadb, OpenSSL, zlib) and the MSVC runtime are installed next to the driver. In 26.12.0 the zip had only the driver, which could not be loaded without vcpkg. The daemons load drivers with `LOAD_WITH_ALTERED_SEARCH_PATH`, so DLLs next to the driver are found
- The Linux amd64 packages are built on Debian 12 (bookworm): the .deb installs on Debian 12 and 13 and Ubuntu 24.04 (built on Ubuntu 24.04 it needed glibc 2.38)
- New test load_driver: a program that links nothing loads the driver as the daemons do and opens it with SQLite. CI runs it on the unpacked Windows zip with only Windows on PATH, and on the installed .deb (amd64, Raspberry Pi arm64)

## 26.12.0 — 2026-12-01

Tagged, not released (see 26.12.1).


- First version: a VSCP Level II driver that saves events in SQLite, PostgreSQL, MariaDB/MySQL or Microsoft SQL Server (ODBC). 64-bit nanosecond timestamps, GUIDs in their own table, measurement value/unit/sensor index, the data bytes. The SQL is in sql/<database>/ and can be replaced in the configuration (placeholders). Events are saved in batches by a worker thread (PostgreSQL in pipeline mode, SQL Server with ODBC parameter arrays); a disk spool keeps them while the database is down or busy, and they are saved in order afterwards. Documentation in docs/; tests (core, spool, the driver API with SQLite, and test_backends for database servers). Tested with SQLite 3.46, PostgreSQL 17, MariaDB 11.8 and SQL Server 2022 (Microsoft ODBC Driver 18 and FreeTDS)
- Packages: Linux (.deb, .tar.gz), Raspberry Pi OS arm64 and armhf (.deb), macOS (.tar.gz), Windows (.zip)
