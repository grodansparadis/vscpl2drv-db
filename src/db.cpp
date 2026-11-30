// db.cpp
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright © 2000-2026 Ake Hedman, the VSCP Project <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include "db.h"

#include <algorithm>
#include <cctype>

namespace vscpdb {

std::string
dbTypeName(DbType type)
{
  switch (type) {
    case DbType::SQLite:
      return "sqlite";
    case DbType::PostgreSQL:
      return "postgresql";
    case DbType::MariaDB:
      return "mariadb";
    case DbType::MSSQL:
      return "mssql";
  }
  return "unknown";
}

DbType
dbTypeFromName(const std::string& name)
{
  std::string n = name;
  std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return std::tolower(c); });
  if (("sqlite" == n) || ("sqlite3" == n)) {
    return DbType::SQLite;
  }
  if (("postgresql" == n) || ("postgres" == n) || ("pgsql" == n)) {
    return DbType::PostgreSQL;
  }
  if (("mariadb" == n) || ("mysql" == n)) {
    return DbType::MariaDB;
  }
  if (("mssql" == n) || ("sqlserver" == n)) {
    return DbType::MSSQL;
  }
  throw std::invalid_argument("Unknown database type '" + name +
                              "' (use sqlite, postgresql, mariadb, mysql or mssql)");
}

bool
dbTypeAvailable(DbType type)
{
  switch (type) {
    case DbType::SQLite:
#ifdef VSCPL2DRV_DB_WITH_SQLITE
      return true;
#else
      return false;
#endif
    case DbType::PostgreSQL:
#ifdef VSCPL2DRV_DB_WITH_POSTGRESQL
      return true;
#else
      return false;
#endif
    case DbType::MariaDB:
#ifdef VSCPL2DRV_DB_WITH_MARIADB
      return true;
#else
      return false;
#endif
    case DbType::MSSQL:
#ifdef VSCPL2DRV_DB_WITH_ODBC
      return true;
#else
      return false;
#endif
  }
  return false;
}

std::unique_ptr<Connection>
connect(const DbSettings& settings)
{
  if (!dbTypeAvailable(settings.type)) {
    throw std::invalid_argument("vscpl2drv-db is built without support for " + dbTypeName(settings.type));
  }
  switch (settings.type) {
#ifdef VSCPL2DRV_DB_WITH_SQLITE
    case DbType::SQLite:
      return connectSqlite(settings);
#endif
#ifdef VSCPL2DRV_DB_WITH_POSTGRESQL
    case DbType::PostgreSQL:
      return connectPostgresql(settings);
#endif
#ifdef VSCPL2DRV_DB_WITH_MARIADB
    case DbType::MariaDB:
      return connectMariadb(settings);
#endif
#ifdef VSCPL2DRV_DB_WITH_ODBC
    case DbType::MSSQL:
      return connectOdbc(settings);
#endif
    default:
      break;
  }
  throw std::invalid_argument("Unsupported database type");
}

} // namespace vscpdb
