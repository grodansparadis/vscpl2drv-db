// writer.h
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

#ifndef VSCPL2DRV_DB_WRITER_H
#define VSCPL2DRV_DB_WRITER_H

#include "db.h"

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace vscpdb {

/// The SQL the writer runs (see sql/README.md)
struct SqlSet {
  std::string schema;
  std::string guidInsert;
  std::string guidSelect;
  std::string insert;
  std::string aggregateInsert; ///< Empty: aggregates are not written
};

/// The SQL that comes with the driver for a database type
SqlSet
defaultSql(DbType type);

/// Messages from the writer: level 0 debug, 1 info, 2 warning, 3 error
using LogFn = std::function<void(int level, const std::string& msg)>;

/*!
  Writes records to the database: connects, creates the schema, keeps the
  GUID ids, and writes batches in transactions.
*/
class Writer {
public:
  Writer(DbSettings settings, SqlSet sql, bool createSchema, LogFn log);
  ~Writer();

  /// Connect, create the schema and prepare the statements; throws DbError
  void open(void);

  /// Disconnect (the GUID ids are kept)
  void close(void);

  bool isOpen(void) const { return static_cast<bool>(m_conn); }

  /*!
    Write the records at the front of batch. Records are removed from batch
    when they are written or rejected (a statement error that trying again
    does not fix); the number of each is added to written and rejected.
    Throws DbError with connectionLost when the connection is lost: the
    records still in batch were not written.
  */
  void write(std::deque<EventRecord>& batch, uint64_t& written, uint64_t& rejected);

  /*!
    Write aggregate rows, like write() does records: rows are removed from
    rows when they are written or rejected. Throws DbError with
    connectionLost when the connection is lost.
  */
  void writeAggregates(std::deque<AggregateRow>& rows, uint64_t& written, uint64_t& rejected);

  /// Database version, for the log
  std::string version(void);

private:
  int64_t guidId(const std::string& guid, int64_t firstSeenNs);
  int64_t guidId(EventRecord& rec);
  void insertOne(EventRecord& rec);

  DbSettings m_settings;
  SqlSet m_sqlText;
  bool m_createSchema;
  LogFn m_log;

  std::unique_ptr<Connection> m_conn;
  SqlTemplate m_guidInsertTpl;
  SqlTemplate m_guidSelectTpl;
  SqlTemplate m_insertTpl;
  SqlTemplate m_aggregateTpl;
  std::unique_ptr<Statement> m_guidInsert;
  std::unique_ptr<Statement> m_guidSelect;
  std::unique_ptr<Statement> m_insert;
  std::unique_ptr<Statement> m_aggregateInsert;
  std::unordered_map<std::string, int64_t> m_guidIds;
};

} // namespace vscpdb

#endif
