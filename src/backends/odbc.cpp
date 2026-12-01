// backends/odbc.cpp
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
// Microsoft SQL Server backend through ODBC (Microsoft ODBC Driver 17/18 for
// SQL Server, or FreeTDS). Built in on Windows; unixODBC or iODBC elsewhere.
//

#include "../db.h"

#ifdef WIN32
#include <windows.h>
#endif
#include <sql.h>
#include <sqlext.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace vscpdb {

namespace {

bool
ok(SQLRETURN rc)
{
  return (SQL_SUCCESS == rc) || (SQL_SUCCESS_WITH_INFO == rc) || (SQL_NO_DATA == rc);
}

/// All diagnostics of a handle; transient is set for connection, timeout and deadlock errors
std::string
diagnostics(SQLSMALLINT type, SQLHANDLE handle, bool& transient)
{
  std::string out;
  transient = false;
  for (SQLSMALLINT i = 1;; i++) {
    SQLCHAR state[6]   = { 0 };
    SQLCHAR text[1024] = { 0 };
    SQLINTEGER native  = 0;
    SQLSMALLINT len    = 0;
    if (!SQL_SUCCEEDED(SQLGetDiagRecA(type, handle, i, state, &native, text, sizeof(text), &len))) {
      break;
    }
    const std::string st(reinterpret_cast<char*>(state));
    // 08: connection, HYT0x: timeout, 40001: deadlock (try again)
    if ((0 == st.compare(0, 2, "08")) || ("HYT00" == st) || ("HYT01" == st) || ("40001" == st)) {
      transient = true;
    }
    if (!out.empty()) {
      out += "; ";
    }
    out += st + " " + reinterpret_cast<char*>(text);
  }
  return out.empty() ? std::string("unknown ODBC error") : out;
}

[[noreturn]] void
fail(SQLSMALLINT type, SQLHANDLE handle, const std::string& what)
{
  bool transient        = false;
  const std::string msg = what + ": " + diagnostics(type, handle, transient);
  throw DbError(msg, transient);
}

class OdbcStatement : public Statement {
public:
  OdbcStatement(SQLHDBC dbc, const std::string& sql)
  {
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, dbc, &m_stmt))) {
      fail(SQL_HANDLE_DBC, dbc, "Statement failed");
    }
    if (!SQL_SUCCEEDED(SQLPrepareA(m_stmt, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS))) {
      bool transient        = false;
      const std::string msg = "Prepare failed (" + sql + "): " + diagnostics(SQL_HANDLE_STMT, m_stmt, transient);
      SQLFreeHandle(SQL_HANDLE_STMT, m_stmt);
      m_stmt = SQL_NULL_HSTMT;
      throw DbError(msg, transient);
    }
  }
  ~OdbcStatement() override
  {
    if (SQL_NULL_HSTMT != m_stmt) {
      SQLFreeHandle(SQL_HANDLE_STMT, m_stmt);
    }
  }

  void execute(const std::vector<ParamValue>& params) override
  {
    run(params);
    SQLFreeStmt(m_stmt, SQL_CLOSE);
  }

  /*!
    The whole batch in one execute with arrays of parameters (column-wise),
    in chunks of kChunk rows: one round trip per chunk instead of per row.
    Row by row when a parameter has different types in different rows. When
    a row fails it throws: the writer then saves the rows one by one.
  */
  void executeBatch(const std::vector<std::vector<ParamValue>>& batch) override
  {
    for (size_t start = 0; start < batch.size(); start += kChunk) {
      const size_t end = std::min(batch.size(), start + kChunk);
      if (!runArray(batch, start, end)) {
        for (size_t r = start; r < end; r++) {
          execute(batch[r]);
        }
      }
    }
  }

  std::optional<int64_t> queryInt64(const std::vector<ParamValue>& params) override
  {
    run(params);
    std::optional<int64_t> out;
    // Skip results without rows (an INSERT before the SELECT in a batch)
    for (;;) {
      SQLSMALLINT cols = 0;
      SQLNumResultCols(m_stmt, &cols);
      if (cols > 0) {
        break;
      }
      if (SQL_NO_DATA == SQLMoreResults(m_stmt)) {
        break;
      }
    }
    if (SQL_SUCCEEDED(SQLFetch(m_stmt))) {
      SQLBIGINT value = 0;
      SQLLEN ind      = 0;
      if (SQL_SUCCEEDED(SQLGetData(m_stmt, 1, SQL_C_SBIGINT, &value, sizeof(value), &ind)) &&
          (SQL_NULL_DATA != ind)) {
        out = static_cast<int64_t>(value);
      }
    }
    SQLFreeStmt(m_stmt, SQL_CLOSE);
    return out;
  }

private:
  static constexpr size_t kChunk = 1000;

  enum class Kind { Null, Int, Double, Text, Binary };

  static Kind kindOf(const ParamValue& p)
  {
    if (std::holds_alternative<int64_t>(p)) {
      return Kind::Int;
    }
    if (std::holds_alternative<double>(p)) {
      return Kind::Double;
    }
    if (std::holds_alternative<std::string>(p)) {
      return Kind::Text;
    }
    if (std::holds_alternative<Blob>(p)) {
      return Kind::Binary;
    }
    return Kind::Null;
  }

  /// Rows [start, end) as one array execute; false when the rows cannot be put in arrays
  bool runArray(const std::vector<std::vector<ParamValue>>& batch, size_t start, size_t end)
  {
    const size_t rows = end - start;
    if (rows < 2) {
      return false;
    }
    const size_t cols = batch[start].size();
    // The type and the largest size of each parameter
    std::vector<Kind> kinds(cols, Kind::Null);
    std::vector<size_t> widths(cols, 1);
    for (size_t r = start; r < end; r++) {
      if (batch[r].size() != cols) {
        return false;
      }
      for (size_t c = 0; c < cols; c++) {
        const Kind k = kindOf(batch[r][c]);
        if (Kind::Null == k) {
          continue;
        }
        if ((Kind::Null != kinds[c]) && (kinds[c] != k)) {
          return false;
        }
        kinds[c] = k;
        if (const auto* s = std::get_if<std::string>(&batch[r][c])) {
          widths[c] = std::max(widths[c], s->size());
        }
        else if (const auto* b = std::get_if<Blob>(&batch[r][c])) {
          widths[c] = std::max(widths[c], b->size());
        }
      }
    }

    SQLFreeStmt(m_stmt, SQL_CLOSE);
    SQLFreeStmt(m_stmt, SQL_RESET_PARAMS);
    m_arrayBufs.resize(cols);
    m_arrayInd.resize(cols);
    m_status.assign(rows, 0);
    for (size_t c = 0; c < cols; c++) {
      const SQLUSMALLINT idx = static_cast<SQLUSMALLINT>(c + 1);
      size_t elem            = 1;
      SQLSMALLINT ctype = SQL_C_CHAR, sqltype = SQL_VARCHAR;
      SQLULEN colSize = 1;
      switch (kinds[c]) {
        case Kind::Int:
          elem = sizeof(SQLBIGINT), ctype = SQL_C_SBIGINT, sqltype = SQL_BIGINT, colSize = 0;
          break;
        case Kind::Double:
          elem = sizeof(double), ctype = SQL_C_DOUBLE, sqltype = SQL_DOUBLE, colSize = 0;
          break;
        case Kind::Text:
          elem = widths[c], colSize = widths[c];
          break;
        case Kind::Binary:
          elem = widths[c], ctype = SQL_C_BINARY, sqltype = SQL_VARBINARY, colSize = widths[c];
          break;
        case Kind::Null:
          break;
      }
      auto& buf = m_arrayBufs[c];
      auto& ind = m_arrayInd[c];
      buf.assign(rows * elem, 0);
      ind.assign(rows, 0);
      for (size_t r = 0; r < rows; r++) {
        const ParamValue& p = batch[start + r][c];
        uint8_t* dst        = buf.data() + r * elem;
        if (const auto* v = std::get_if<int64_t>(&p)) {
          const SQLBIGINT x = *v;
          std::memcpy(dst, &x, sizeof(x));
        }
        else if (const auto* d = std::get_if<double>(&p)) {
          std::memcpy(dst, d, sizeof(double));
        }
        else if (const auto* s = std::get_if<std::string>(&p)) {
          std::memcpy(dst, s->data(), s->size());
          ind[r] = static_cast<SQLLEN>(s->size());
          continue;
        }
        else if (const auto* b = std::get_if<Blob>(&p)) {
          if (!b->empty()) {
            std::memcpy(dst, b->data(), b->size());
          }
          ind[r] = static_cast<SQLLEN>(b->size());
          continue;
        }
        else {
          ind[r] = SQL_NULL_DATA;
          continue;
        }
        ind[r] = 0;
      }
      if (!SQL_SUCCEEDED(SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, ctype, sqltype, colSize, 0, buf.data(),
                                          static_cast<SQLLEN>(elem), ind.data()))) {
        resetArray();
        fail(SQL_HANDLE_STMT, m_stmt, "Bind failed");
      }
    }
    SQLULEN processed = 0;
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAM_BIND_TYPE, reinterpret_cast<SQLPOINTER>(SQL_PARAM_BIND_BY_COLUMN), 0);
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAM_STATUS_PTR, m_status.data(), 0);
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAMS_PROCESSED_PTR, &processed, 0);
    if (!SQL_SUCCEEDED(SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAMSET_SIZE, reinterpret_cast<SQLPOINTER>(rows), 0))) {
      resetArray(); // The driver has no parameter arrays
      return false;
    }
    // The results of every row (some drivers give one per row); the
    // diagnostics are collected as they come, the next call clears them
    std::string diag;
    bool transient = false;
    auto collect   = [&](SQLRETURN r) {
      if ((SQL_SUCCESS != r) && (SQL_NO_DATA != r)) {
        bool t        = false;
        std::string d = diagnostics(SQL_HANDLE_STMT, m_stmt, t);
        transient     = transient || t;
        if (("unknown ODBC error" != d) && (diag.find(d) == std::string::npos)) {
          diag += (diag.empty() ? "" : "; ") + d;
        }
      }
    };
    SQLRETURN rc = SQLExecute(m_stmt);
    collect(rc);
    bool failed = !ok(rc);
    while (ok(rc) && (SQL_NO_DATA != rc)) {
      rc = SQLMoreResults(m_stmt);
      collect(rc);
      failed = failed || !ok(rc);
    }
    failed = failed || (processed != rows);
    for (const SQLUSMALLINT st : m_status) {
      if ((SQL_PARAM_ERROR == st) || (SQL_PARAM_UNUSED == st)) {
        failed = true;
      }
    }
    if (failed) {
      resetArray();
      throw DbError("Execute failed: " + (diag.empty() ? std::string("unknown ODBC error") : diag), transient);
    }
    resetArray();
    return true;
  }

  /// Back to one row per execute
  void resetArray()
  {
    SQLFreeStmt(m_stmt, SQL_CLOSE);
    SQLFreeStmt(m_stmt, SQL_RESET_PARAMS);
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAMSET_SIZE, reinterpret_cast<SQLPOINTER>(1), 0);
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAM_STATUS_PTR, nullptr, 0);
    SQLSetStmtAttr(m_stmt, SQL_ATTR_PARAMS_PROCESSED_PTR, nullptr, 0);
  }

  void run(const std::vector<ParamValue>& params)
  {
    SQLFreeStmt(m_stmt, SQL_CLOSE);
    SQLFreeStmt(m_stmt, SQL_RESET_PARAMS);
    const size_t n = params.size();
    m_ints.resize(n);
    m_doubles.resize(n);
    m_ind.resize(n);
    for (size_t i = 0; i < n; i++) {
      const auto& p              = params[i];
      const SQLUSMALLINT idx     = static_cast<SQLUSMALLINT>(i + 1);
      SQLRETURN rc               = SQL_SUCCESS;
      if (std::holds_alternative<Null>(p)) {
        m_ind[i] = SQL_NULL_DATA;
        rc = SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, 1, 0, nullptr, 0, &m_ind[i]);
      }
      else if (const auto* v = std::get_if<int64_t>(&p)) {
        m_ints[i] = *v;
        m_ind[i]  = 0;
        rc = SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, SQL_C_SBIGINT, SQL_BIGINT, 0, 0, &m_ints[i], 0, &m_ind[i]);
      }
      else if (const auto* d = std::get_if<double>(&p)) {
        m_doubles[i] = *d;
        m_ind[i]     = 0;
        rc = SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, SQL_C_DOUBLE, SQL_DOUBLE, 0, 0, &m_doubles[i], 0, &m_ind[i]);
      }
      else if (const auto* s = std::get_if<std::string>(&p)) {
        // Never a null buffer, also for "" (FreeTDS refuses it: HY090)
        m_ind[i] = static_cast<SQLLEN>(s->size());
        rc = SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, SQL_C_CHAR, SQL_VARCHAR, std::max<SQLULEN>(1, s->size()), 0,
                              s->empty() ? &m_empty : const_cast<char*>(s->data()), m_ind[i], &m_ind[i]);
      }
      else if (const auto* b = std::get_if<Blob>(&p)) {
        m_ind[i] = static_cast<SQLLEN>(b->size());
        rc = SQLBindParameter(m_stmt, idx, SQL_PARAM_INPUT, SQL_C_BINARY, SQL_VARBINARY,
                              std::max<SQLULEN>(1, b->size()), 0,
                              b->empty() ? static_cast<void*>(&m_empty) : const_cast<uint8_t*>(b->data()), m_ind[i],
                              &m_ind[i]);
      }
      if (!SQL_SUCCEEDED(rc)) {
        fail(SQL_HANDLE_STMT, m_stmt, "Bind failed");
      }
    }
    const SQLRETURN rc = SQLExecute(m_stmt);
    if (!ok(rc)) {
      fail(SQL_HANDLE_STMT, m_stmt, "Execute failed");
    }
  }

  SQLHSTMT m_stmt = SQL_NULL_HSTMT;
  char m_empty    = 0; // The buffer of empty strings and blobs
  std::vector<SQLBIGINT> m_ints;
  std::vector<double> m_doubles;
  std::vector<SQLLEN> m_ind;
  std::vector<std::vector<uint8_t>> m_arrayBufs; // Parameter arrays, one per column
  std::vector<std::vector<SQLLEN>> m_arrayInd;
  std::vector<SQLUSMALLINT> m_status;
};

/// An ODBC connection string value in braces
std::string
braced(const std::string& v)
{
  std::string out = "{";
  for (const char c : v) {
    out += c;
    if ('}' == c) {
      out += '}';
    }
  }
  return out + "}";
}

class OdbcConnection : public Connection {
public:
  explicit OdbcConnection(const DbSettings& s)
  {
    std::string cs = s.connectionString;
    if (cs.empty()) {
      std::string upper = s.options;
      std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return std::toupper(c); });
      if (upper.find("DRIVER=") == std::string::npos) {
        cs = "DRIVER={ODBC Driver 18 for SQL Server};";
      }
      cs += "SERVER=" + s.host + ((s.port > 0) ? ("," + std::to_string(s.port)) : std::string()) + ";";
      cs += "DATABASE=" + braced(s.name) + ";";
      if (!s.user.empty()) {
        cs += "UID=" + braced(s.user) + ";PWD=" + braced(s.password) + ";";
      }
      cs += s.options; // For example Encrypt=yes;TrustServerCertificate=yes
    }

    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &m_env))) {
      throw DbError("ODBC: no environment", true);
    }
    SQLSetEnvAttr(m_env, SQL_ATTR_ODBC_VERSION, reinterpret_cast<SQLPOINTER>(SQL_OV_ODBC3), 0);
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, m_env, &m_dbc))) {
      SQLFreeHandle(SQL_HANDLE_ENV, m_env);
      throw DbError("ODBC: no connection handle", true);
    }
    const SQLUINTEGER timeout = static_cast<SQLUINTEGER>(std::max(2, s.connectTimeout));
    SQLSetConnectAttr(m_dbc, SQL_ATTR_LOGIN_TIMEOUT, reinterpret_cast<SQLPOINTER>(static_cast<uintptr_t>(timeout)), 0);
    const SQLRETURN rc = SQLDriverConnectA(m_dbc, nullptr, reinterpret_cast<SQLCHAR*>(const_cast<char*>(cs.c_str())),
                                           SQL_NTS, nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT);
    if (!SQL_SUCCEEDED(rc)) {
      bool transient  = false;
      std::string msg = "ODBC connection failed: " + diagnostics(SQL_HANDLE_DBC, m_dbc, transient);
      SQLFreeHandle(SQL_HANDLE_DBC, m_dbc);
      SQLFreeHandle(SQL_HANDLE_ENV, m_env);
      m_dbc = SQL_NULL_HDBC;
      m_env = SQL_NULL_HENV;
      throw DbError(msg, true);
    }
    m_connected = true;
  }

  ~OdbcConnection() override
  {
    if (m_connected) {
      SQLDisconnect(m_dbc);
    }
    if (SQL_NULL_HDBC != m_dbc) {
      SQLFreeHandle(SQL_HANDLE_DBC, m_dbc);
    }
    if (SQL_NULL_HENV != m_env) {
      SQLFreeHandle(SQL_HANDLE_ENV, m_env);
    }
  }

  void exec(const std::string& sql) override
  {
    SQLHSTMT st = SQL_NULL_HSTMT;
    if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_STMT, m_dbc, &st))) {
      fail(SQL_HANDLE_DBC, m_dbc, "Statement failed");
    }
    const SQLRETURN rc = SQLExecDirectA(st, reinterpret_cast<SQLCHAR*>(const_cast<char*>(sql.c_str())), SQL_NTS);
    if (!ok(rc)) {
      bool transient        = false;
      const std::string msg = "SQL failed (" + sql + "): " + diagnostics(SQL_HANDLE_STMT, st, transient);
      SQLFreeHandle(SQL_HANDLE_STMT, st);
      throw DbError(msg, transient);
    }
    while (SQL_SUCCEEDED(SQLMoreResults(st))) {
    }
    SQLFreeHandle(SQL_HANDLE_STMT, st);
  }

  std::unique_ptr<Statement> prepare(const std::string& sql) override
  {
    return std::make_unique<OdbcStatement>(m_dbc, sql);
  }

  void begin(void) override { setAutocommit(false); }

  void commit(void) override
  {
    const SQLRETURN rc = SQLEndTran(SQL_HANDLE_DBC, m_dbc, SQL_COMMIT);
    if (!SQL_SUCCEEDED(rc)) {
      fail(SQL_HANDLE_DBC, m_dbc, "Commit failed");
    }
    setAutocommit(true);
  }

  void rollback(void) override
  {
    SQLEndTran(SQL_HANDLE_DBC, m_dbc, SQL_ROLLBACK);
    SQLSetConnectAttr(m_dbc, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(SQL_AUTOCOMMIT_ON), 0);
  }

  ParamStyle paramStyle(void) const override { return ParamStyle::Question; }

  std::string version(void) override
  {
    char name[128] = { 0 };
    char ver[128]  = { 0 };
    char drv[128]  = { 0 };
    SQLSMALLINT len = 0;
    SQLGetInfoA(m_dbc, SQL_DBMS_NAME, name, sizeof(name), &len);
    SQLGetInfoA(m_dbc, SQL_DBMS_VER, ver, sizeof(ver), &len);
    SQLGetInfoA(m_dbc, SQL_DRIVER_NAME, drv, sizeof(drv), &len);
    return std::string(name) + " " + ver + " (ODBC " + drv + ")";
  }

private:
  void setAutocommit(bool on)
  {
    const SQLRETURN rc = SQLSetConnectAttr(
      m_dbc, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(on ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF), 0);
    if (!SQL_SUCCEEDED(rc)) {
      fail(SQL_HANDLE_DBC, m_dbc, "Autocommit failed");
    }
  }

  SQLHENV m_env = SQL_NULL_HENV;
  SQLHDBC m_dbc = SQL_NULL_HDBC;
  bool m_connected = false;
};

} // namespace

std::unique_ptr<Connection>
connectOdbc(const DbSettings& settings)
{
  if (settings.connectionString.empty() && settings.name.empty()) {
    throw std::invalid_argument("MSSQL: database name is not set (database.name)");
  }
  return std::make_unique<OdbcConnection>(settings);
}

} // namespace vscpdb
