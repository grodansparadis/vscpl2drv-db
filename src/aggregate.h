// aggregate.h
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

#ifndef VSCPL2DRV_DB_AGGREGATE_H
#define VSCPL2DRV_DB_AGGREGATE_H

#include "record.h"

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace vscpdb {

/*!
  One finished (or, at stop, unfinished) period of one sensor: what the
  aggregate-insert SQL placeholders are filled with.
*/
struct AggregateRow {
  std::string name;          ///< The aggregate's name from the configuration
  int64_t periodStartNs = 0; ///< First ns of the period (UTC)
  int64_t periodEndNs   = 0; ///< First ns after the period
  std::string guid;
  uint16_t vscpClass = 0;
  uint16_t vscpType  = 0;
  std::optional<int> sensorIndex;
  std::optional<int> unit;
  std::optional<int> zone;
  std::optional<int> subzone;
  uint64_t count = 0;
  double mean    = 0;
  double median  = 0;
  double stddev  = 0; ///< Sample standard deviation (n - 1); 0 for one value
  double sum     = 0;
  double min     = 0;
  double max     = 0;
  double last    = 0;    ///< The value with the latest time in the period
  int64_t lastNs = 0;    ///< Time of that value (ns since 1970-01-01 UTC)
  bool complete  = true; ///< false: written at stop before the period ended
  int64_t guidId = 0;    ///< Set by the writer from the GUID table
};

/// Which measurements an aggregate takes; the filter decides (see config.h)
using RecordFilter = std::function<bool(const EventRecord& rec)>;

/// One aggregate of the configuration
struct AggregateSpec {
  std::string name;
  int64_t periodNs = 0;
  RecordFilter accepts; ///< Empty: all measurements
};

/// mean, median, sample standard deviation, sum, min and max of values (not
/// empty); last and lastNs are set as values are added (Aggregator::add)
void
computeStatistics(std::vector<double>& values, AggregateRow& row);

/*!
  Collects the measurement values of each sensor over periods and makes a
  row for each period when it is done.

  A period is the time from a multiple of its length since 1970-01-01 UTC,
  for each GUID, class, type, sensor index, unit, zone and subzone. An event
  is in the period of its record time (timestampNs). A period is done when
  an event received delayNs after its end has been added, or, when nothing
  is waiting (idle), when the clock passes that time. Events for a period
  that is done are late: they are counted, not added.
*/
class Aggregator {
public:
  Aggregator(std::vector<AggregateSpec> specs, int64_t delayNs);

  /// Add a record (only measurements with a finite value are used)
  void add(const EventRecord& rec);

  /// An event that is not a measurement was received at this time
  void seen(int64_t receiveNs);

  /// Move the rows of the periods that are done to out
  void collect(int64_t nowNs, bool idle, std::vector<AggregateRow>& out);

  /// Move the rows of all periods to out (at stop): complete is false
  /// for those that have not ended at nowNs
  void collectAll(int64_t nowNs, std::vector<AggregateRow>& out);

  /// Events that came for a period that was already done
  uint64_t late(void) const { return m_late; }

  /// Values kept in memory
  size_t values(void) const { return m_values; }

  /// Periods (sensors) being collected
  size_t open(void) const { return m_groups.size(); }

private:
  /// spec, period start, guid, class, type, sensorindex, unit, zone, subzone
  using Key = std::tuple<size_t, int64_t, std::string, uint16_t, uint16_t, int, int, int, int>;

  struct KeyHash {
    size_t operator()(const Key& k) const;
  };

  struct Group {
    AggregateRow row; ///< Everything but the statistics
    std::vector<double> values;
  };

  void finish(Group& g, bool complete, std::vector<AggregateRow>& out);

  std::vector<AggregateSpec> m_specs;
  std::vector<int64_t> m_doneBefore; ///< Per spec: periods starting before this are done
  int64_t m_delayNs   = 0;
  int64_t m_watermark = 0; ///< Latest receive time added
  std::unordered_map<Key, Group, KeyHash> m_groups;
  uint64_t m_late  = 0;
  size_t m_values  = 0;
};

/// Period start (ns) of a time for a period length, also before 1970
int64_t
periodStart(int64_t timeNs, int64_t periodNs);

} // namespace vscpdb

#endif
