# SQL used by vscpl2drv-db

One folder per database type. These files are compiled into the driver and
used when the configuration does not set its own SQL (`sql` section).

| File | When it runs |
| --- | --- |
| `schema.sql` | Once after connecting, when `create-schema` is true. Must be safe to run again (`IF NOT EXISTS`). Statements are separated by `;` or by a line with only `GO`. |
| `guid-insert.sql` | When an event comes from a GUID that is not known yet: insert it if it is not there. |
| `guid-select.sql` | Right after `guid-insert.sql`: return the id of the GUID (one row, one column). |
| `insert.sql` | Once for every event that is saved. |
| `aggregate-insert.sql` | Once for every aggregate row (a sensor's statistics for a period), when the configuration has aggregates. Its placeholders are in the documentation (Tables and SQL, Aggregates). |

Named placeholders (`:name`) are replaced with the values of the event:

| Placeholder | Value |
| --- | --- |
| `:timestamp` | Event time, nanoseconds since 1970-01-01 UTC (64-bit integer) |
| `:guid` | GUID as text, `FF:FF:...:01` (47 characters) |
| `:guid_id` | Id of the GUID in the GUID table (from `guid-select.sql`) |
| `:class`, `:type` | VSCP class and type |
| `:priority` | Priority, 0 (highest) to 7 |
| `:head` | The 16-bit head |
| `:obid` | Object id set by the driver that received the event |
| `:value` | Measurement value (double), NULL if the event is not a measurement |
| `:unit` | Measurement unit, NULL if not a measurement |
| `:sensorindex` | Sensor index, NULL if not a measurement (or none) |
| `:zone`, `:subzone` | Zone and subzone, NULL if the event has none |
| `:data` | The data bytes (binary) |
| `:data_hex` | The data bytes as hex text (`0A1BFF`) |
| `:size` | Number of data bytes |
| `:receive_timestamp` | When the driver got the event, nanoseconds since 1970-01-01 UTC |
