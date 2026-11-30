INSERT INTO vscp_guid (guid, first_seen_ns) VALUES (:guid, :timestamp) ON CONFLICT (guid) DO NOTHING
