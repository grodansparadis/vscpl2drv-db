// backends/mariadb.cpp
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
// MariaDB and MySQL backend (MariaDB Connector/C or libmysqlclient)
//

#include "../db.h"

#include <mysql.h>

#include <algorithm>
#include <cstring>
#include <sstream>
#include <type_traits>

namespace vscpdb {

namespace {

/// Error codes that mean the connection must be made again (or the
/// transaction tried again): server gone, lost, refused, out of sync,
/// deadlock, lock wait timeout
bool
isConnectionError(unsigned int code)
{
  switch (code) {
    case 2002: // CR_CONNECTION_ERROR
    case 2003: // CR_CONN_HOST_ERROR
    case 2006: // CR_SERVER_GONE_ERROR
    case 2013: // CR_SERVER_LOST
    case 2014: // CR_COMMANDS_OUT_OF_SYNC
    case 2055: // CR_SERVER_LOST_EXTENDED
    case 1053: // ER_SERVER_SHUTDOWN
    case 1205: // ER_LOCK_WAIT_TIMEOUT
    case 1213: // ER_LOCK_DEADLOCK
    case 1927: // ER_CONNECTION_KILLED (MariaDB)
    case 4031: // ER_CLIENT_INTERACTION_TIMEOUT (MySQL)
      return true;
    default:
      return false;
  }
}

class MyStatement : public Statement {
public:
  MyStatement(MYSQL* conn, const std::string& sql)
    : m_conn(conn)
  {
    m_stmt = mysql_stmt_init(m_conn);
    if (nullptr == m_stmt) {
      throw DbError(std::string("Statement failed: ") + mysql_error(m_conn), true);
    }
    if (0 != mysql_stmt_prepare(m_stmt, sql.c_str(), static_cast<unsigned long>(sql.size()))) {
      const std::string msg = "Prepare failed (" + sql + "): " + mysql_stmt_error(m_stmt);
      const bool lost       = isConnectionError(mysql_stmt_errno(m_stmt));
      mysql_stmt_close(m_stmt);
      m_stmt = nullptr;
      throw DbError(msg, lost);
    }
  }
  ~MyStatement() override
  {
    if (nullptr != m_stmt) {
      mysql_stmt_close(m_stmt);
    }
  }

  void execute(const std::vector<ParamValue>& params) override
  {
    bindAndRun(params);
    mysql_stmt_free_result(m_stmt);
  }

  std::optional<int64_t> queryInt64(const std::vector<ParamValue>& params) override
  {
    bindAndRun(params);
    long long value = 0;
    // my_bool (MariaDB) or bool (MySQL 8): the type of MYSQL_BIND::is_null
    std::remove_pointer_t<decltype(MYSQL_BIND::is_null)> isNull = 0;
    MYSQL_BIND res;
    std::memset(&res, 0, sizeof(res));
    res.buffer_type = MYSQL_TYPE_LONGLONG;
    res.buffer      = &value;
    res.is_null     = &isNull;
    std::optional<int64_t> out;
    if (0 != mysql_stmt_bind_result(m_stmt, &res)) {
      fail("Bind result failed");
    }
    if (0 != mysql_stmt_store_result(m_stmt)) {
      fail("Query failed");
    }
    const int rc = mysql_stmt_fetch(m_stmt);
    if (((0 == rc) || (MYSQL_DATA_TRUNCATED == rc)) && !isNull) {
      out = static_cast<int64_t>(value);
    }
    mysql_stmt_free_result(m_stmt);
    return out;
  }

private:
  [[noreturn]] void fail(const std::string& what)
  {
    throw DbError(what + ": " + mysql_stmt_error(m_stmt), isConnectionError(mysql_stmt_errno(m_stmt)));
  }

  void bindAndRun(const std::vector<ParamValue>& params)
  {
    const size_t n = params.size();
    std::vector<MYSQL_BIND> binds(n);
    std::vector<long long> ints(n);
    std::vector<double> doubles(n);
    std::vector<unsigned long> lengths(n);
    std::memset(binds.data(), 0, n * sizeof(MYSQL_BIND));
    for (size_t i = 0; i < n; i++) {
      MYSQL_BIND& b = binds[i];
      const auto& p = params[i];
      if (std::holds_alternative<Null>(p)) {
        b.buffer_type = MYSQL_TYPE_NULL;
      }
      else if (const auto* v = std::get_if<int64_t>(&p)) {
        ints[i]       = *v;
        b.buffer_type = MYSQL_TYPE_LONGLONG;
        b.buffer      = &ints[i];
      }
      else if (const auto* d = std::get_if<double>(&p)) {
        doubles[i]    = *d;
        b.buffer_type = MYSQL_TYPE_DOUBLE;
        b.buffer      = &doubles[i];
      }
      else if (const auto* s = std::get_if<std::string>(&p)) {
        b.buffer_type   = MYSQL_TYPE_STRING;
        b.buffer        = const_cast<char*>(s->data());
        lengths[i]      = static_cast<unsigned long>(s->size());
        b.buffer_length = lengths[i];
        b.length        = &lengths[i];
      }
      else if (const auto* bl = std::get_if<Blob>(&p)) {
        b.buffer_type   = MYSQL_TYPE_BLOB;
        b.buffer        = const_cast<uint8_t*>(bl->data());
        lengths[i]      = static_cast<unsigned long>(bl->size());
        b.buffer_length = lengths[i];
        b.length        = &lengths[i];
      }
    }
    if ((n > 0) && (0 != mysql_stmt_bind_param(m_stmt, binds.data()))) {
      fail("Bind failed");
    }
    if (0 != mysql_stmt_execute(m_stmt)) {
      fail("Execute failed");
    }
  }

  MYSQL* m_conn;
  MYSQL_STMT* m_stmt = nullptr;
};

class MyConnection : public Connection {
public:
  explicit MyConnection(const DbSettings& s)
  {
    m_conn = mysql_init(nullptr);
    if (nullptr == m_conn) {
      throw DbError("MariaDB/MySQL: out of memory", true);
    }
    unsigned int timeout = static_cast<unsigned int>(std::max(2, s.connectTimeout));
    mysql_options(m_conn, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
    mysql_options(m_conn, MYSQL_SET_CHARSET_NAME, "utf8mb4");

    // options: "socket=/run/mysqld/mysqld.sock;ssl-ca=/path;ssl-cert=/path;ssl-key=/path"
    std::string socket;
    std::stringstream ss(s.options);
    std::string item;
    while (std::getline(ss, item, ';')) {
      const auto eq = item.find('=');
      if (std::string::npos == eq) {
        continue;
      }
      auto trim = [](std::string v) {
        const auto a = v.find_first_not_of(" \t");
        const auto b = v.find_last_not_of(" \t");
        return (std::string::npos == a) ? std::string() : v.substr(a, b - a + 1);
      };
      const std::string key = trim(item.substr(0, eq));
      const std::string val = trim(item.substr(eq + 1));
      if ("socket" == key) {
        socket = val;
      }
      else if ("ssl-ca" == key) {
        mysql_options(m_conn, MYSQL_OPT_SSL_CA, val.c_str());
      }
      else if ("ssl-cert" == key) {
        mysql_options(m_conn, MYSQL_OPT_SSL_CERT, val.c_str());
      }
      else if ("ssl-key" == key) {
        mysql_options(m_conn, MYSQL_OPT_SSL_KEY, val.c_str());
      }
      else {
        mysql_close(m_conn);
        throw std::invalid_argument("MariaDB/MySQL: unknown option '" + key +
                                    "' in database.options (socket, ssl-ca, ssl-cert, ssl-key)");
      }
    }
    const unsigned int port = (s.port > 0) ? static_cast<unsigned int>(s.port) : 3306;
    if (nullptr == mysql_real_connect(m_conn, s.host.c_str(), s.user.c_str(), s.password.c_str(), s.name.c_str(), port,
                                      socket.empty() ? nullptr : socket.c_str(), 0)) {
      const std::string msg = std::string("MariaDB/MySQL connection failed: ") + mysql_error(m_conn);
      mysql_close(m_conn);
      m_conn = nullptr;
      throw DbError(msg, true);
    }
  }

  ~MyConnection() override
  {
    if (nullptr != m_conn) {
      mysql_close(m_conn);
    }
  }

  void exec(const std::string& sql) override
  {
    if (0 != mysql_real_query(m_conn, sql.c_str(), static_cast<unsigned long>(sql.size()))) {
      throw DbError("SQL failed (" + sql + "): " + mysql_error(m_conn), isConnectionError(mysql_errno(m_conn)));
    }
    // Discard any result
    MYSQL_RES* res = mysql_store_result(m_conn);
    if (nullptr != res) {
      mysql_free_result(res);
    }
  }

  std::unique_ptr<Statement> prepare(const std::string& sql) override
  {
    return std::make_unique<MyStatement>(m_conn, sql);
  }

  void begin(void) override { exec("START TRANSACTION"); }
  void commit(void) override { exec("COMMIT"); }
  void rollback(void) override { mysql_real_query(m_conn, "ROLLBACK", 8); }

  ParamStyle paramStyle(void) const override { return ParamStyle::Question; }

  std::string version(void) override
  {
    const char* v = mysql_get_server_info(m_conn);
    return std::string("MariaDB/MySQL ") + ((nullptr != v) ? v : "?");
  }

private:
  MYSQL* m_conn = nullptr;
};

} // namespace

std::unique_ptr<Connection>
connectMariadb(const DbSettings& settings)
{
  if (settings.name.empty()) {
    throw std::invalid_argument("MariaDB/MySQL: database name is not set (database.name)");
  }
  return std::make_unique<MyConnection>(settings);
}

} // namespace vscpdb
