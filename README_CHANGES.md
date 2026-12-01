# Changes in vscpl2drv-db

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

## 26.12.0 — 2026-12-01

- First version: a VSCP Level II driver that saves events in SQLite, PostgreSQL, MariaDB/MySQL or Microsoft SQL Server (ODBC). 64-bit nanosecond timestamps, GUIDs in their own table, measurement value/unit/sensor index, the data bytes. The SQL is in sql/<database>/ and can be replaced in the configuration (placeholders). Events are saved in batches by a worker thread (PostgreSQL in pipeline mode, SQL Server with ODBC parameter arrays); a disk spool keeps them while the database is down or busy, and they are saved in order afterwards. Documentation in docs/; tests (core, spool, the driver API with SQLite, and test_backends for database servers). Tested with SQLite 3.46, PostgreSQL 17, MariaDB 11.8 and SQL Server 2022 (Microsoft ODBC Driver 18 and FreeTDS)
- Packages: Linux (.deb, .tar.gz), Raspberry Pi OS arm64 and armhf (.deb), macOS (.tar.gz), Windows (.zip)
