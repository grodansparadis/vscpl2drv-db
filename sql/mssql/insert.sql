INSERT INTO dbo.vscp_event (timestamp_ns, guid_id, vscp_class, vscp_type, sensorindex, unit, value, data)
VALUES (:timestamp, :guid_id, :class, :type, :sensorindex, :unit, :value, :data)
