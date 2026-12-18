# Install and build

The driver is built from source with CMake. The VSCP sources it needs are downloaded during the build (a fixed vscp commit, checked with its SHA-256). The database client libraries come from your system: the driver is built with support for each database whose client library it finds.

| Database | Client library | Debian, Ubuntu, Raspberry Pi OS | Homebrew (macOS) | vcpkg (Windows) |
| --- | --- | --- | --- | --- |
| SQLite | libsqlite3 | `libsqlite3-dev` | `sqlite` | `sqlite3` |
| PostgreSQL | libpq | `libpq-dev` | `libpq` | `libpq` |
| MariaDB, MySQL | MariaDB Connector/C (or libmysqlclient) | `libmariadb-dev` | `mariadb-connector-c` | `libmariadb` |
| SQL Server | ODBC (unixODBC) and an ODBC driver for SQL Server | `unixodbc-dev` | `unixodbc` | built into Windows |

If the system has no SQLite library, the build uses the SQLite source (downloaded and checked) instead. Turn that off with `-DVSCPL2DRV_DB_BUNDLED_SQLITE=OFF`.

## Install with apt

Released packages (`vscpl2drv-db`) are served by the signed VSCP apt repository
[apt.vscp.org](https://apt.vscp.org), for Debian and Raspberry Pi OS (bookworm and trixie) and Ubuntu (jammy and noble).
Add the repository once:

```bash
curl -fsSL https://apt.vscp.org/vscp-archive-keyring.gpg \
  | sudo tee /usr/share/keyrings/vscp-archive-keyring.gpg >/dev/null
. /etc/os-release
echo "deb [signed-by=/usr/share/keyrings/vscp-archive-keyring.gpg] https://apt.vscp.org/ $VERSION_CODENAME main" \
  | sudo tee /etc/apt/sources.list.d/vscp.list
sudo apt update
```

then install with

```bash
sudo apt install vscpl2drv-db
```

and `sudo apt upgrade` brings new releases. Not every release is built for
every distribution and architecture: if apt does not find the package or the
newest version, take it from the
[releases page](https://github.com/grodansparadis/vscpl2drv-db/releases). See the
[VSCP apt repository](https://github.com/grodansparadis/vscp/wiki/VSCP-apt-repository) wiki page for more.

## Linux and Raspberry Pi

```bash
sudo apt install build-essential cmake ninja-build pkg-config libssl-dev libexpat1-dev \
                 libsqlite3-dev libpq-dev libmariadb-dev unixodbc-dev
git clone https://github.com/grodansparadis/vscpl2drv-db.git
cd vscpl2drv-db
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
sudo cmake --install build
```

Leave out the `-dev` packages of databases you do not use. The configure step lists the databases the driver is built for:

```text
-- vscpl2drv-db databases: SQLite (system 3.46.1), PostgreSQL (libpq 17.12), MariaDB/MySQL, MSSQL (ODBC)
```

This works the same on a Raspberry Pi, 32-bit (armhf) or 64-bit (arm64).

To make a Debian package instead of installing directly:

```bash
cd build && cpack -G DEB
sudo apt install ./vscpl2drv-db_*.deb
```

The package depends on the database client libraries it was built with.

### Installed files

| File | What |
| --- | --- |
| `/var/lib/vscp/drivers/level2/libvscpl2drv-db.so` | The driver (where the VSCP daemons look for Level II drivers) |
| `/usr/share/vscpl2drv-db/vscpl2drv-db.json` | Sample configuration, see [Configuration](configure.md) |
| `/usr/share/vscpl2drv-db/sql/` | The SQL the driver uses, one folder per database, see [Tables and SQL](sql.md) |

## macOS

```bash
brew install cmake ninja pkg-config openssl expat sqlite libpq mariadb-connector-c unixodbc
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="$(brew --prefix libpq);$(brew --prefix openssl);$(brew --prefix sqlite)"
cmake --build build
sudo cmake --install build
```

## Windows

With [vcpkg](https://vcpkg.io):

```bat
vcpkg install openssl expat pthreads libpq libmariadb --triplet x64-windows
cmake -S . -B build -A x64 -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
```

The driver is `build\Release\libvscpl2drv-db.dll`. ODBC is part of Windows; install the [Microsoft ODBC Driver for SQL Server](https://learn.microsoft.com/sql/connect/odbc/download-odbc-driver-for-sql-server) to use SQL Server.

## Build options

| Option | Default | What |
| --- | --- | --- |
| `VSCPL2DRV_DB_SQLITE` | `ON` | SQLite support |
| `VSCPL2DRV_DB_BUNDLED_SQLITE` | `ON` | Build SQLite from source when the system has none |
| `VSCPL2DRV_DB_POSTGRESQL` | `AUTO` | PostgreSQL support: `ON` (fail if libpq is missing), `OFF` or `AUTO` (when found) |
| `VSCPL2DRV_DB_MARIADB` | `AUTO` | MariaDB and MySQL support |
| `VSCPL2DRV_DB_ODBC` | `AUTO` | SQL Server support through ODBC |
| `VSCPL2DRV_DB_BUILD_TESTS` | `OFF` | Build the tests (`ctest` runs them) |
| `FETCHCONTENT_SOURCE_DIR_VSCP_SOURCES` | | A local vscp checkout to build against instead of the fixed commit |

## Tests

```bash
cmake -S . -B build -DVSCPL2DRV_DB_BUILD_TESTS=ON
cmake --build build
cd build && ctest --output-on-failure
```

The tests need no database server: they use SQLite. To test against servers too, give each as the JSON of a `database` section (the test **drops** the tables `vscp_event` and `vscp_guid` first, so use an empty test database):

```bash
VSCPDB_TEST_POSTGRESQL='{"type":"postgresql","host":"localhost","name":"vscptest","user":"vscp","password":"..."}' \
VSCPDB_TEST_MARIADB='{"type":"mariadb","host":"localhost","name":"vscptest","user":"vscp","password":"..."}' \
VSCPDB_TEST_MSSQL='{"type":"mssql","host":"localhost","name":"vscptest","user":"vscp","password":"...","options":"TrustServerCertificate=yes"}' \
./tests/test_backends
```
