-- vscpl2drv-db schema for MariaDB (10.3 or later) and MySQL (8.0 or later)

CREATE TABLE IF NOT EXISTS vscp_guid (
  id            BIGINT       NOT NULL AUTO_INCREMENT PRIMARY KEY,
  guid          CHAR(47)     NOT NULL UNIQUE,  -- FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:01
  first_seen_ns BIGINT       NOT NULL,         -- First event from it, ns since 1970-01-01 UTC
  name          VARCHAR(255) NULL              -- Free to use, for example a description of the node
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS vscp_event (
  id            BIGINT         NOT NULL AUTO_INCREMENT PRIMARY KEY,
  timestamp_ns  BIGINT         NOT NULL,       -- ns since 1970-01-01 UTC
  guid_id       BIGINT         NOT NULL,
  vscp_class    INT            NOT NULL,
  vscp_type     INT            NOT NULL,
  sensorindex   SMALLINT       NULL,           -- Measurements only
  unit          SMALLINT       NULL,           -- Measurements only
  value         DOUBLE         NULL,           -- Measurements only
  data          VARBINARY(512) NULL,           -- Data bytes of the event
  INDEX vscp_event_timestamp (timestamp_ns),
  INDEX vscp_event_source (guid_id, vscp_class, vscp_type, sensorindex, timestamp_ns),
  CONSTRAINT vscp_event_guid FOREIGN KEY (guid_id) REFERENCES vscp_guid (id)
) ENGINE=InnoDB;

-- Events with readable time and GUID
CREATE OR REPLACE VIEW vscp_event_view AS
  SELECT e.id, e.timestamp_ns,
         FROM_UNIXTIME(e.timestamp_ns / 1000000000.0) AS time_utc,
         g.guid, g.name, e.vscp_class, e.vscp_type, e.sensorindex, e.unit, e.value, e.data
  FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id;
