# vscpl2drv-db

**vscpl2drv-db** is a VSCP Level II driver that saves the VSCP events it gets from a VSCP daemon (vscp-tcpip-daemon or vscp-mqtt-daemon) in a database:

* **SQLite 3**: a single file, nothing to set up. Good for a Raspberry Pi or a single machine.
* **PostgreSQL** (10 or later)
* **MariaDB** (10.3 or later) and **MySQL** (8.0 or later)
* **Microsoft SQL Server** (2016 SP1 or later) through ODBC

It works on Linux (also Raspberry Pi, 32 and 64 bit), macOS and Windows.

## What is saved

For every event the driver saves

| Column | What |
| --- | --- |
| `timestamp_ns` | When the event happened, as nanoseconds since 1970-01-01 UTC (a 64-bit integer) |
| `guid_id` | A link to the GUID of the node that sent it. Each GUID is saved once, in its own table (`vscp_guid`) |
| `vscp_class`, `vscp_type` | VSCP class and type |
| `value`, `unit`, `sensorindex` | For measurements: the value as a floating point number, its unit and the sensor index |
| `data` | The data bytes of the event (for all events, also measurements) |

It can also save statistics of the measurements per period (mean, median, standard deviation, sum, min, max and the last value per sensor, for example every hour), with or without each event: see [Aggregates](aggregates.md). With [`changed-only`](configure.md#changed-only) a measurement is only saved when its value has changed.

See [Tables and SQL](sql.md) for the tables and a view with readable times. The SQL the driver uses comes with it, one set per database, and you can replace it with your own: your own tables, only some values, or a stored procedure.

## Built for high event rates

`VSCPWrite` (the daemon handing the driver an event) never waits for the database. Events go to a queue in memory, and a worker thread writes them in batches, many events per transaction. If the database is down or slower than the events come in, the driver keeps them in a spool on disk and saves them, in the order they came, when the database catches up. See [High event rates](performance.md).

Measured on a desktop PC (6 cores) with the database on the same machine:

| Database | Events saved per second |
| --- | --- |
| SQLite | about 65 000 |
| PostgreSQL 17 | 14 000 to 20 000 |
| MariaDB 11.8 | about 10 000 |
| SQL Server 2022 (ODBC) | 13 000 to 15 000 |

## Quick start with SQLite

1. [Build and install](install.md) the driver.
2. Copy the sample configuration and edit it:

   ```bash
   sudo cp /usr/share/vscpl2drv-db/vscpl2drv-db.json /etc/vscp/vscpl2drv-db.json
   ```

   The sample saves to `/var/lib/vscp/vscpl2drv-db/vscp.sqlite3`. The tables are made the first time.
3. Add the driver to the daemon's configuration (`drivers.level2` in `/etc/vscp/vscpd.json`), see [Use it with a VSCP daemon](daemon.md):

   ```json
   {
     "enable": true,
     "name": "database",
     "path-driver": "/var/lib/vscp/drivers/level2/libvscpl2drv-db.so",
     "path-config": "/etc/vscp/vscpl2drv-db.json",
     "guid": "FF:FF:FF:FF:FF:FF:FF:F5:04:00:00:00:00:00:00:00"
   }
   ```
4. Restart the daemon and look at the events:

   ```bash
   sqlite3 /var/lib/vscp/vscpl2drv-db/vscp.sqlite3 \
     "SELECT time_utc, guid, vscp_class, vscp_type, value, unit FROM vscp_event_view ORDER BY id DESC LIMIT 10"
   ```

## License

MIT, see [LICENSE](https://github.com/grodansparadis/vscpl2drv-db/blob/main/LICENSE).
