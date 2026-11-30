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
