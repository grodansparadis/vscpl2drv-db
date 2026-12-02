-- vscpl2drv-db schema for SQLite 3

CREATE TABLE IF NOT EXISTS vscp_guid (
  id            INTEGER PRIMARY KEY,
  guid          TEXT    NOT NULL UNIQUE,  -- FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:01
  first_seen_ns INTEGER NOT NULL,         -- First event from it, ns since 1970-01-01 UTC
  name          TEXT    NULL              -- Free to use, for example a description of the node
);

CREATE TABLE IF NOT EXISTS vscp_event (
  id            INTEGER PRIMARY KEY,
  timestamp_ns  INTEGER NOT NULL,         -- ns since 1970-01-01 UTC
  guid_id       INTEGER NOT NULL REFERENCES vscp_guid (id),
  vscp_class    INTEGER NOT NULL,
  vscp_type     INTEGER NOT NULL,
  sensorindex   INTEGER NULL,             -- Measurements only
  unit          INTEGER NULL,             -- Measurements only
  value         REAL    NULL,             -- Measurements only
  data          BLOB    NULL              -- Data bytes of the event
);

CREATE INDEX IF NOT EXISTS vscp_event_timestamp ON vscp_event (timestamp_ns);
CREATE INDEX IF NOT EXISTS vscp_event_source ON vscp_event (guid_id, vscp_class, vscp_type, sensorindex, timestamp_ns);

-- Events with readable time and GUID
CREATE VIEW IF NOT EXISTS vscp_event_view AS
  SELECT e.id, e.timestamp_ns,
         strftime('%Y-%m-%dT%H:%M:%f', e.timestamp_ns / 1000000000.0, 'unixepoch') AS time_utc,
         g.guid, g.name, e.vscp_class, e.vscp_type, e.sensorindex, e.unit, e.value, e.data
  FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id;

-- Measurement statistics per period (the aggregate section of the configuration)
CREATE TABLE IF NOT EXISTS vscp_aggregate (
  id              INTEGER PRIMARY KEY,
  name            TEXT    NOT NULL,         -- The aggregate's name from the configuration
  period_start_ns INTEGER NOT NULL,         -- First ns of the period, since 1970-01-01 UTC
  period_end_ns   INTEGER NOT NULL,         -- First ns after the period
  guid_id         INTEGER NOT NULL REFERENCES vscp_guid (id),
  vscp_class      INTEGER NOT NULL,
  vscp_type       INTEGER NOT NULL,
  sensorindex     INTEGER NULL,
  unit            INTEGER NULL,
  zone            INTEGER NULL,
  subzone         INTEGER NULL,
  value_count     INTEGER NOT NULL,         -- Values in the period
  value_mean      REAL    NOT NULL,
  value_median    REAL    NOT NULL,
  value_stddev    REAL    NOT NULL,         -- Sample standard deviation (n - 1), 0 for one value
  value_sum       REAL    NOT NULL,
  value_min       REAL    NOT NULL,
  value_max       REAL    NOT NULL,
  value_last      REAL    NOT NULL,  -- The value with the latest time in the period
  complete        INTEGER NOT NULL          -- 1, or 0 when written at stop before the period ended
);

CREATE INDEX IF NOT EXISTS vscp_aggregate_period ON vscp_aggregate (period_start_ns);
CREATE INDEX IF NOT EXISTS vscp_aggregate_source ON vscp_aggregate (guid_id, vscp_class, vscp_type, sensorindex, name, period_start_ns);

-- Aggregates with readable times and GUID
CREATE VIEW IF NOT EXISTS vscp_aggregate_view AS
  SELECT a.id, a.name,
         strftime('%Y-%m-%dT%H:%M:%S', a.period_start_ns / 1000000000, 'unixepoch') AS period_start_utc,
         strftime('%Y-%m-%dT%H:%M:%S', a.period_end_ns / 1000000000, 'unixepoch') AS period_end_utc,
         g.guid, g.name AS guid_name, a.vscp_class, a.vscp_type, a.sensorindex, a.unit, a.zone, a.subzone,
         a.value_count, a.value_mean, a.value_median, a.value_stddev, a.value_sum, a.value_min, a.value_max,
         a.value_last,
         a.complete
  FROM vscp_aggregate a JOIN vscp_guid g ON g.id = a.guid_id;
