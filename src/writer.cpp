// writer.cpp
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

#include "writer.h"

#include "sqldefaults.h" // Generated from sql/ by CMake

#include <utility>

namespace vscpdb {

SqlSet
defaultSql(DbType type)
{
  switch (type) {
    case DbType::SQLite:
      return { sqldefaults::sqlite_schema, sqldefaults::sqlite_guid_insert, sqldefaults::sqlite_guid_select,
               sqldefaults::sqlite_insert, sqldefaults::sqlite_aggregate_insert };
    case DbType::PostgreSQL:
      return { sqldefaults::postgresql_schema, sqldefaults::postgresql_guid_insert,
               sqldefaults::postgresql_guid_select, sqldefaults::postgresql_insert, sqldefaults::postgresql_aggregate_insert };
    case DbType::MariaDB:
      return { sqldefaults::mariadb_schema, sqldefaults::mariadb_guid_insert, sqldefaults::mariadb_guid_select,
               sqldefaults::mariadb_insert, sqldefaults::mariadb_aggregate_insert };
    case DbType::MSSQL:
      return { sqldefaults::mssql_schema, sqldefaults::mssql_guid_insert, sqldefaults::mssql_guid_select,
               sqldefaults::mssql_insert, sqldefaults::mssql_aggregate_insert };
  }
  return {};
}

Writer::Writer(DbSettings settings, SqlSet sql, bool createSchema, LogFn log)
  : m_settings(std::move(settings))
  , m_sqlText(std::move(sql))
  , m_createSchema(createSchema)
  , m_log(std::move(log))
{
}

Writer::~Writer()
{
  close();
}

void
Writer::open(void)
{
  close();
  m_conn = connect(m_settings);
  try {
    if (m_createSchema && !m_sqlText.schema.empty()) {
      for (const auto& stmt : splitStatements(m_sqlText.schema)) {
        m_conn->exec(stmt);
      }
    }
    const ParamStyle style = m_conn->paramStyle();
    m_guidInsertTpl        = SqlTemplate(m_sqlText.guidInsert, style);
    m_guidSelectTpl        = SqlTemplate(m_sqlText.guidSelect, style);
    m_insertTpl            = SqlTemplate(m_sqlText.insert, style);
    m_aggregateTpl         = SqlTemplate(m_sqlText.aggregateInsert, style, SqlTemplate::aggregateNames());
    // The GUID table only when the inserts use its ids (its own SQL may not
    // have a GUID table at all)
    if (m_insertTpl.uses("guid_id") || m_aggregateTpl.uses("guid_id")) {
      if (!m_sqlText.guidInsert.empty()) {
        m_guidInsert = m_conn->prepare(m_guidInsertTpl.sql());
      }
      if (!m_sqlText.guidSelect.empty()) {
        m_guidSelect = m_conn->prepare(m_guidSelectTpl.sql());
      }
    }
    m_insert = m_conn->prepare(m_insertTpl.sql());
    if (!m_sqlText.aggregateInsert.empty()) {
      m_aggregateInsert = m_conn->prepare(m_aggregateTpl.sql());
    }
  }
  catch (...) {
    close();
    throw;
  }
}

void
Writer::close(void)
{
  m_guidInsert.reset();
  m_guidSelect.reset();
  m_insert.reset();
  m_aggregateInsert.reset();
  m_conn.reset();
}

std::string
Writer::version(void)
{
  return m_conn ? m_conn->version() : std::string();
}

int64_t
Writer::guidId(EventRecord& rec)
{
  const auto it = m_guidIds.find(rec.guid);
  if (it != m_guidIds.end()) {
    return it->second;
  }
  if (!m_guidSelect) {
    return 0; // The insert does not use the GUID table
  }
  // Autocommit: the id stays valid even if the batch is rolled back
  if (m_guidInsert) {
    m_guidInsert->execute(m_guidInsertTpl.params(rec));
  }
  const auto id = m_guidSelect->queryInt64(m_guidSelectTpl.params(rec));
  if (!id) {
    throw DbError("GUID " + rec.guid + " is not in the GUID table after the insert (check guid-insert/guid-select)",
                  false);
  }
  m_guidIds[rec.guid] = *id;
  if (m_log) {
    m_log(0, "New GUID " + rec.guid + " has id " + std::to_string(*id));
  }
  return *id;
}

int64_t
Writer::guidId(const std::string& guid, int64_t firstSeenNs)
{
  // The GUID SQL takes the placeholders of an event
  EventRecord rec;
  rec.guid        = guid;
  rec.timestampNs = firstSeenNs;
  rec.receiveNs   = firstSeenNs;
  return guidId(rec);
}

void
Writer::insertOne(EventRecord& rec)
{
  m_insert->execute(m_insertTpl.params(rec));
}

void
Writer::write(std::deque<EventRecord>& batch, uint64_t& written, uint64_t& rejected)
{
  if (!m_conn) {
    throw DbError("Not connected", true);
  }
  if (batch.empty()) {
    return;
  }

  // GUID ids first, outside the transaction. A record whose GUID cannot be
  // stored is rejected.
  const bool needId = m_insertTpl.uses("guid_id");
  if (needId) {
    for (auto it = batch.begin(); it != batch.end();) {
      try {
        it->guidId = guidId(*it);
        ++it;
      }
      catch (const DbError& e) {
        if (e.connectionLost()) {
          throw;
        }
        if (m_log) {
          m_log(3, std::string("Event rejected, its GUID could not be saved: ") + e.what());
        }
        rejected++;
        it = batch.erase(it);
      }
    }
  }

  // The whole batch in one transaction
  try {
    std::vector<std::vector<ParamValue>> params;
    params.reserve(batch.size());
    for (const auto& rec : batch) {
      params.push_back(m_insertTpl.params(rec));
    }
    m_conn->begin();
    m_insert->executeBatch(params);
    m_conn->commit();
    written += batch.size();
    batch.clear();
    return;
  }
  catch (const DbError& e) {
    try {
      m_conn->rollback();
    }
    catch (...) {
    }
    if (e.connectionLost()) {
      throw;
    }
    if (m_log) {
      m_log(2, std::string("A batch failed, saving its events one by one: ") + e.what());
    }
  }

  // A statement error: one record at a time, so only the bad ones are lost
  while (!batch.empty()) {
    try {
      insertOne(batch.front());
      written++;
    }
    catch (const DbError& e) {
      if (e.connectionLost()) {
        throw;
      }
      const auto& rec = batch.front();
      if (m_log) {
        m_log(3, "Event rejected (class " + std::to_string(rec.vscpClass) + ", type " + std::to_string(rec.vscpType) +
                   ", GUID " + rec.guid + "): " + e.what());
      }
      rejected++;
    }
    batch.pop_front();
  }
}

void
Writer::writeAggregates(std::deque<AggregateRow>& rows, uint64_t& written, uint64_t& rejected)
{
  if (!m_conn) {
    throw DbError("Not connected", true);
  }
  if (rows.empty() || !m_aggregateInsert) {
    return;
  }

  auto describe = [](const AggregateRow& row) {
    return "aggregate " + row.name + " (class " + std::to_string(row.vscpClass) + ", type " +
           std::to_string(row.vscpType) + ", GUID " + row.guid + ")";
  };

  if (m_aggregateTpl.uses("guid_id")) {
    for (auto it = rows.begin(); it != rows.end();) {
      try {
        it->guidId = guidId(it->guid, it->periodStartNs);
        ++it;
      }
      catch (const DbError& e) {
        if (e.connectionLost()) {
          throw;
        }
        if (m_log) {
          m_log(3, "Rejected " + describe(*it) + ", its GUID could not be saved: " + e.what());
        }
        rejected++;
        it = rows.erase(it);
      }
    }
  }

  try {
    std::vector<std::vector<ParamValue>> params;
    params.reserve(rows.size());
    for (const auto& row : rows) {
      params.push_back(m_aggregateTpl.params(row));
    }
    m_conn->begin();
    m_aggregateInsert->executeBatch(params);
    m_conn->commit();
    written += rows.size();
    rows.clear();
    return;
  }
  catch (const DbError& e) {
    try {
      m_conn->rollback();
    }
    catch (...) {
    }
    if (e.connectionLost()) {
      throw;
    }
    if (m_log) {
      m_log(2, std::string("Saving aggregates failed, saving them one by one: ") + e.what());
    }
  }

  while (!rows.empty()) {
    try {
      m_aggregateInsert->execute(m_aggregateTpl.params(rows.front()));
      written++;
    }
    catch (const DbError& e) {
      if (e.connectionLost()) {
        throw;
      }
      if (m_log) {
        m_log(3, "Rejected " + describe(rows.front()) + ": " + e.what());
      }
      rejected++;
    }
    rows.pop_front();
  }
}

} // namespace vscpdb
