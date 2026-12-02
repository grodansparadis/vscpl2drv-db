// aggregate.cpp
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

#include "aggregate.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace vscpdb {

int64_t
periodStart(int64_t timeNs, int64_t periodNs)
{
  int64_t q = timeNs / periodNs;
  if ((timeNs % periodNs) < 0) {
    q--; // Round down also for times before 1970
  }
  return q * periodNs;
}

void
computeStatistics(std::vector<double>& values, AggregateRow& row)
{
  const size_t n = values.size();
  row.count      = n;
  if (0 == n) {
    return;
  }

  double sum = 0;
  double mn  = values[0];
  double mx  = values[0];
  for (double v : values) {
    sum += v;
    mn = std::min(mn, v);
    mx = std::max(mx, v);
  }
  const double mean = sum / static_cast<double>(n);

  // Two passes: the squared deviations from the mean (numerically stable)
  double sq = 0;
  for (double v : values) {
    sq += (v - mean) * (v - mean);
  }

  // Median: the middle value, or the mean of the two middle values
  const size_t mid = n / 2;
  std::nth_element(values.begin(), values.begin() + mid, values.end());
  double median = values[mid];
  if (0 == (n % 2)) {
    const double below = *std::max_element(values.begin(), values.begin() + mid);
    median             = (below + median) / 2;
  }

  row.sum    = sum;
  row.min    = mn;
  row.max    = mx;
  row.mean   = mean;
  row.median = median;
  row.stddev = (n > 1) ? std::sqrt(sq / static_cast<double>(n - 1)) : 0;
}

size_t
Aggregator::KeyHash::operator()(const Key& k) const
{
  size_t h        = std::hash<std::string>()(std::get<2>(k));
  auto combine    = [&h](uint64_t v) { h ^= std::hash<uint64_t>()(v) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
  combine(std::get<0>(k));
  combine(static_cast<uint64_t>(std::get<1>(k)));
  combine((static_cast<uint64_t>(std::get<3>(k)) << 16) | std::get<4>(k));
  combine((static_cast<uint64_t>(static_cast<uint16_t>(std::get<5>(k))) << 48) |
          (static_cast<uint64_t>(static_cast<uint16_t>(std::get<6>(k))) << 32) |
          (static_cast<uint64_t>(static_cast<uint16_t>(std::get<7>(k))) << 16) |
          static_cast<uint16_t>(std::get<8>(k)));
  return h;
}

void
Aggregator::seen(int64_t receiveNs)
{
  m_watermark = std::max(m_watermark, receiveNs);
}

Aggregator::Aggregator(std::vector<AggregateSpec> specs, int64_t delayNs)
  : m_specs(std::move(specs))
  , m_doneBefore(m_specs.size(), std::numeric_limits<int64_t>::min())
  , m_delayNs(delayNs)
{
}

void
Aggregator::add(const EventRecord& rec)
{
  m_watermark = std::max(m_watermark, rec.receiveNs);
  if (!rec.value || !std::isfinite(*rec.value)) {
    return; // Not a measurement
  }
  for (size_t i = 0; i < m_specs.size(); i++) {
    const AggregateSpec& spec = m_specs[i];
    if (spec.accepts && !spec.accepts(rec)) {
      continue;
    }
    const int64_t start = periodStart(rec.timestampNs, spec.periodNs);
    if (start < m_doneBefore[i]) {
      m_late++;
      continue;
    }
    const Key key{ i,
                   start,
                   rec.guid,
                   rec.vscpClass,
                   rec.vscpType,
                   rec.sensorIndex.value_or(-1),
                   rec.unit.value_or(-1),
                   rec.zone.value_or(-1),
                   rec.subzone.value_or(-1) };
    auto it = m_groups.find(key);
    if (it == m_groups.end()) {
      Group g;
      g.row.name          = spec.name;
      g.row.periodStartNs = start;
      g.row.periodEndNs   = start + spec.periodNs;
      g.row.guid          = rec.guid;
      g.row.vscpClass     = rec.vscpClass;
      g.row.vscpType      = rec.vscpType;
      g.row.sensorIndex   = rec.sensorIndex;
      g.row.unit          = rec.unit;
      g.row.zone          = rec.zone;
      g.row.subzone       = rec.subzone;
      it                  = m_groups.emplace(key, std::move(g)).first;
    }
    Group& g = it->second;
    // The last value: the latest time; of equal times the one added last
    if (g.values.empty() || (rec.timestampNs >= g.row.lastNs)) {
      g.row.last   = *rec.value;
      g.row.lastNs = rec.timestampNs;
    }
    g.values.push_back(*rec.value);
    m_values++;
  }
}

void
Aggregator::finish(Group& g, bool complete, std::vector<AggregateRow>& out)
{
  m_values -= g.values.size();
  computeStatistics(g.values, g.row);
  g.row.complete = complete;
  out.push_back(std::move(g.row));
}

void
Aggregator::collect(int64_t nowNs, bool idle, std::vector<AggregateRow>& out)
{
  // Periods that end at or before this are done
  int64_t limit = m_watermark - m_delayNs;
  if (idle) {
    limit = std::max(limit, nowNs - m_delayNs);
  }
  for (size_t i = 0; i < m_specs.size(); i++) {
    // The period that holds limit is not done; the ones before it are
    m_doneBefore[i] = std::max(m_doneBefore[i], periodStart(limit, m_specs[i].periodNs));
  }
  for (auto it = m_groups.begin(); it != m_groups.end();) {
    const size_t spec = std::get<0>(it->first);
    if (it->second.row.periodStartNs < m_doneBefore[spec]) {
      finish(it->second, true, out);
      it = m_groups.erase(it);
    }
    else {
      ++it;
    }
  }
}

void
Aggregator::collectAll(int64_t nowNs, std::vector<AggregateRow>& out)
{
  for (auto& item : m_groups) {
    finish(item.second, item.second.row.periodEndNs <= nowNs, out);
  }
  m_groups.clear();
}

} // namespace vscpdb
