# Troubleshooting

## The log

The driver logs to the console (shown in the daemon's log, for example `journalctl -u vscpd`) and, with `file-enable-log`, to its own file. Every `statistics-interval` seconds (default 5 minutes) it logs what it has done:

```text
[vscpl2drv-db] [info] received 48871, saved 48729, filtered 0, rejected 0, spooled 23892, lost 0, reconnects 1; queue 142, spool 0.0 MB
```

| | |
| --- | --- |
| received | Events the daemon gave the driver |
| saved | Events in the database |
| filtered | Not saved because of `filter`, `include` or `exclude` |
| rejected | Refused by the database (see below) |
| spooled | Events that went through the spool |
| lost | Events dropped: spool full, or queue full without a spool |
| reconnects | Connections made again after the database was lost |
| queue, spool | Waiting in memory, and the size of the spool now |

## Messages

**The driver does not start** (`VSCPOpen failed ...` in the daemon's log and the system log): the configuration has an error, the message says which. Or the driver is built without support for the database type: the build lists the databases it is built for, see [Install and build](install.md).

**`Cannot connect to the database: ...`**: the driver tries again, after 1 second, then 2, 4 ... up to `reconnect.delay-max`. Events wait in the queue and the spool meanwhile. The message from the database says why (wrong password, server not running, no access from this host ...).

**`Queue full (100000 events): spooling to ...`**: the database is down or slower than the events come in. Normal for short times; if it stays, see [High event rates](performance.md).

**`Spool full ... dropped the oldest ... events`**: the database has been away so long that the spool reached `spool.max-size-mb`. Make it larger, or the database available.

**`Event rejected (...)`**: the database refused one event, usually because of your own SQL (a constraint, a type that does not fit). The other events of the batch are saved.

**`A batch failed, saving its events one by one`**: a batch had an event the database refused; the driver saves the batch one event at a time so that only that event is lost.

## SQL Server: the ODBC driver

`ODBC connection failed: IM002 ... Data source name not found and no default driver specified`: the ODBC driver named in the connection (by default `ODBC Driver 18 for SQL Server`) is not installed. `odbcinst -q -d` lists the installed ones; see [Setting up the database](databases.md#microsoft-sql-server).

`... certificate verify failed` or `SSL Provider: The certificate chain was issued by an authority that is not trusted`: the server has a self-signed certificate. Add `TrustServerCertificate=yes` to `options`, or give the server a trusted certificate.

## Look at the spool

Spool files are `spool-<number>.vscpdb` in `spool.path`. They are saved automatically; do not delete them while the driver runs. If you want to throw away spooled events, stop the daemon first.
