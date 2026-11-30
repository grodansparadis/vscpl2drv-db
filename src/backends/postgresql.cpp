// backends/postgresql.cpp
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
// PostgreSQL backend (libpq)
//

#include "../db.h"

#include <libpq-fe.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vscpdb {

namespace {

/// Statements sent in one go in pipeline mode (small enough that neither side's buffers fill)
const size_t PIPELINE_CHUNK = 256;

/// True when the error means the connection does not work
bool
lost(PGconn* conn, const PGresult* res)
{
  if (CONNECTION_OK != PQstatus(conn)) {
    return true;
  }
  const char* state = (nullptr != res) ? PQresultErrorField(res, PG_DIAG_SQLSTATE) : nullptr;
  if (nullptr == state) {
    return false;
  }
  // 08: connection exception, 57P: operator intervention (shutdown ...), 53: out of resources
  return (0 == std::strncmp(state, "08", 2)) || (0 == std::strncmp(state, "57P", 3)) ||
         (0 == std::strncmp(state, "53", 2));
}

[[noreturn]] void
fail(PGconn* conn, const PGresult* res, const std::string& what)
{
  std::string msg = what + ": ";
  msg += (nullptr != res) ? PQresultErrorMessage(res) : PQerrorMessage(conn);
  while (!msg.empty() && (('\n' == msg.back()) || (' ' == msg.back()))) {
    msg.pop_back();
  }
  throw DbError(msg, lost(conn, res));
}

/// Numbers as text, the same in every locale
std::string
numberText(double d)
{
  char buf[64];
#if defined(__cpp_lib_to_chars) && (__cpp_lib_to_chars >= 201611L)
  const auto r = std::to_chars(buf, buf + sizeof(buf), d);
  return std::string(buf, r.ptr);
#else
  std::snprintf(buf, sizeof(buf), "%.17g", d);
  for (char* p = buf; *p; p++) {
    if (',' == *p) {
      *p = '.';
    }
  }
  return buf;
#endif
}

/// The parameters of one statement in libpq form
struct PgParams {
  std::vector<std::string> text;
  std::vector<const char*> values;
  std::vector<int> lengths;
  std::vector<int> formats;

  explicit PgParams(const std::vector<ParamValue>& params)
  {
    const size_t n = params.size();
    text.resize(n);
    values.resize(n, nullptr);
    lengths.resize(n, 0);
    formats.resize(n, 0);
    for (size_t i = 0; i < n; i++) {
      const auto& p = params[i];
      if (std::holds_alternative<Null>(p)) {
        continue; // NULL
      }
      if (const auto* v = std::get_if<int64_t>(&p)) {
        text[i] = std::to_string(*v);
      }
      else if (const auto* d = std::get_if<double>(&p)) {
        text[i] = numberText(*d);
      }
      else if (const auto* s = std::get_if<std::string>(&p)) {
        text[i] = *s;
      }
      else if (const auto* b = std::get_if<Blob>(&p)) {
        text[i].assign(b->begin(), b->end());
        formats[i] = 1; // Binary (bytea)
      }
      values[i]  = text[i].data();
      lengths[i] = static_cast<int>(text[i].size());
    }
  }
};

std::atomic<unsigned> g_statementNumber{ 0 };

class PgStatement : public Statement {
public:
  PgStatement(PGconn* conn, const std::string& sql)
    : m_conn(conn)
    , m_name("vscpdb_" + std::to_string(++g_statementNumber))
  {
    PGresult* res = PQprepare(m_conn, m_name.c_str(), sql.c_str(), 0, nullptr);
    if (PGRES_COMMAND_OK != PQresultStatus(res)) {
      const std::string what = "Prepare failed (" + sql + ")";
      PGresult* copy         = res;
      try {
        fail(m_conn, copy, what);
      }
      catch (...) {
        PQclear(copy);
        throw;
      }
    }
    PQclear(res);
  }

  void execute(const std::vector<ParamValue>& params) override
  {
    PgParams p(params);
    PGresult* res = PQexecPrepared(m_conn, m_name.c_str(), static_cast<int>(params.size()), p.values.data(),
                                   p.lengths.data(), p.formats.data(), 0);
    check(res, "Execute failed");
  }

  std::optional<int64_t> queryInt64(const std::vector<ParamValue>& params) override
  {
    PgParams p(params);
    PGresult* res = PQexecPrepared(m_conn, m_name.c_str(), static_cast<int>(params.size()), p.values.data(),
                                   p.lengths.data(), p.formats.data(), 0);
    const ExecStatusType st = PQresultStatus(res);
    if (PGRES_TUPLES_OK != st) {
      check(res, "Query failed");
      return std::nullopt;
    }
    std::optional<int64_t> value;
    if ((PQntuples(res) > 0) && !PQgetisnull(res, 0, 0)) {
      value = std::strtoll(PQgetvalue(res, 0, 0), nullptr, 10);
    }
    PQclear(res);
    return value;
  }

#ifdef LIBPQ_HAS_PIPELINING
  void executeBatch(const std::vector<std::vector<ParamValue>>& batch) override
  {
    for (size_t start = 0; start < batch.size(); start += PIPELINE_CHUNK) {
      const size_t end = std::min(batch.size(), start + PIPELINE_CHUNK);
      if (1 != PQenterPipelineMode(m_conn)) {
        fail(m_conn, nullptr, "Pipeline mode failed");
      }
      std::string error;
      bool connectionLost = false;
      for (size_t i = start; i < end; i++) {
        PgParams p(batch[i]);
        if (1 != PQsendQueryPrepared(m_conn, m_name.c_str(), static_cast<int>(batch[i].size()), p.values.data(),
                                     p.lengths.data(), p.formats.data(), 0)) {
          error          = PQerrorMessage(m_conn);
          connectionLost = (CONNECTION_OK != PQstatus(m_conn));
          break;
        }
      }
      if (error.empty() && (1 != PQpipelineSync(m_conn))) {
        error          = PQerrorMessage(m_conn);
        connectionLost = true;
      }
      // Read every result up to the sync, also after an error
      if (!connectionLost) {
        for (;;) {
          PGresult* res = PQgetResult(m_conn);
          if (nullptr == res) {
            if (CONNECTION_OK != PQstatus(m_conn)) {
              connectionLost = true;
              if (error.empty()) {
                error = PQerrorMessage(m_conn);
              }
              break;
            }
            continue; // End of one statement's results
          }
          const ExecStatusType st = PQresultStatus(res);
          if (PGRES_PIPELINE_SYNC == st) {
            PQclear(res);
            break;
          }
          if ((PGRES_COMMAND_OK != st) && (PGRES_TUPLES_OK != st) && (PGRES_PIPELINE_ABORTED != st) &&
              error.empty()) {
            error          = PQresultErrorMessage(res);
            connectionLost = lost(m_conn, res);
          }
          PQclear(res);
        }
      }
      PQexitPipelineMode(m_conn);
      if (!error.empty()) {
        while (!error.empty() && (('\n' == error.back()) || (' ' == error.back()))) {
          error.pop_back();
        }
        throw DbError("Batch failed: " + error, connectionLost);
      }
    }
  }
#endif

private:
  void check(PGresult* res, const char* what)
  {
    const ExecStatusType st = PQresultStatus(res);
    if ((PGRES_COMMAND_OK == st) || (PGRES_TUPLES_OK == st)) {
      PQclear(res);
      return;
    }
    try {
      fail(m_conn, res, what);
    }
    catch (...) {
      PQclear(res);
      throw;
    }
  }

  PGconn* m_conn;
  std::string m_name;
};

/// A conninfo value in single quotes
std::string
quote(const std::string& v)
{
  std::string out = "'";
  for (const char c : v) {
    if (('\'' == c) || ('\\' == c)) {
      out += '\\';
    }
    out += c;
  }
  return out + "'";
}

void
ignoreNotice(void*, const char*)
{
}

class PgConnection : public Connection {
public:
  explicit PgConnection(const DbSettings& s)
  {
    std::string conninfo = s.connectionString;
    if (conninfo.empty()) {
      conninfo = "host=" + quote(s.host) + " dbname=" + quote(s.name) + " application_name='vscpl2drv-db'";
      if (s.port > 0) {
        conninfo += " port=" + std::to_string(s.port);
      }
      if (!s.user.empty()) {
        conninfo += " user=" + quote(s.user);
      }
      if (!s.password.empty()) {
        conninfo += " password=" + quote(s.password);
      }
      conninfo += " connect_timeout=" + std::to_string(std::max(2, s.connectTimeout));
      if (!s.options.empty()) {
        conninfo += " " + s.options; // For example sslmode=require
      }
    }
    m_conn = PQconnectdb(conninfo.c_str());
    if (CONNECTION_OK != PQstatus(m_conn)) {
      std::string msg = std::string("PostgreSQL connection failed: ") + PQerrorMessage(m_conn);
      while (!msg.empty() && ('\n' == msg.back())) {
        msg.pop_back();
      }
      PQfinish(m_conn);
      m_conn = nullptr;
      throw DbError(msg, true);
    }
    PQsetNoticeProcessor(m_conn, ignoreNotice, nullptr); // "relation exists, skipping" ...
  }

  ~PgConnection() override { PQfinish(m_conn); }

  void exec(const std::string& sql) override
  {
    PGresult* res           = PQexec(m_conn, sql.c_str());
    const ExecStatusType st = PQresultStatus(res);
    if ((PGRES_COMMAND_OK != st) && (PGRES_TUPLES_OK != st)) {
      try {
        fail(m_conn, res, "SQL failed (" + sql + ")");
      }
      catch (...) {
        PQclear(res);
        throw;
      }
    }
    PQclear(res);
  }

  std::unique_ptr<Statement> prepare(const std::string& sql) override
  {
    return std::make_unique<PgStatement>(m_conn, sql);
  }

  void begin(void) override { exec("BEGIN"); }
  void commit(void) override { exec("COMMIT"); }
  void rollback(void) override
  {
    if (PQTRANS_IDLE != PQtransactionStatus(m_conn)) {
      PQclear(PQexec(m_conn, "ROLLBACK"));
    }
  }

  ParamStyle paramStyle(void) const override { return ParamStyle::Dollar; }

  std::string version(void) override
  {
    const char* v = PQparameterStatus(m_conn, "server_version");
    return std::string("PostgreSQL ") + ((nullptr != v) ? v : "?");
  }

private:
  PGconn* m_conn = nullptr;
};

} // namespace

std::unique_ptr<Connection>
connectPostgresql(const DbSettings& settings)
{
  if (settings.connectionString.empty() && settings.name.empty()) {
    throw std::invalid_argument("PostgreSQL: database name is not set (database.name)");
  }
  return std::make_unique<PgConnection>(settings);
}

} // namespace vscpdb
