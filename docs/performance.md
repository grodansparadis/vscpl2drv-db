# High event rates

## How events flow

```text
daemon --VSCPWrite--> filter --> memory queue --> worker --> database (batches, one transaction each)
                                     |                ^
                                     v (full)         | (when the queue is empty again)
                                   spool on disk -----+
```

1. `VSCPWrite` checks the filter, copies the event to the queue and returns. It never waits for the database, so a slow or unreachable database never slows down the daemon.
2. A worker thread takes up to `batch.size` events and saves them in one transaction. It waits at most `batch.max-delay-ms` for a batch to fill, so at low rates an event is in the database within that time.
3. When the queue is full (`queue.size` events), or the database is down, new events go to the **spool**: files on disk (`spool.path`). From then on new events go to the spool until it is empty again, so events are always saved in the order they came.
4. When the database is back, the worker saves the queue, then the spool, oldest first, and deletes each spool file when its events are saved.
5. When the driver stops, what is still in memory goes to the spool and is saved after the next start.

Events are only lost when the spool is full (`spool.max-size-mb`; the oldest are dropped first), when spooling is off and the queue is full, or when the database refuses an event (for example a constraint in your own SQL). All three are logged and counted in the statistics.

After a crash of the daemon (or a power cut) while the spool is being saved, the events of the spool file being saved can be saved again after the restart: the driver saves every event **at least once**. A spool record cut off by a crash is found (each record has a CRC-32) and skipped.

## Measured

On a desktop PC (6 cores), the database on the same machine (PostgreSQL, MariaDB and SQL Server in Docker), measurement events from 32 nodes, `batch.size` 1000, all indexes of the standard schema:

| Database | Events saved per second |
| --- | --- |
| SQLite 3.46 | 62 000 to 73 000 |
| PostgreSQL 17 | 14 000 to 20 000 |
| MariaDB 11.8 | about 10 600 |
| SQL Server 2022, Microsoft ODBC Driver 18 | about 15 000 |
| SQL Server 2022, FreeTDS 1.3 | about 13 000 |

`VSCPWrite` itself takes about 3 µs (over 300 000 events per second can be given to the driver; above what the database takes they go to the spool).

With the database stopped for 10 seconds in the middle of 2 000 events per second, all events were saved, in order, a few seconds after it was back (PostgreSQL, MariaDB and SQL Server).

## Tuning

* **batch.size**: larger batches mean fewer transactions. 500 to 2 000 is good for a server database; above that there is little to gain.
* **batch.max-delay-ms**: how long an event can wait before it is in the database, at low rates.
* **queue.size**: events in memory (each takes about 100 bytes plus its data). The spool takes over beyond that, so this does not need to be large.
* **Indexes**: every index costs time for every event. If you never ask for the values of one sensor over time, drop the index `vscp_event_source`; if you do not need the foreign key, your own schema can leave it out.
* **What is saved**: save only the classes you need (`include`), see [Configuration](configure.md#which-events).
* **The database**: a server database is fastest on the same machine or network; for PostgreSQL `synchronous_commit = off` for the driver's user (`ALTER ROLE vscp SET synchronous_commit = off`) makes each transaction much cheaper, at the cost of losing the last fraction of a second of saved events if the database server crashes.
* **SQLite** is the fastest here because there is no network between the driver and the database. It is a good choice on a single machine, also with high rates.
