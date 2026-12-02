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

-- Measurement statistics per period (the aggregate section of the configuration)
CREATE TABLE IF NOT EXISTS vscp_aggregate (
  id              BIGINT      NOT NULL AUTO_INCREMENT PRIMARY KEY,
  name            VARCHAR(64) NOT NULL,        -- The aggregate's name from the configuration
  period_start_ns BIGINT      NOT NULL,        -- First ns of the period, since 1970-01-01 UTC
  period_end_ns   BIGINT      NOT NULL,        -- First ns after the period
  guid_id         BIGINT      NOT NULL,
  vscp_class      INT         NOT NULL,
  vscp_type       INT         NOT NULL,
  sensorindex     SMALLINT    NULL,
  unit            SMALLINT    NULL,
  zone            SMALLINT    NULL,
  subzone         SMALLINT    NULL,
  value_count     BIGINT      NOT NULL,        -- Values in the period
  value_mean      DOUBLE      NOT NULL,
  value_median    DOUBLE      NOT NULL,
  value_stddev    DOUBLE      NOT NULL,        -- Sample standard deviation (n - 1), 0 for one value
  value_sum       DOUBLE      NOT NULL,
  value_min       DOUBLE      NOT NULL,
  value_max       DOUBLE      NOT NULL,
  value_last      DOUBLE      NOT NULL,  -- The value with the latest time in the period
  complete        SMALLINT    NOT NULL,        -- 1, or 0 when written at stop before the period ended
  INDEX vscp_aggregate_period (period_start_ns),
  INDEX vscp_aggregate_source (guid_id, vscp_class, vscp_type, sensorindex, name, period_start_ns),
  CONSTRAINT vscp_aggregate_guid FOREIGN KEY (guid_id) REFERENCES vscp_guid (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Aggregates with readable times and GUID
CREATE OR REPLACE VIEW vscp_aggregate_view AS
  SELECT a.id, a.name,
         FROM_UNIXTIME(a.period_start_ns DIV 1000000000) AS period_start_utc,
         FROM_UNIXTIME(a.period_end_ns DIV 1000000000) AS period_end_utc,
         g.guid, g.name AS guid_name, a.vscp_class, a.vscp_type, a.sensorindex, a.unit, a.zone, a.subzone,
         a.value_count, a.value_mean, a.value_median, a.value_stddev, a.value_sum, a.value_min, a.value_max,
         a.value_last,
         a.complete
  FROM vscp_aggregate a JOIN vscp_guid g ON g.id = a.guid_id;
