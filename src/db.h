// db.h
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

#ifndef VSCPL2DRV_DB_DB_H
#define VSCPL2DRV_DB_DB_H

#include "sql.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace vscpdb {

/*!
  A database error. connectionLost is true when the connection does not
  work any more (the driver reconnects and tries again), false when only
  the statement failed (for example a constraint).
*/
class DbError : public std::runtime_error {
public:
  DbError(const std::string& what, bool connectionLost)
    : std::runtime_error(what)
    , m_connectionLost(connectionLost)
  {
  }
  bool connectionLost(void) const { return m_connectionLost; }

private:
  bool m_connectionLost;
};

/// The database types
enum class DbType { SQLite, PostgreSQL, MariaDB, MSSQL };

/// Name of a database type as in the configuration (sqlite, postgresql ...)
std::string
dbTypeName(DbType type);

/// Database type from its name in the configuration; throws std::invalid_argument
DbType
dbTypeFromName(const std::string& name);

/// True if the driver was built with support for the type
bool
dbTypeAvailable(DbType type);

/// How to reach the database (the database section of the configuration)
struct DbSettings {
  DbType type = DbType::SQLite;
  std::string path;             ///< SQLite file
  std::string host = "localhost";
  int port         = 0;         ///< 0: the default port of the database
  std::string name;             ///< Database name
  std::string user;
  std::string password;
  std::string options;          ///< Extra connection options (see the docs)
  std::string connectionString; ///< Complete connection string (PostgreSQL conninfo or ODBC); overrides the rest
  int connectTimeout = 10;      ///< Seconds
};

/// A prepared statement
class Statement {
public:
  virtual ~Statement() = default;

  /// Run it with these parameters (in placeholder order)
  virtual void execute(const std::vector<ParamValue>& params) = 0;

  /// Run a query; the first column of the first row as an integer, or nothing if no row
  virtual std::optional<int64_t> queryInt64(const std::vector<ParamValue>& params) = 0;

  /*!
    Run it once for each parameter set (inside a transaction). Databases
    that can send many at once (PostgreSQL pipeline mode) do; the default
    runs them one by one. On an error the transaction must be rolled back.
  */
  virtual void executeBatch(const std::vector<std::vector<ParamValue>>& batch)
  {
    for (const auto& params : batch) {
      execute(params);
    }
  }
};

/*!
  A connection to a database. Outside begin() ... commit() every statement
  is committed on its own (autocommit).
*/
class Connection {
public:
  virtual ~Connection() = default;

  /// Run one statement without parameters
  virtual void exec(const std::string& sql) = 0;

  /// Prepare a statement (placeholders already in the style of paramStyle())
  virtual std::unique_ptr<Statement> prepare(const std::string& sql) = 0;

  virtual void begin(void)    = 0;
  virtual void commit(void)   = 0;
  virtual void rollback(void) = 0;

  /// How the database marks parameters
  virtual ParamStyle paramStyle(void) const = 0;

  /// Server or library version, for the log
  virtual std::string version(void) = 0;
};

/// Connect; throws DbError (connectionLost true) or std::invalid_argument for a bad setting
std::unique_ptr<Connection>
connect(const DbSettings& settings);

// One function per database type (in its own source file, only when built)
std::unique_ptr<Connection>
connectSqlite(const DbSettings& settings);
std::unique_ptr<Connection>
connectPostgresql(const DbSettings& settings);
std::unique_ptr<Connection>
connectMariadb(const DbSettings& settings);
std::unique_ptr<Connection>
connectOdbc(const DbSettings& settings);

} // namespace vscpdb

#endif
