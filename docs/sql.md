# Tables and SQL

## The tables

The driver makes three tables and two views (the SQL for each database is in [sql/](https://github.com/grodansparadis/vscpl2drv-db/tree/main/sql), and installed in `/usr/share/vscpl2drv-db/sql/`).

**vscp_guid**: one row per node (GUID)

| Column | Type | What |
| --- | --- | --- |
| `id` | 64-bit integer | Key |
| `guid` | text (47) | `FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:01` |
| `first_seen_ns` | 64-bit integer | Time of its first event, ns since 1970-01-01 UTC |
| `name` | text | Not set by the driver: free to use, for example for a description of the node |

**vscp_event**: one row per event

| Column | Type | What |
| --- | --- | --- |
| `id` | 64-bit integer | Key, in the order the events were saved |
| `timestamp_ns` | 64-bit integer | Event time, ns since 1970-01-01 UTC |
| `guid_id` | 64-bit integer | The node, `vscp_guid.id` |
| `vscp_class`, `vscp_type` | integer | Class and type |
| `sensorindex`, `unit` | small integer | Measurements only, else NULL |
| `value` | double | Measurements only, else NULL |
| `data` | binary (up to 512 bytes) | The event's data bytes |

Measurements are all the classes the VSCP helper library decodes: CLASS1.MEASUREMENT (10) and its X1 to X4 variants, CLASS1.DATA (15), the measure-zone and set-value-zone classes, CLASS2.MEASUREMENT_STR (1040), CLASS2.MEASUREMENT_FLOAT (1060), and their CLASS2.LEVEL1 counterparts (512 and up). See [vscp-classes](https://grodansparadis.github.io/vscp-doc-spec/) for what the units of each type are.

There is an index on the time, and one for "the values of one sensor over time" (`guid_id, vscp_class, vscp_type, sensorindex, timestamp_ns`).

**vscp_event_view**: the events with the time as a date (`time_utc`) and the GUID as text, for looking at the data and for tools like Grafana.

**vscp_aggregate**: one row per sensor and period, when there are [aggregates](aggregates.md)

| Column | Type | What |
| --- | --- | --- |
| `id` | 64-bit integer | Key |
| `name` | text (64) | The aggregate's name from the configuration |
| `period_start_ns`, `period_end_ns` | 64-bit integer | The period: its first ns, and the first ns after it, since 1970-01-01 UTC |
| `guid_id` | 64-bit integer | The node, `vscp_guid.id` |
| `vscp_class`, `vscp_type` | integer | Class and type |
| `sensorindex`, `unit`, `zone`, `subzone` | small integer | As the events, NULL if they have none |
| `value_count` | 64-bit integer | Number of values |
| `value_mean`, `value_median`, `value_stddev`, `value_sum`, `value_min`, `value_max` | double | The statistics. `value_stddev` is the sample standard deviation (divided by n - 1), 0 for one value |
| `value_last` | double | The value with the latest time in the period |
| `complete` | small integer | 1, or 0 when it was saved at stop before the period ended |

**vscp_aggregate_view**: the aggregates with the period as dates (`period_start_utc`, `period_end_utc`) and the GUID as text.

## Example queries (PostgreSQL)

The last ten events:

```sql
SELECT time_utc, guid, vscp_class, vscp_type, value, unit FROM vscp_event_view ORDER BY id DESC LIMIT 10;
```

A temperature sensor's values of the last day:

```sql
SELECT to_timestamp(e.timestamp_ns / 1e9) AS time, e.value
FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id
WHERE g.guid = 'FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:01'
  AND e.vscp_class = 10 AND e.vscp_type = 6 AND e.sensorindex = 0
  AND e.timestamp_ns > (extract(epoch FROM now() - interval '1 day') * 1e9)::bigint
ORDER BY e.timestamp_ns;
```

Hourly averages:

```sql
SELECT date_trunc('hour', to_timestamp(timestamp_ns / 1e9)) AS hour, avg(value)
FROM vscp_event WHERE vscp_class = 10 AND vscp_type = 6 GROUP BY 1 ORDER BY 1;
```

The time as a date in the other databases: SQLite `datetime(timestamp_ns / 1e9, 'unixepoch')`, MariaDB/MySQL `FROM_UNIXTIME(timestamp_ns / 1e9)`, SQL Server see `vscp_event_view` in `sql/mssql/schema.sql`.

## Your own SQL

Each of the four SQL items can be replaced in the configuration (`sql` section, see [Configuration](configure.md#sql)). The SQL has placeholders that the driver fills in for each event:

| Placeholder | Value |
| --- | --- |
| `:timestamp` | Event time, ns since 1970-01-01 UTC (64-bit integer) |
| `:receive_timestamp` | When the driver received the event, ns since 1970-01-01 UTC |
| `:guid` | GUID as text |
| `:guid_id` | Id of the GUID (from `guid-select`) |
| `:class`, `:type` | VSCP class and type |
| `:priority` | Priority, 0 (highest) to 7 |
| `:head` | The 16-bit head of the event |
| `:obid` | Object id set by the driver that received the event |
| `:value` | Measurement value (double), NULL if the event is not a measurement |
| `:unit`, `:sensorindex` | Measurement unit and sensor index, NULL if not a measurement |
| `:zone`, `:subzone` | Zone and subzone, NULL if the event has none |
| `:data` | The data bytes (binary) |
| `:data_hex` | The data bytes as hex text (`0A1BFF`) |
| `:size` | Number of data bytes |

A placeholder can be used more than once. Placeholders inside quotes or comments are not replaced, and PostgreSQL's `::type` casts are left alone. When the insert does not use `:guid_id`, the GUID table is not used at all.

Every event is saved with the `insert` SQL, in transactions of `batch.size` events. If a transaction fails because of one bad event (for example a constraint your SQL has), the driver saves that batch one event at a time: only the bad events are lost, and they are logged.

### Example: the time as a timestamp (PostgreSQL)

```json
"sql": {
  "schema": "CREATE TABLE IF NOT EXISTS measurement (time TIMESTAMPTZ NOT NULL, guid TEXT NOT NULL, type INT, sensor INT, unit INT, value DOUBLE PRECISION)",
  "insert": "INSERT INTO measurement VALUES (to_timestamp(:timestamp / 1e9), :guid, :type, :sensorindex, :unit, :value)",
  "guid-insert": "",
  "guid-select": ""
},
"include": ["10"]
```

`guid-insert` and `guid-select` left empty here would mean the driver's own; as this insert does not use `:guid_id`, they are not used. (With [TimescaleDB](https://www.timescale.com/), add `SELECT create_hypertable('measurement', 'time', if_not_exists => TRUE)` to the schema.)

### Example: a stored procedure

PostgreSQL and MariaDB/MySQL:

```json
"sql": { "insert": "CALL save_vscp_event(:timestamp, :guid, :class, :type, :value, :unit, :sensorindex, :data)" }
```

SQL Server:

```json
"sql": { "insert": "EXEC dbo.save_vscp_event :timestamp, :guid, :class, :type, :value, :unit, :sensorindex, :data" }
```

The procedure decides what to keep and where. Make it with `schema` (SQL Server: statements separated by lines with only `GO`) or yourself, with `create-schema: false`.

### Aggregates

`aggregate-insert` saves an [aggregate](aggregates.md) row. It has its own placeholders:

| Placeholder | Value |
| --- | --- |
| `:name` | The aggregate's name |
| `:period_start`, `:period_end` | The period, ns since 1970-01-01 UTC |
| `:period` | Its length in seconds |
| `:guid`, `:guid_id` | The node, as text and as the id of the GUID table |
| `:class`, `:type` | VSCP class and type |
| `:sensorindex`, `:unit`, `:zone`, `:subzone` | NULL if the events have none |
| `:count` | Number of values |
| `:mean`, `:median`, `:stddev`, `:sum`, `:min`, `:max` | The statistics (double) |
| `:last` | The value with the latest time in the period (double) |
| `:last_timestamp` | Its time, ns since 1970-01-01 UTC (not in the driver's table) |
| `:complete` | 1, or 0 when saved at stop before the period ended |

For example, the hourly mean, min and max in a table of your own (PostgreSQL):

```json
"sql": { "aggregate-insert": "INSERT INTO hourly (time, guid, type, sensor, avg, lo, hi) VALUES (to_timestamp(:period_start / 1e9), :guid, :type, :sensorindex, :mean, :min, :max)" }
```

When the schema is your own (`create-schema` false, or your own `schema`), make the table for the aggregates too, or set `aggregate-insert` to SQL for one you have. Without aggregates in the configuration, `aggregate-insert` is not used.

## Keeping the database small

The driver only adds rows. With [aggregates](aggregates.md), the events can be kept for a short time and the aggregates for much longer. Delete old ones now and then, for example from cron, here everything older than 90 days:

```sql
-- PostgreSQL
DELETE FROM vscp_event WHERE timestamp_ns < (extract(epoch FROM now() - interval '90 days') * 1e9)::bigint;
-- MariaDB/MySQL
DELETE FROM vscp_event WHERE timestamp_ns < (UNIX_TIMESTAMP(NOW() - INTERVAL 90 DAY) * 1000000000);
-- SQLite
DELETE FROM vscp_event WHERE timestamp_ns < (strftime('%s', 'now', '-90 days') * 1000000000);
-- SQL Server
DELETE FROM dbo.vscp_event WHERE timestamp_ns < CAST(DATEDIFF_BIG(SECOND, '1970-01-01', DATEADD(DAY, -90, SYSUTCDATETIME())) AS BIGINT) * 1000000000;
```

For very large tables, PostgreSQL's table partitioning by time (or TimescaleDB) drops old data much faster than `DELETE`.
