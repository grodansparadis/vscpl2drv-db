# Use it with a VSCP daemon

vscpl2drv-db is a VSCP Level II driver: a VSCP daemon loads it and gives it events. It works with **vscp-tcpip-daemon** and **vscp-mqtt-daemon**. The daemon gives the driver the events that pass through it (from its other drivers and from clients); the driver saves the ones its configuration selects. The driver sends no events of its own.

## Add the driver to the daemon

Add an entry to the `drivers.level2` list in the daemon's configuration file (`/etc/vscp/vscpd.json` on Linux):

```json
"drivers": {
  "level2": [
    {
      "enable": true,
      "name": "database",
      "path-driver": "/var/lib/vscp/drivers/level2/libvscpl2drv-db.so",
      "path-config": "/etc/vscp/vscpl2drv-db.json",
      "guid": "FF:FF:FF:FF:FF:FF:FF:F5:04:00:00:00:00:00:00:00"
    }
  ]
}
```

| Key | What |
| --- | --- |
| `enable` | `true` to load the driver |
| `name` | A name for it in the daemon's log |
| `path-driver` | The driver library (`.so` on Linux, `.dylib` on macOS, `.dll` on Windows) |
| `path-config` | The driver's [configuration](configure.md) |
| `guid` | The driver's GUID in the daemon (not used by this driver, but the daemon needs one) |

vscp-mqtt-daemon also wants an `mqtt` section in the entry; see its documentation. The driver itself does not use MQTT.

Restart the daemon. Its log, and the driver's own log, show the driver starting:

```text
[vscpl2drv-db] [info] Started: postgresql database, batches of 500, queue 100000, spool /var/lib/vscp/vscpl2drv-db/spool
[vscpl2drv-db] [info] Connected to postgresql (PostgreSQL 17.12)
```

## Folders and permissions

The daemon usually runs as the user `vscp`. That user needs to write to

* the spool folder (`spool.path`, by default `/var/lib/vscp/vscpl2drv-db/spool`)
* the log file, if file logging is on (`logging.file-path`)
* the SQLite file and its folder (SQLite writes more files next to it)

```bash
sudo mkdir -p /var/lib/vscp/vscpl2drv-db /var/log/vscp
sudo chown vscp:vscp /var/lib/vscp/vscpl2drv-db /var/log/vscp
```

The configuration file holds the database password (unless you use `password-file`): make it readable for the daemon only.

```bash
sudo chown root:vscp /etc/vscp/vscpl2drv-db.json
sudo chmod 640 /etc/vscp/vscpl2drv-db.json
```

## Which events are saved

All events the daemon gives the driver, unless the driver's configuration selects fewer: `filter` (the standard VSCP filter and mask on priority, class, type and GUID), then `include` and `exclude` (lists of `class:type`, numbers or tokens like `VSCP_CLASS1_MEASUREMENT`) and `include-guids` and `exclude-guids` (lists of GUIDs). See [Configuration](configure.md#which-events).

Saving thousands of events per second is fine (see [High event rates](performance.md)), but a database grows: select what you need, and delete old rows now and then (see [Tables and SQL](sql.md#keeping-the-database-small)).

## Stopping

When the daemon stops the driver, the driver saves what it still has in memory, for at most about five seconds (and one try to connect if it was not connected). What could not be saved stays in the spool and is saved first the next time the driver starts.
