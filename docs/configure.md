# Configuration

The configuration is a JSON file; the daemon gives the driver its path (`path-config`, see [Use it with a VSCP daemon](daemon.md)). Comments (`// ...` and `/* ... */`) are allowed. Relative paths in it are relative to the folder of the configuration file. On Windows, write paths with `/` (`C:/ProgramData/vscp/spool`) or double each `\` (`C:\\ProgramData\\vscp\\spool`): a single `\` is an escape character in JSON. A sample with all settings is installed as `/usr/share/vscpl2drv-db/vscpl2drv-db.json`.

Only `database` is needed. A complete PostgreSQL example:

```json
{
  "database": {
    "type": "postgresql",
    "host": "db.example.com",
    "name": "vscp",
    "user": "vscp",
    "password-file": "/etc/vscp/vscpl2drv-db.password",
    "options": "sslmode=require"
  },
  "include": ["10", "1040", "1060"],
  "batch": { "size": 500, "max-delay-ms": 200 }
}
```

When the configuration has an error, the driver does not start, and the daemon's log and the system log say what is wrong:

```text
[vscpl2drv-db] VSCPOpen failed (/etc/vscp/vscpl2drv-db.json): database.name is not set
```

## database

| Setting | Default | What |
| --- | --- | --- |
| `type` | (needed) | `sqlite`, `postgresql`, `mariadb` (or `mysql`), `mssql` |
| `path` | | SQLite: the database file. Its folder is made if needed |
| `host` | `localhost` | Server name or address |
| `port` | the database's | 5432 PostgreSQL, 3306 MariaDB/MySQL, 1433 SQL Server |
| `name` | | The database |
| `user`, `password` | | Login |
| `password-file` | | A file whose first line is the password, instead of `password` |
| `options` | | More connection settings, see below |
| `connection-string` | | A complete connection string (PostgreSQL or ODBC); then `host`, `port`, `name`, `user`, `password` and `options` are not used |
| `connect-timeout` | `10` | Seconds to wait for the server when connecting |
| `create-schema` | `true` | Make the tables, indexes and view if they are not there (see [Tables and SQL](sql.md)). Set to `false` when you make them yourself |

What `options` holds depends on the database:

| Database | `options` | Example |
| --- | --- | --- |
| SQLite | PRAGMAs, `name=value` separated by `;` | `"cache_size=-20000;synchronous=FULL"` |
| PostgreSQL | libpq connection keywords, separated by spaces | `"sslmode=verify-full sslrootcert=/etc/vscp/db-ca.pem"` |
| MariaDB, MySQL | `socket`, `ssl-ca`, `ssl-cert`, `ssl-key`, separated by `;` | `"socket=/run/mysqld/mysqld.sock"` |
| SQL Server | ODBC connection attributes, separated by `;` | `"Encrypt=yes;TrustServerCertificate=yes"` |

For SQL Server the driver uses the ODBC driver `ODBC Driver 18 for SQL Server` unless `options` (or `connection-string`) names another with `DRIVER=`, for example `"DRIVER={FreeTDS};TDS_Version=7.4"`. See [Setting up the database](databases.md).

## Which events

Events go through these steps; an event is saved when it passes all of them.

| Setting | Default | What |
| --- | --- | --- |
| `filter.in-filter`, `filter.in-mask` | all events | The standard VSCP filter and mask: `priority,class,type,GUID`. A mask bit set to 1 means the filter bit must match |
| `include` | all | A list of `"class"` or `"class:type"`; when not empty, only these are saved. `*` is any |
| `exclude` | none | A list of `"class"` or `"class:type"` that are not saved |
| `include-guids` | all | A list of GUIDs; when not empty, only events from these are saved. A byte can be `*` (any value) |
| `exclude-guids` | none | A list of GUIDs (also with `*`) whose events are not saved |

Classes and types are numbers, decimal or hex (`0x0a`), or the tokens of the VSCP C headers [vscp-class.h](https://github.com/grodansparadis/vscp/blob/master/src/vscp/common/vscp-class.h) and [vscp-type.h](https://github.com/grodansparadis/vscp/blob/master/src/vscp/common/vscp-type.h), in any case: `VSCP_CLASS1_MEASUREMENT` is 10, `VSCP_TYPE_MEASUREMENT_TEMPERATURE` is 6. Tokens can also be used for the class and type in `filter.in-filter`. A misspelled token stops the driver with an error that names it. The tokens are those of the vscp version the driver is built with.

```json
"include": ["VSCP_CLASS1_MEASUREMENT", "VSCP_CLASS2_MEASUREMENT_STR", "VSCP_CLASS2_MEASUREMENT_FLOAT",
            "VSCP_CLASS1_DATA:VSCP_TYPE_DATA_RELATIVE_STRENGTH"],
"exclude": ["VSCP_CLASS1_MEASUREMENT:VSCP_TYPE_MEASUREMENT_TEMPERATURE"],
"include-guids": [
  "FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:*",
  "FF:FF:FF:FF:FF:FF:FF:F5:01:00:00:00:00:00:00:02"
],
"exclude-guids": ["FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:07"]
```

saves measurements (class 10, and the Level II measurements 1040 and 1060) and CLASS1.DATA relative strength, but not temperatures from class 10; only from the nodes of interface `FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:xx` (except node 07) and from one other node. The same with numbers: `"include": ["10", "1040", "1060", "15:4"], "exclude": ["10:6"]`.

The VSCP filter does the same for one GUID (and mask), class and type:

```json
"filter": {
  "in-filter": "0,VSCP_CLASS1_MEASUREMENT,0,FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:00",
  "in-mask":   "0,0xffff,0,FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:00"
}
```

saves only class 10 events from GUIDs starting with `FF:FF:FF:FF:FF:FF:FF:FE`.

## changed-only

Save a measurement only when its value has changed. A sensor that reports the same temperature every ten seconds then gives a row when the temperature changes, not six rows a minute.

```json
"changed-only": true
```

or, with the options,

```json
"changed-only": {
  "enable": true,
  "min-change": 0.1,
  "max-interval": 900
}
```

| Setting | Default | What |
| --- | --- | --- |
| `enable` | `true` (when the object is there) | `false` turns it off |
| `min-change` | `0` | Smallest change that is saved, in the unit of the measurement. `0`: any change. The value is compared with the last value *saved* for the sensor, so a slow drift is saved once it adds up to `min-change` |
| `max-interval` | `0` | Seconds. Also save an unchanged value when the last one saved for the sensor is this old (by the event time), so the database shows the sensor is still there. `0`: never |

* A sensor is a GUID, class, type, sensor index, unit, zone and subzone: the same as for [aggregates](aggregates.md).
* The first value of each sensor is always saved, also after the driver is restarted (the last saved values are kept in memory only).
* Only measurements are compared. Other events are always saved.
* It only decides which events are saved: [aggregates](aggregates.md) still use every value.
* Events that are filtered out by `filter`, `include` or `exclude` are not seen at all.
* The statistics in the log show how many measurements were not saved.

## timestamp

| Value | What |
| --- | --- |
| `"event"` (default) | When the event happened: the event's own nanosecond time (events with the Unix nanosecond frame), or its date and time (to the second, older events). Events without a time get the time the driver received them |
| `"receive"` | When the driver received the event, in nanoseconds |

## sql

Replace the SQL the driver uses, item by item. Leave an item out, or empty, to use the driver's. A value is the SQL itself, or `file:` and a path to a file with it. See [Tables and SQL](sql.md) for the placeholders and examples.

| Setting | What |
| --- | --- |
| `schema` | Run after connecting when `create-schema` is true |
| `guid-insert` | Save a GUID the first time it is seen |
| `guid-select` | Get the id of a GUID |
| `insert` | Save one event |
| `aggregate-insert` | Save one [aggregate](aggregates.md) row (only used when there are aggregates) |

```json
"sql": { "insert": "file:my-insert.sql" }
```

The placeholders are checked when the driver starts: a misspelled one stops it with an error.

## aggregate

Statistics of the measurements over periods (mean, median, standard deviation, sum, min, max and the last value), saved when each period is done. See [Aggregates](aggregates.md).

```json
"aggregate": {
  "delay": 10,
  "save-events": true,
  "periods": [ { "name": "hour", "period": "1h" }, { "name": "day", "period": "1d" } ]
}
```

## Throughput and buffering

See [High event rates](performance.md) for how these work together.

| Setting | Default | What |
| --- | --- | --- |
| `batch.size` | `500` | Events saved per transaction (1 to 100 000) |
| `batch.max-delay-ms` | `200` | Longest an event waits for a batch to fill up |
| `queue.size` | `100000` | Events kept in memory before the spool is used (at least `batch.size`) |
| `spool.enable` | `true` | Keep events on disk when the queue is full or the database is down. Without it, the oldest events are dropped when the queue is full |
| `spool.path` | `/var/lib/vscp/vscpl2drv-db/spool` | Spool folder (the daemon's user must be able to write to it) |
| `spool.max-size-mb` | `1024` | Largest size of the spool. When full, the oldest spooled events are dropped (and logged) |
| `spool.segment-size-mb` | `16` | Size of each spool file |
| `reconnect.delay` | `1` | Seconds before the first try to reconnect |
| `reconnect.delay-max` | `60` | The wait doubles after each failed try, up to this |
| `statistics-interval` | `300` | Seconds between statistics in the log, `0` for never |

## logging

The same settings as the other VSCP drivers.

| Setting | Default | What |
| --- | --- | --- |
| `console-enable-log` | `true` | Log to the console (standard output) |
| `console-log-level` | `"info"` | `trace`, `debug`, `info`, `warning`, `error`, `critical` or `off` |
| `console-pattern` | `"[vscpl2drv-db %c] [%^%l%$] %v"` | [spdlog pattern](https://github.com/gabime/spdlog/wiki/3.-Custom-formatting) |
| `file-enable-log` | `false` | Log to a file |
| `file-log-level` | `"info"` | As `console-log-level` |
| `file-pattern` | `"[vscpl2drv-db %c] [%^%l%$] %v"` | |
| `file-path` | `/var/log/vscp/vscpl2drv-db.log` | |
| `file-max-size` | `5242880` | Bytes before the log file is rotated |
| `file-max-files` | `7` | Rotated files kept |

`debug: true` adds a debug line for each batch saved (seen with log level `debug`).
