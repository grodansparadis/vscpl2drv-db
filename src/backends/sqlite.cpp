// backends/sqlite.cpp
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
//
// SQLite 3 backend
//

#include "../db.h"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <sstream>

namespace vscpdb {

namespace {

/// Errors that go away when tried again later (locked, disk full, I/O)
bool
isTransient(int rc)
{
  const int primary = rc & 0xff;
  return (SQLITE_BUSY == primary) || (SQLITE_LOCKED == primary) || (SQLITE_IOERR == primary) ||
         (SQLITE_FULL == primary) || (SQLITE_CANTOPEN == primary) || (SQLITE_PROTOCOL == primary) ||
         (SQLITE_READONLY == primary);
}

[[noreturn]] void
fail(sqlite3* db, int rc, const std::string& what)
{
  const std::string msg = what + ": " + ((nullptr != db) ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
  throw DbError(msg, isTransient(rc));
}

class SqliteStatement : public Statement {
public:
  SqliteStatement(sqlite3* db, const std::string& sql)
    : m_db(db)
  {
    const int rc = sqlite3_prepare_v3(m_db, sql.c_str(), -1, SQLITE_PREPARE_PERSISTENT, &m_stmt, nullptr);
    if (SQLITE_OK != rc) {
      fail(m_db, rc, "Prepare failed (" + sql + ")");
    }
  }
  ~SqliteStatement() override { sqlite3_finalize(m_stmt); }

  void execute(const std::vector<ParamValue>& params) override
  {
    bind(params);
    int rc = SQLITE_ROW;
    while (SQLITE_ROW == rc) {
      rc = sqlite3_step(m_stmt);
    }
    if (SQLITE_DONE != rc) {
      fail(m_db, rc, "Execute failed");
    }
  }

  std::optional<int64_t> queryInt64(const std::vector<ParamValue>& params) override
  {
    bind(params);
    const int rc = sqlite3_step(m_stmt);
    if (SQLITE_ROW == rc) {
      const int64_t value = sqlite3_column_int64(m_stmt, 0);
      sqlite3_reset(m_stmt);
      return value;
    }
    if (SQLITE_DONE != rc) {
      fail(m_db, rc, "Query failed");
    }
    return std::nullopt;
  }

private:
  void bind(const std::vector<ParamValue>& params)
  {
    sqlite3_reset(m_stmt);
    sqlite3_clear_bindings(m_stmt);
    int idx = 1;
    for (const auto& p : params) {
      int rc = SQLITE_OK;
      if (std::holds_alternative<Null>(p)) {
        rc = sqlite3_bind_null(m_stmt, idx);
      }
      else if (const auto* i = std::get_if<int64_t>(&p)) {
        rc = sqlite3_bind_int64(m_stmt, idx, *i);
      }
      else if (const auto* d = std::get_if<double>(&p)) {
        rc = sqlite3_bind_double(m_stmt, idx, *d);
      }
      else if (const auto* s = std::get_if<std::string>(&p)) {
        rc = sqlite3_bind_text(m_stmt, idx, s->c_str(), static_cast<int>(s->size()), SQLITE_TRANSIENT);
      }
      else if (const auto* b = std::get_if<Blob>(&p)) {
        rc = sqlite3_bind_blob(m_stmt, idx, b->data(), static_cast<int>(b->size()), SQLITE_TRANSIENT);
      }
      if (SQLITE_OK != rc) {
        fail(m_db, rc, "Bind failed");
      }
      idx++;
    }
  }

  sqlite3* m_db;
  sqlite3_stmt* m_stmt = nullptr;
};

class SqliteConnection : public Connection {
public:
  explicit SqliteConnection(const DbSettings& settings)
  {
    if (settings.path.empty()) {
      throw std::invalid_argument("SQLite: database path is not set (database.path)");
    }
    const std::filesystem::path path(settings.path);
    if (path.has_parent_path()) {
      std::error_code ec;
      std::filesystem::create_directories(path.parent_path(), ec);
    }
    const int rc = sqlite3_open_v2(settings.path.c_str(), &m_db,
                                   SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr);
    if (SQLITE_OK != rc) {
      std::string msg = "Unable to open SQLite database " + settings.path + ": " +
                        ((nullptr != m_db) ? sqlite3_errmsg(m_db) : sqlite3_errstr(rc));
      sqlite3_close(m_db);
      m_db = nullptr;
      throw DbError(msg, true);
    }
    sqlite3_busy_timeout(m_db, std::max(1, settings.connectTimeout) * 1000);
    // Fast and safe for a log: WAL, synced at checkpoints (commits survive a
    // crash of the program, the last ones may be lost on a power cut)
    exec("PRAGMA journal_mode=WAL");
    exec("PRAGMA synchronous=NORMAL");
    exec("PRAGMA foreign_keys=ON");
    // options: more PRAGMAs, "name=value;name=value"
    std::stringstream ss(settings.options);
    std::string item;
    while (std::getline(ss, item, ';')) {
      const auto first = item.find_first_not_of(" \t");
      if (std::string::npos != first) {
        exec("PRAGMA " + item.substr(first));
      }
    }
  }

  ~SqliteConnection() override { sqlite3_close_v2(m_db); }

  void exec(const std::string& sql) override
  {
    char* err    = nullptr;
    const int rc = sqlite3_exec(m_db, sql.c_str(), nullptr, nullptr, &err);
    if (SQLITE_OK != rc) {
      const std::string msg = std::string("SQL failed (") + sql + "): " + ((nullptr != err) ? err : "");
      sqlite3_free(err);
      throw DbError(msg, isTransient(rc));
    }
  }

  std::unique_ptr<Statement> prepare(const std::string& sql) override
  {
    return std::make_unique<SqliteStatement>(m_db, sql);
  }

  void begin(void) override { exec("BEGIN IMMEDIATE"); }
  void commit(void) override { exec("COMMIT"); }
  void rollback(void) override
  {
    if (!sqlite3_get_autocommit(m_db)) {
      sqlite3_exec(m_db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
  }

  ParamStyle paramStyle(void) const override { return ParamStyle::Question; }

  std::string version(void) override { return std::string("SQLite ") + sqlite3_libversion(); }

private:
  sqlite3* m_db = nullptr;
};

} // namespace

std::unique_ptr<Connection>
connectSqlite(const DbSettings& settings)
{
  return std::make_unique<SqliteConnection>(settings);
}

} // namespace vscpdb
