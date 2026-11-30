IF NOT EXISTS (SELECT 1 FROM dbo.vscp_guid WHERE guid = :guid) INSERT INTO dbo.vscp_guid (guid, first_seen_ns) VALUES (:guid, :timestamp)
