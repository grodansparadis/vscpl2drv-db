// record.h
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

#ifndef VSCPL2DRV_DB_RECORD_H
#define VSCPL2DRV_DB_RECORD_H

#include <vscp.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace vscpdb {

/*!
  An event as it is queued and spooled: a copy of the VSCP event (with its
  data) and the time the driver received it.
*/
struct QueuedEvent {
  int64_t receiveNs = 0; ///< When VSCPWrite got it, ns since 1970-01-01 UTC
  uint16_t head     = 0;
  uint32_t obid     = 0;
  uint16_t year     = 0;
  uint8_t month     = 0;
  uint64_t timeBlock = 0; ///< day/hour/minute/second/timestamp, or timestamp_ns (UNIX_NS frame)
  uint16_t vscpClass = 0;
  uint16_t vscpType  = 0;
  std::array<uint8_t, 16> guid{};
  std::vector<uint8_t> data;

  /// Copy an event (pev must be valid)
  static QueuedEvent fromEvent(const vscpEvent* pev, int64_t receiveNs);

  /// Build a vscpEvent that points to this object's data (valid while it lives)
  vscpEvent view(void) const;
};

/// Where the timestamp of a record comes from
enum class TimestampSource {
  Event,  ///< The event's time (UNIX_NS frame, or its date fields); receive time if it has none
  Receive ///< When the driver received the event
};

/*!
  The values saved for an event: what the SQL placeholders are filled with.
*/
struct EventRecord {
  int64_t timestampNs = 0;
  int64_t receiveNs   = 0;
  std::string guid; ///< FF:FF:...:01
  std::array<uint8_t, 16> guidBytes{}; ///< The same GUID as bytes
  uint16_t vscpClass = 0;
  uint16_t vscpType  = 0;
  uint16_t head      = 0;
  uint8_t priority   = 0;
  uint32_t obid      = 0;
  std::optional<double> value;
  std::optional<int> unit;
  std::optional<int> sensorIndex;
  std::optional<int> zone;
  std::optional<int> subzone;
  std::vector<uint8_t> data;
  int64_t guidId = 0; ///< Set by the writer from the GUID table
};

/// Time of an event in ns since 1970-01-01 UTC, or receiveNs if it has none
int64_t
eventTimeNs(const QueuedEvent& qe, TimestampSource source);

/// The record for an event (measurement values decoded with the vscp helpers)
EventRecord
makeRecord(const QueuedEvent& qe, TimestampSource source);

/// Current time in ns since 1970-01-01 UTC
int64_t
nowNs(void);

/// GUID as FF:FF:...:01
std::string
guidToString(const std::array<uint8_t, 16>& guid);

/// Bytes as upper case hex without separators
std::string
toHex(const std::vector<uint8_t>& bytes);

} // namespace vscpdb

#endif
