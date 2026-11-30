# Changes in vscpl2drv-db

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- First version: a VSCP Level II driver that saves events in SQLite, PostgreSQL, MariaDB/MySQL or Microsoft SQL Server (ODBC). 64-bit nanosecond timestamps, GUIDs in their own table, measurement value/unit/sensor index, the data bytes. The SQL is in sql/<database>/ and can be replaced in the configuration (placeholders). Events are saved in batches by a worker thread; a disk spool keeps them while the database is down or busy, and they are saved in order afterwards. Documentation in docs/; tests (core, spool, the driver API with SQLite, and test_backends for database servers)

No release has been tagged yet.
