INSERT INTO dbo.vscp_aggregate (name, period_start_ns, period_end_ns, guid_id, vscp_class, vscp_type, sensorindex, unit,
                            zone, subzone, value_count, value_mean, value_median, value_stddev, value_sum, value_min,
                            value_max, value_last, complete)
VALUES (:name, :period_start, :period_end, :guid_id, :class, :type, :sensorindex, :unit, :zone, :subzone, :count,
        :mean, :median, :stddev, :sum, :min, :max, :last, :complete)
