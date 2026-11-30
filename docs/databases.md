# Setting up the database

The driver makes its tables itself the first time it connects (`create-schema`, on by default). For a database server you make the database and a user for the driver; for SQLite nothing is needed.

The easiest setup is a user that owns the database, so the driver can make the tables. If an administrator makes the tables (`create-schema: false`), the driver's user only needs to read and add rows: `SELECT` and `INSERT` on `vscp_guid` and `vscp_event`.

## SQLite

Set `path` to the database file; it and its folder are made if needed.

```json
"database": { "type": "sqlite", "path": "/var/lib/vscp/vscpl2drv-db/vscp.sqlite3" }
```

The driver uses SQLite's WAL journal, so other programs can read the database while the driver writes. A program crash never loses saved events; a power cut can lose the last ones saved (`"options": "synchronous=FULL"` prevents that, at some speed). Make a backup with `sqlite3 vscp.sqlite3 ".backup copy.sqlite3"`, not by copying the file while the driver runs.

## PostgreSQL

```sql
CREATE ROLE vscp LOGIN PASSWORD 'a-good-password';
CREATE DATABASE vscp OWNER vscp;
```

Allow the driver's host in `pg_hba.conf` if it is not on the database server. Then:

```json
"database": {
  "type": "postgresql", "host": "db.example.com", "name": "vscp",
  "user": "vscp", "password-file": "/etc/vscp/vscpl2drv-db.password",
  "options": "sslmode=require"
}
```

`connection-string` takes a complete libpq connection string or URI instead, for example `"postgresql://vscp@db.example.com/vscp?sslmode=require"` (the password then comes from `~/.pgpass` of the daemon's user, or the URI).

If an administrator makes the tables:

```sql
GRANT SELECT, INSERT ON vscp_guid, vscp_event TO vscp;
GRANT SELECT ON vscp_event_view TO vscp;
```

## MariaDB and MySQL

```sql
CREATE DATABASE vscp CHARACTER SET utf8mb4;
CREATE USER 'vscp'@'%' IDENTIFIED BY 'a-good-password';
GRANT ALL PRIVILEGES ON vscp.* TO 'vscp'@'%';
```

(Use the driver's host instead of `%`, or `localhost` on the same machine.)

```json
"database": {
  "type": "mariadb", "host": "db.example.com", "name": "vscp",
  "user": "vscp", "password-file": "/etc/vscp/vscpl2drv-db.password"
}
```

On the same machine you can use the server's socket: `"options": "socket=/run/mysqld/mysqld.sock"`. For TLS, give the server's CA: `"options": "ssl-ca=/etc/vscp/db-ca.pem"`.

If an administrator makes the tables: `GRANT SELECT, INSERT ON vscp.* TO 'vscp'@'%';`

## Microsoft SQL Server

The driver talks to SQL Server through ODBC, so an ODBC driver for SQL Server is needed on the machine where the VSCP daemon runs:

* **Microsoft ODBC Driver 18 for SQL Server** (recommended): [download and install](https://learn.microsoft.com/sql/connect/odbc/download-odbc-driver-for-sql-server) for Windows, Linux or macOS. On Debian and Ubuntu it comes from Microsoft's package repository (`msodbcsql18`, together with `unixodbc`).
* **FreeTDS**, the open source driver: `sudo apt install tdsodbc`, and register it in `/etc/odbcinst.ini`:

  ```ini
  [FreeTDS]
  Driver = /usr/lib/x86_64-linux-gnu/odbc/libtdsodbc.so
  ```

  (on a Raspberry Pi the path has `aarch64-linux-gnu` or `arm-linux-gnueabihf` instead).

`odbcinst -q -d` lists the ODBC drivers that are installed.

Make the database and a login (in SQL Server Management Studio or `sqlcmd`):

```sql
CREATE DATABASE vscp;
GO
CREATE LOGIN vscp WITH PASSWORD = 'A-good-password1';
GO
USE vscp;
CREATE USER vscp FOR LOGIN vscp;
ALTER ROLE db_owner ADD MEMBER vscp;
GO
```

Then, with Microsoft's driver:

```json
"database": {
  "type": "mssql", "host": "sqlserver.example.com", "name": "vscp",
  "user": "vscp", "password-file": "/etc/vscp/vscpl2drv-db.password"
}
```

ODBC Driver 18 encrypts the connection and checks the server's certificate. A server with a self-signed certificate (as a new SQL Server has) needs `"options": "TrustServerCertificate=yes"`, or better, a proper certificate on the server. With FreeTDS:

```json
"options": "DRIVER={FreeTDS};TDS_Version=7.4"
```

A named instance is `"host": "server\\INSTANCE"`. Windows authentication: leave out `user` and give `"options": "Trusted_Connection=yes"`.

If an administrator makes the tables, the driver's user needs `db_datareader` and `db_datawriter` instead of `db_owner`.
