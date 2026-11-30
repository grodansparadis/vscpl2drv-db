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
