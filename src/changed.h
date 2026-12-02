// changed.h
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

#ifndef VSCPL2DRV_DB_CHANGED_H
#define VSCPL2DRV_DB_CHANGED_H

#include "config.h"
#include "record.h"

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace vscpdb {

/*!
  Decides which measurements are saved with "changed-only": a measurement is
  saved when its value differs (by at least min-change) from the last value
  saved for the same sensor (GUID, class, type, sensor index, unit, zone and
  subzone), when nothing has been saved for the sensor yet (also after a
  restart), or when the last value saved is max-interval old. Events that are
  not measurements are always saved.

  The comparison is with the last value *saved*, so a slow drift is saved
  once it adds up to min-change.
*/
class ChangeFilter {
public:
  explicit ChangeFilter(const ChangedOnly& cfg);

  /*!
    For each record: true if it is to be saved. Records earlier in the
    batch count as saved for the ones after them. Does not change the
    state: call saved() for the records that were written.
  */
  std::vector<bool> decide(const std::deque<EventRecord>& records) const;

  /// A record was written: it is the last value saved for its sensor
  void saved(const EventRecord& rec);

  /// Sensors with a saved value
  size_t sensors(void) const { return m_last.size(); }

private:
  struct Last {
    double value        = 0;
    int64_t timestampNs = 0;
  };

  static std::string key(const EventRecord& rec);
  bool mustSave(const EventRecord& rec, const Last* last) const;

  ChangedOnly m_cfg;
  std::unordered_map<std::string, Last> m_last;
};

} // namespace vscpdb

#endif
