# vscpl2drv-db

[![Linux](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-linux.yml/badge.svg)](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-linux.yml)
[![macOS](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-macos.yml/badge.svg)](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-macos.yml)
[![Windows](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-windows.yml/badge.svg)](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-windows.yml)
[![Raspberry Pi](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-raspberry-pi.yml/badge.svg)](https://github.com/grodansparadis/vscpl2drv-db/actions/workflows/build-raspberry-pi.yml)

**Documentation:** <https://grodansparadis.github.io/vscpl2drv-db/>

A VSCP Level II driver that saves VSCP events in a database: **SQLite**, **PostgreSQL**, **MariaDB/MySQL** or **Microsoft SQL Server** (through ODBC). For Linux (also Raspberry Pi, 32 and 64 bit), macOS and Windows, with vscp-tcpip-daemon or vscp-mqtt-daemon.

* Every event is saved with a 64-bit nanosecond timestamp, a link to its GUID (each GUID saved once, in its own table), its class and type, and for measurements the value, unit and sensor index; the data bytes for all events.
* The SQL comes with the driver, one set per database ([sql/](sql/)), and can be replaced in the configuration, with placeholders, also with a stored procedure.
* Built for high event rates: events are queued and saved in batches; when the database is down or slower than the events come in, they are kept in a spool on disk and saved in order when it catches up. Tens of thousands of events per second (SQLite), 10 000 to 20 000 (MariaDB, PostgreSQL, SQL Server).
* Aggregates: statistics of the measurements per period (mean, median, standard deviation, sum, min, max and last value per sensor, for example every 15 minutes, hour or day), saved when each period is done, with or without the events themselves.
* `changed-only`: save a measurement only when its value has changed (optionally by at least `min-change`, and at least every `max-interval` seconds).
* Choose which events to save with the VSCP filter and mask, lists of classes and types (numbers or tokens like `VSCP_CLASS1_MEASUREMENT:VSCP_TYPE_MEASUREMENT_TEMPERATURE`) and lists of GUIDs (with `*` for any byte).

## Documentation

In [docs/](docs/README.md):

* [Introduction](docs/README.md)
* [Install and build](docs/install.md)
* [Use it with a VSCP daemon](docs/daemon.md)
* [Configuration](docs/configure.md)
* [Setting up the database](docs/databases.md)
* [Tables and SQL](docs/sql.md)
* [Aggregates](docs/aggregates.md)
* [High event rates](docs/performance.md)
* [Troubleshooting](docs/troubleshooting.md)

## Build

```bash
sudo apt install build-essential cmake ninja-build pkg-config libssl-dev libexpat1-dev \
                 libsqlite3-dev libpq-dev libmariadb-dev unixodbc-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DVSCPL2DRV_DB_BUILD_TESTS=ON
cmake --build build
(cd build && ctest --output-on-failure)
sudo cmake --install build
```

See [Install and build](docs/install.md) for macOS, Windows and the options.

## License

MIT, see [LICENSE](LICENSE).

## Manual as PDF

The whole manual is available as a PDF:
[vscpl2drv-db.pdf](https://github.com/grodansparadis/vscpl2drv-db/releases/download/docs-latest/vscpl2drv-db.pdf) (latest, made from the docs on main).
Every release includes the PDF manual of its own version, made by the
**PDF manual** workflow; see [docs/tools/README.md](docs/tools/README.md).
