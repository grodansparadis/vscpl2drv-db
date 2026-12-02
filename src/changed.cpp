// changed.cpp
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

#include "changed.h"

#include <cmath>

namespace vscpdb {

ChangeFilter::ChangeFilter(const ChangedOnly& cfg)
  : m_cfg(cfg)
{
}

std::string
ChangeFilter::key(const EventRecord& rec)
{
  std::string k = rec.guid;
  for (int v : { static_cast<int>(rec.vscpClass), static_cast<int>(rec.vscpType), rec.sensorIndex.value_or(-1),
                 rec.unit.value_or(-1), rec.zone.value_or(-1), rec.subzone.value_or(-1) }) {
    k += '|';
    k += std::to_string(v);
  }
  return k;
}

bool
ChangeFilter::mustSave(const EventRecord& rec, const Last* last) const
{
  if (nullptr == last) {
    return true; // The first value of the sensor
  }
  const double value = *rec.value;
  if (0 == m_cfg.minChange) {
    if (value != last->value) {
      return true;
    }
  }
  else if (std::fabs(value - last->value) >= m_cfg.minChange) {
    return true;
  }
  if (m_cfg.maxInterval &&
      (rec.timestampNs - last->timestampNs >= static_cast<int64_t>(m_cfg.maxInterval) * 1000000000LL)) {
    return true; // Unchanged, but the last one saved is old
  }
  return false;
}

std::vector<bool>
ChangeFilter::decide(const std::deque<EventRecord>& records) const
{
  std::vector<bool> save(records.size(), true);
  std::unordered_map<std::string, Last> batch; // Saved earlier in this batch
  for (size_t i = 0; i < records.size(); i++) {
    const EventRecord& rec = records[i];
    if (!rec.value || !std::isfinite(*rec.value)) {
      continue; // Not a measurement (or no number): always saved
    }
    const std::string k = key(rec);
    const Last* last    = nullptr;
    auto b              = batch.find(k);
    if (b != batch.end()) {
      last = &b->second;
    }
    else {
      auto it = m_last.find(k);
      if (it != m_last.end()) {
        last = &it->second;
      }
    }
    save[i] = mustSave(rec, last);
    if (save[i]) {
      batch[k] = Last{ *rec.value, rec.timestampNs };
    }
  }
  return save;
}

void
ChangeFilter::saved(const EventRecord& rec)
{
  if (rec.value && std::isfinite(*rec.value)) {
    m_last[key(rec)] = Last{ *rec.value, rec.timestampNs };
  }
}

} // namespace vscpdb
