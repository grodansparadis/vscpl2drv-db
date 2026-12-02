# Aggregates

Besides saving every event, the driver can work out statistics of the measurements over periods (every 15 minutes, every hour, every day ...) and save one row per sensor when a period is done:

| Statistic | Column |
| --- | --- |
| Number of values | `value_count` |
| Mean (average) | `value_mean` |
| Median | `value_median` |
| Standard deviation | `value_stddev` |
| Sum | `value_sum` |
| Smallest value | `value_min` |
| Largest value | `value_max` |
| Last value: the one with the latest time in the period | `value_last` |

This gives small tables that are fast to query for graphs over months and years, and, with `save-events` set to `false`, a database that holds only the statistics and not every value.

## Configuration

```json
"aggregate": {
  "delay": 10,
  "save-events": true,
  "periods": [
    { "name": "15m",  "period": "15m" },
    { "name": "hour", "period": "1h", "include": ["VSCP_CLASS1_MEASUREMENT"] },
    { "name": "day",  "period": "1d", "include-guids": ["FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:*"] }
  ]
}
```

| Setting | Default | What |
| --- | --- | --- |
| `periods` | (needed) | The aggregates, see below. An empty list: no aggregates |
| `delay` | `10` | Seconds after the end of a period before it is saved, for events that come a little late (0 to 86400) |
| `save-events` | `true` | `false`: only the aggregates are saved, not each event |

Each item of `periods`:

| Setting | Default | What |
| --- | --- | --- |
| `period` | (needed) | The length: seconds (`3600`), or a number with `s`, `m`, `h` or `d` (`"15m"`, `"1h"`, `"1d"`). 1 second to 366 days |
| `name` | the `period` text | Saved with each row (`name` column), so several aggregates can share the table. 1 to 64 characters, each name once |
| `include`, `exclude` | all | Which classes and types, as the [top-level](configure.md#which-events) `include` and `exclude` |
| `include-guids`, `exclude-guids` | all | Which nodes, as the top-level `include-guids` and `exclude-guids` |
| `enable` | `true` | `false` leaves the aggregate out |

Only events that are saved at all (that pass the [filters of the driver](configure.md#which-events)) are aggregated, and of these only the measurements: the events that have a value in `vscp_event` (see [Tables and SQL](sql.md)). An aggregate's own `include` and friends narrow this down further.

The last value is the one with the latest time (see [timestamp](configure.md#timestamp)), not the one received last: a value that comes late from the spool does not replace a newer one. Of values with the same time, the one received last is used. For a meter reading or a counter it is the reading at the end of the period.

Aggregates use every measurement, also those that [`changed-only`](configure.md#changed-only) does not save as events.

## Periods

A period starts at a multiple of its length since 1970-01-01 00:00 UTC: hours start on the hour, days at midnight UTC, `"15m"` at :00, :15, :30 and :45. Use lengths that divide a day (or are whole days) to get periods that line up with the clock. A week (`"7d"`) starts on a Thursday, as 1970-01-01 was one.

An event belongs to the period of its time: its own time, or when the driver received it, as the [`timestamp`](configure.md#timestamp) setting says.

There is one row per period for each sensor: each combination of GUID, class, type, sensor index, unit, zone and subzone that has values in the period. A period without values has no row.

## When a period is saved

A period is done `delay` seconds after it ends: when an event that was received that much later has been handled, or, when no events are waiting, when the clock gets there. Then its row is saved, in the same database, with the same reconnect handling as the events.

* Events are handled in the order they were received, also when the database was down and they come from the [spool](performance.md): the periods are done when the events of that time have been saved, not before.
* An event for a period that is already saved is **late**: it is not in any aggregate (it is still saved as an event). Late events are counted in the statistics in the log. A node whose clock is behind gives late events; use `"timestamp": "receive"` for such nodes, or a longer `delay`.
* When the driver stops, the periods it has values for are saved as they are: `complete` is `0` for those that have not ended yet. After a restart, such a period gets a second row with the values that came after the restart. If the database cannot be reached when the driver stops, these rows are lost (and logged).

## Memory

The median needs all values of a period, so the driver keeps the values of the open periods in memory: 8 bytes per value and aggregate. A sensor that sends every second uses 28 KB for an hour and 690 KB for a day; 100 such sensors with a daily aggregate need about 70 MB. The statistics in the log show how many values are kept (`values`).

## The table

The driver makes the table `vscp_aggregate` (and `vscp_aggregate_view`, with the times as dates and the GUID as text), see [Tables and SQL](sql.md#the-tables). With your own SQL, `sql.aggregate-insert` saves the rows wherever you like, see [Your own SQL](sql.md#aggregates).

Hourly means of a temperature sensor over the last week (PostgreSQL):

```sql
SELECT period_start_utc, value_mean, value_min, value_max
FROM vscp_aggregate_view
WHERE name = 'hour' AND guid = 'FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:01'
  AND vscp_class = 10 AND vscp_type = 6 AND sensorindex = 0
  AND period_start_utc > now() - interval '7 days'
ORDER BY period_start_utc;
```
