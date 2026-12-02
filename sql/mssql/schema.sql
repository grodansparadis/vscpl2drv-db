-- vscpl2drv-db schema for Microsoft SQL Server (2016 SP1 or later)

IF OBJECT_ID(N'dbo.vscp_guid', N'U') IS NULL
CREATE TABLE dbo.vscp_guid (
  id            BIGINT IDENTITY(1,1) NOT NULL PRIMARY KEY,
  guid          CHAR(47)      NOT NULL CONSTRAINT vscp_guid_guid UNIQUE,  -- FF:FF:...:01
  first_seen_ns BIGINT        NOT NULL,  -- First event from it, ns since 1970-01-01 UTC
  name          NVARCHAR(255) NULL       -- Free to use, for example a description of the node
);
GO

IF OBJECT_ID(N'dbo.vscp_event', N'U') IS NULL
CREATE TABLE dbo.vscp_event (
  id            BIGINT IDENTITY(1,1) NOT NULL PRIMARY KEY,
  timestamp_ns  BIGINT         NOT NULL,  -- ns since 1970-01-01 UTC
  guid_id       BIGINT         NOT NULL CONSTRAINT vscp_event_guid REFERENCES dbo.vscp_guid (id),
  vscp_class    INT            NOT NULL,
  vscp_type     INT            NOT NULL,
  sensorindex   SMALLINT       NULL,      -- Measurements only
  unit          SMALLINT       NULL,      -- Measurements only
  value         FLOAT          NULL,      -- Measurements only
  data          VARBINARY(512) NULL       -- Data bytes of the event
);
GO

IF NOT EXISTS (SELECT 1 FROM sys.indexes WHERE name = N'vscp_event_timestamp')
CREATE INDEX vscp_event_timestamp ON dbo.vscp_event (timestamp_ns);
GO

IF NOT EXISTS (SELECT 1 FROM sys.indexes WHERE name = N'vscp_event_source')
CREATE INDEX vscp_event_source ON dbo.vscp_event (guid_id, vscp_class, vscp_type, sensorindex, timestamp_ns);
GO

-- Events with readable time and GUID (datetime2 has 100 ns resolution)
CREATE OR ALTER VIEW dbo.vscp_event_view AS
  SELECT e.id, e.timestamp_ns,
         DATEADD(NANOSECOND, (e.timestamp_ns % 1000000000),
                 DATEADD(SECOND, (e.timestamp_ns / 1000000000) % 86400,
                         DATEADD(DAY, e.timestamp_ns / 86400000000000,
                                 CAST('1970-01-01' AS DATETIME2(7))))) AS time_utc,
         g.guid, g.name, e.vscp_class, e.vscp_type, e.sensorindex, e.unit, e.value, e.data
  FROM dbo.vscp_event e JOIN dbo.vscp_guid g ON g.id = e.guid_id;
GO

-- Measurement statistics per period (the aggregate section of the configuration)
IF OBJECT_ID(N'dbo.vscp_aggregate', N'U') IS NULL
CREATE TABLE dbo.vscp_aggregate (
  id              BIGINT IDENTITY(1,1) NOT NULL PRIMARY KEY,
  name            NVARCHAR(64) NOT NULL,  -- The aggregate's name from the configuration
  period_start_ns BIGINT       NOT NULL,  -- First ns of the period, since 1970-01-01 UTC
  period_end_ns   BIGINT       NOT NULL,  -- First ns after the period
  guid_id         BIGINT       NOT NULL CONSTRAINT vscp_aggregate_guid REFERENCES dbo.vscp_guid (id),
  vscp_class      INT          NOT NULL,
  vscp_type       INT          NOT NULL,
  sensorindex     SMALLINT     NULL,
  unit            SMALLINT     NULL,
  zone            SMALLINT     NULL,
  subzone         SMALLINT     NULL,
  value_count     BIGINT       NOT NULL,  -- Values in the period
  value_mean      FLOAT        NOT NULL,
  value_median    FLOAT        NOT NULL,
  value_stddev    FLOAT        NOT NULL,  -- Sample standard deviation (n - 1), 0 for one value
  value_sum       FLOAT        NOT NULL,
  value_min       FLOAT        NOT NULL,
  value_max       FLOAT        NOT NULL,
  value_last      FLOAT        NOT NULL,  -- The value with the latest time in the period
  complete        SMALLINT     NOT NULL   -- 1, or 0 when written at stop before the period ended
);
GO

IF NOT EXISTS (SELECT 1 FROM sys.indexes WHERE name = N'vscp_aggregate_period')
CREATE INDEX vscp_aggregate_period ON dbo.vscp_aggregate (period_start_ns);
GO

IF NOT EXISTS (SELECT 1 FROM sys.indexes WHERE name = N'vscp_aggregate_source')
CREATE INDEX vscp_aggregate_source ON dbo.vscp_aggregate (guid_id, vscp_class, vscp_type, sensorindex, name, period_start_ns);
GO

-- Aggregates with readable times and GUID
CREATE OR ALTER VIEW dbo.vscp_aggregate_view AS
  SELECT a.id, a.name,
         DATEADD(SECOND, (a.period_start_ns / 1000000000) % 86400,
                 DATEADD(DAY, a.period_start_ns / 86400000000000, CAST('1970-01-01' AS DATETIME2(0)))) AS period_start_utc,
         DATEADD(SECOND, (a.period_end_ns / 1000000000) % 86400,
                 DATEADD(DAY, a.period_end_ns / 86400000000000, CAST('1970-01-01' AS DATETIME2(0)))) AS period_end_utc,
         g.guid, g.name AS guid_name, a.vscp_class, a.vscp_type, a.sensorindex, a.unit, a.zone, a.subzone,
         a.value_count, a.value_mean, a.value_median, a.value_stddev, a.value_sum, a.value_min, a.value_max,
         a.value_last,
         a.complete
  FROM dbo.vscp_aggregate a JOIN dbo.vscp_guid g ON g.id = a.guid_id;
GO
