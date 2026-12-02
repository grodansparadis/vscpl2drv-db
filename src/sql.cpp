// sql.cpp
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

#include "sql.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace vscpdb {

const std::vector<std::string>&
SqlTemplate::knownNames(void)
{
  static const std::vector<std::string> names = { "timestamp", "receive_timestamp", "guid", "guid_id", "class",
                                                  "type",      "priority",          "head", "obid",    "value",
                                                  "unit",      "sensorindex",       "zone", "subzone", "data",
                                                  "data_hex",  "size" };
  return names;
}

const std::vector<std::string>&
SqlTemplate::aggregateNames(void)
{
  static const std::vector<std::string> names = { "name",   "period_start", "period_end", "period", "guid",
                                                  "guid_id", "class",       "type",       "sensorindex",
                                                  "unit",   "zone",         "subzone",    "count",  "mean",
                                                  "median", "stddev",       "sum",        "min",    "max",
                                                  "last",   "last_timestamp", "complete" };
  return names;
}

namespace {

bool
isNameChar(char c)
{
  return std::isalnum(static_cast<unsigned char>(c)) || ('_' == c);
}

/// Length of a $tag$ opener at s[i], or 0
size_t
dollarTag(const std::string& s, size_t i)
{
  if ('$' != s[i]) {
    return 0;
  }
  size_t j = i + 1;
  while ((j < s.size()) && isNameChar(s[j]) && !std::isdigit(static_cast<unsigned char>(s[j]))) {
    j++;
  }
  return ((j < s.size()) && ('$' == s[j])) ? (j - i + 1) : 0;
}

/*!
  Walk sql and call onCode(i) for every character outside strings, quoted
  names, comments and dollar quoted blocks. onCode returns how many
  characters it took (0: only this one, copied by the caller).
*/
template<typename Fn>
void
scanCode(const std::string& s, std::string& out, Fn onCode)
{
  size_t i = 0;
  while (i < s.size()) {
    const char c = s[i];
    // -- comment to end of line
    if (('-' == c) && (i + 1 < s.size()) && ('-' == s[i + 1])) {
      const size_t end = s.find('\n', i);
      const size_t stop = (std::string::npos == end) ? s.size() : end;
      out.append(s, i, stop - i);
      i = stop;
      continue;
    }
    // /* comment */
    if (('/' == c) && (i + 1 < s.size()) && ('*' == s[i + 1])) {
      const size_t end  = s.find("*/", i + 2);
      const size_t stop = (std::string::npos == end) ? s.size() : end + 2;
      out.append(s, i, stop - i);
      i = stop;
      continue;
    }
    // 'string', "name", `name` (a doubled quote is part of it)
    if (('\'' == c) || ('"' == c) || ('`' == c)) {
      size_t j = i + 1;
      while (j < s.size()) {
        if (s[j] == c) {
          if ((j + 1 < s.size()) && (s[j + 1] == c)) {
            j += 2;
            continue;
          }
          break;
        }
        j++;
      }
      const size_t stop = std::min(j + 1, s.size());
      out.append(s, i, stop - i);
      i = stop;
      continue;
    }
    // $tag$ ... $tag$ (PostgreSQL)
    const size_t tagLen = dollarTag(s, i);
    if (tagLen > 0) {
      const std::string tag = s.substr(i, tagLen);
      const size_t end      = s.find(tag, i + tagLen);
      const size_t stop     = (std::string::npos == end) ? s.size() : end + tagLen;
      out.append(s, i, stop - i);
      i = stop;
      continue;
    }
    const size_t taken = onCode(i);
    if (0 == taken) {
      out += c;
      i++;
    }
    else {
      i += taken;
    }
  }
}

} // namespace

SqlTemplate::SqlTemplate(const std::string& sql, ParamStyle style)
  : SqlTemplate(sql, style, knownNames())
{
}

SqlTemplate::SqlTemplate(const std::string& sql, ParamStyle style, const std::vector<std::string>& known)
{
  scanCode(sql, m_sql, [&](size_t i) -> size_t {
    if (':' != sql[i]) {
      return 0;
    }
    // :: cast (PostgreSQL) or := (assignment)
    if ((i + 1 < sql.size()) && ((':' == sql[i + 1]) || ('=' == sql[i + 1]))) {
      m_sql.append(sql, i, 2);
      return 2;
    }
    if ((i > 0) && (':' == sql[i - 1])) {
      return 0;
    }
    size_t j = i + 1;
    while ((j < sql.size()) && isNameChar(sql[j])) {
      j++;
    }
    if (j == i + 1) {
      return 0; // A lone colon
    }
    std::string name = sql.substr(i + 1, j - i - 1);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) { return std::tolower(ch); });
    if (std::find(known.begin(), known.end(), name) == known.end()) {
      throw std::invalid_argument("Unknown placeholder :" + name + " in SQL: " + sql);
    }
    m_names.push_back(name);
    m_sql += (ParamStyle::Dollar == style) ? ("$" + std::to_string(m_names.size())) : std::string("?");
    return j - i;
  });
}

bool
SqlTemplate::uses(const std::string& name) const
{
  return std::find(m_names.begin(), m_names.end(), name) != m_names.end();
}

std::vector<ParamValue>
SqlTemplate::params(const EventRecord& rec) const
{
  std::vector<ParamValue> out;
  out.reserve(m_names.size());
  for (const auto& name : m_names) {
    out.push_back(paramValue(name, rec));
  }
  return out;
}

std::vector<ParamValue>
SqlTemplate::params(const AggregateRow& row) const
{
  std::vector<ParamValue> out;
  out.reserve(m_names.size());
  for (const auto& name : m_names) {
    out.push_back(paramValue(name, row));
  }
  return out;
}

ParamValue
paramValue(const std::string& name, const AggregateRow& row)
{
  auto optInt = [](const std::optional<int>& v) -> ParamValue {
    return v ? ParamValue(static_cast<int64_t>(*v)) : ParamValue(Null{});
  };
  if ("name" == name) {
    return row.name;
  }
  if ("period_start" == name) {
    return row.periodStartNs;
  }
  if ("period_end" == name) {
    return row.periodEndNs;
  }
  if ("period" == name) {
    return (row.periodEndNs - row.periodStartNs) / 1000000000; // Seconds
  }
  if ("guid" == name) {
    return row.guid;
  }
  if ("guid_id" == name) {
    return row.guidId;
  }
  if ("class" == name) {
    return static_cast<int64_t>(row.vscpClass);
  }
  if ("type" == name) {
    return static_cast<int64_t>(row.vscpType);
  }
  if ("sensorindex" == name) {
    return optInt(row.sensorIndex);
  }
  if ("unit" == name) {
    return optInt(row.unit);
  }
  if ("zone" == name) {
    return optInt(row.zone);
  }
  if ("subzone" == name) {
    return optInt(row.subzone);
  }
  if ("count" == name) {
    return static_cast<int64_t>(row.count);
  }
  if ("mean" == name) {
    return row.mean;
  }
  if ("median" == name) {
    return row.median;
  }
  if ("stddev" == name) {
    return row.stddev;
  }
  if ("sum" == name) {
    return row.sum;
  }
  if ("min" == name) {
    return row.min;
  }
  if ("max" == name) {
    return row.max;
  }
  if ("last" == name) {
    return row.last;
  }
  if ("last_timestamp" == name) {
    return row.lastNs;
  }
  if ("complete" == name) {
    return static_cast<int64_t>(row.complete ? 1 : 0);
  }
  throw std::invalid_argument("Unknown placeholder :" + name);
}

ParamValue
paramValue(const std::string& name, const EventRecord& rec)
{
  auto optInt = [](const std::optional<int>& v) -> ParamValue {
    return v ? ParamValue(static_cast<int64_t>(*v)) : ParamValue(Null{});
  };
  if ("timestamp" == name) {
    return rec.timestampNs;
  }
  if ("receive_timestamp" == name) {
    return rec.receiveNs;
  }
  if ("guid" == name) {
    return rec.guid;
  }
  if ("guid_id" == name) {
    return rec.guidId;
  }
  if ("class" == name) {
    return static_cast<int64_t>(rec.vscpClass);
  }
  if ("type" == name) {
    return static_cast<int64_t>(rec.vscpType);
  }
  if ("priority" == name) {
    return static_cast<int64_t>(rec.priority);
  }
  if ("head" == name) {
    return static_cast<int64_t>(rec.head);
  }
  if ("obid" == name) {
    return static_cast<int64_t>(rec.obid);
  }
  if ("value" == name) {
    return rec.value ? ParamValue(*rec.value) : ParamValue(Null{});
  }
  if ("unit" == name) {
    return optInt(rec.unit);
  }
  if ("sensorindex" == name) {
    return optInt(rec.sensorIndex);
  }
  if ("zone" == name) {
    return optInt(rec.zone);
  }
  if ("subzone" == name) {
    return optInt(rec.subzone);
  }
  if ("data" == name) {
    return Blob(rec.data);
  }
  if ("data_hex" == name) {
    return toHex(rec.data);
  }
  if ("size" == name) {
    return static_cast<int64_t>(rec.data.size());
  }
  throw std::invalid_argument("Unknown placeholder :" + name);
}

std::vector<std::string>
splitStatements(const std::string& script)
{
  std::vector<std::string> statements;
  std::string current;
  auto flush = [&]() {
    const auto first = current.find_first_not_of(" \t\r\n");
    if (std::string::npos != first) {
      const auto last = current.find_last_not_of(" \t\r\n");
      std::string stmt = current.substr(first, last - first + 1);
      // A statement that is only comments is left out
      bool code = false;
      size_t i  = 0;
      while (i < stmt.size()) {
        if (('-' == stmt[i]) && (i + 1 < stmt.size()) && ('-' == stmt[i + 1])) {
          const size_t end = stmt.find('\n', i);
          i                = (std::string::npos == end) ? stmt.size() : end;
          continue;
        }
        if (('/' == stmt[i]) && (i + 1 < stmt.size()) && ('*' == stmt[i + 1])) {
          const size_t end = stmt.find("*/", i + 2);
          i                = (std::string::npos == end) ? stmt.size() : end + 2;
          continue;
        }
        if (!std::isspace(static_cast<unsigned char>(stmt[i]))) {
          code = true;
          break;
        }
        i++;
      }
      if (code) {
        statements.push_back(stmt);
      }
    }
    current.clear();
  };

  scanCode(script, current, [&](size_t i) -> size_t {
    if (';' == script[i]) {
      flush();
      return 1;
    }
    // A line with only GO (any case)
    if (('\n' == script[i]) || (0 == i)) {
      size_t start = ('\n' == script[i]) ? i + 1 : i;
      size_t j     = start;
      while ((j < script.size()) && ((' ' == script[j]) || ('\t' == script[j]))) {
        j++;
      }
      if ((j + 1 < script.size()) && (('G' == script[j]) || ('g' == script[j])) &&
          (('O' == script[j + 1]) || ('o' == script[j + 1]))) {
        size_t k = j + 2;
        while ((k < script.size()) && ((' ' == script[k]) || ('\t' == script[k]) || ('\r' == script[k]))) {
          k++;
        }
        if ((k >= script.size()) || ('\n' == script[k])) {
          if ('\n' == script[i]) {
            current += '\n';
          }
          flush();
          return k - i;
        }
      }
    }
    return 0;
  });
  flush();
  return statements;
}

} // namespace vscpdb
