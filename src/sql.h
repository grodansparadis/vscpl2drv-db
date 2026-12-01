// sql.h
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

#ifndef VSCPL2DRV_DB_SQL_H
#define VSCPL2DRV_DB_SQL_H

#include "aggregate.h"
#include "record.h"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace vscpdb {

/// How a database marks parameters in a prepared statement
enum class ParamStyle {
  Question, ///< ? (SQLite, MariaDB/MySQL, ODBC)
  Dollar    ///< $1, $2 ... (PostgreSQL)
};

/// A parameter value: NULL, integer, double, text or binary
struct Null {};
using Blob       = std::vector<uint8_t>;
using ParamValue = std::variant<Null, int64_t, double, std::string, Blob>;

/*!
  SQL with named placeholders (:timestamp, :guid ...). Placeholders in
  quotes, comments and PostgreSQL :: casts are left alone. The same name may
  be used more than once.
*/
class SqlTemplate {
public:
  SqlTemplate() = default;

  /// Parse sql; throws std::invalid_argument for an unknown placeholder name
  /// (the event placeholders of knownNames())
  SqlTemplate(const std::string& sql, ParamStyle style);

  /// Same, with the placeholders that can be used
  SqlTemplate(const std::string& sql, ParamStyle style, const std::vector<std::string>& known);

  /// SQL as the database gets it (placeholders replaced with ? or $n)
  const std::string& sql(void) const { return m_sql; }

  /// The placeholder names in parameter order
  const std::vector<std::string>& names(void) const { return m_names; }

  /// The parameters for a record, in order
  std::vector<ParamValue> params(const EventRecord& rec) const;

  /// The parameters for an aggregate row, in order
  std::vector<ParamValue> params(const AggregateRow& row) const;

  /// True if a placeholder is used
  bool uses(const std::string& name) const;

  /// The placeholder names that can be used in the event SQL
  static const std::vector<std::string>& knownNames(void);

  /// The placeholder names that can be used in aggregate-insert
  static const std::vector<std::string>& aggregateNames(void);

private:
  std::string m_sql;
  std::vector<std::string> m_names;
};

/*!
  Split a script into statements: at ; and at lines with only GO (as for
  SQL Server). Strings, quoted names, comments and PostgreSQL $tag$ blocks
  are kept together. Empty statements are left out; the ; is not included.
*/
std::vector<std::string>
splitStatements(const std::string& script);

/// The value of one placeholder for a record
ParamValue
paramValue(const std::string& name, const EventRecord& rec);

/// The value of one placeholder for an aggregate row
ParamValue
paramValue(const std::string& name, const AggregateRow& row);

} // namespace vscpdb

#endif
