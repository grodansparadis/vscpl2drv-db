// record.cpp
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

#include "record.h"

#ifdef _WIN32
#include <winsock2.h> // vscphelper.h uses Windows types (HANDLE)
#include <windows.h>
#endif
#include <vscphelper.h>

#include <chrono>
#include <cstdio>
#include <algorithm>
#include <cstring>

namespace vscpdb {

int64_t
nowNs(void)
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
           std::chrono::system_clock::now().time_since_epoch())
    .count();
}

std::string
guidToString(const std::array<uint8_t, 16>& guid)
{
  static const char digits[] = "0123456789ABCDEF";
  std::string out(47, ':');
  for (size_t i = 0; i < 16; i++) {
    out[3 * i]     = digits[guid[i] >> 4];
    out[3 * i + 1] = digits[guid[i] & 0x0f];
  }
  return out;
}

std::string
toHex(const std::vector<uint8_t>& bytes)
{
  static const char digits[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (const uint8_t b : bytes) {
    out += digits[b >> 4];
    out += digits[b & 0x0f];
  }
  return out;
}

QueuedEvent
QueuedEvent::fromEvent(const vscpEvent* pev, int64_t receiveNs)
{
  QueuedEvent qe;
  qe.receiveNs = receiveNs;
  qe.head      = pev->head;
  qe.obid      = pev->obid;
  qe.year      = pev->year;
  qe.month     = pev->month;
  qe.timeBlock = pev->timestamp_ns; // The whole union (date fields or ns timestamp)
  qe.vscpClass = pev->vscp_class;
  qe.vscpType  = pev->vscp_type;
  std::memcpy(qe.guid.data(), pev->GUID, 16);
  const uint16_t size = (nullptr != pev->pdata) ? std::min<uint16_t>(pev->sizeData, VSCP_MAX_DATA) : 0;
  qe.data.assign(pev->pdata, pev->pdata + size);
  return qe;
}

vscpEvent
QueuedEvent::view(void) const
{
  vscpEvent ev;
  std::memset(&ev, 0, sizeof(ev));
  ev.head         = head;
  ev.obid         = obid;
  ev.year         = year;
  ev.month        = month;
  ev.timestamp_ns = timeBlock;
  ev.vscp_class   = vscpClass;
  ev.vscp_type    = vscpType;
  std::memcpy(ev.GUID, guid.data(), 16);
  ev.sizeData = static_cast<uint16_t>(data.size());
  ev.pdata    = data.empty() ? nullptr : const_cast<uint8_t*>(data.data()); // Read only use
  return ev;
}

int64_t
eventTimeNs(const QueuedEvent& qe, TimestampSource source)
{
  if (TimestampSource::Receive == source) {
    return qe.receiveNs;
  }

  // UNIX_NS frame: the event carries its own ns timestamp
  if (((qe.head & VSCP_HEADER16_FRAME_VERSION_MASK) == VSCP_HEADER16_FRAME_VERSION_UNIX_NS) ||
      ((0xffff == qe.year) && (0xff == qe.month))) {
    return (0 != qe.timeBlock) ? static_cast<int64_t>(qe.timeBlock) : qe.receiveNs;
  }

  // Original frame: date and time to the second. The microsecond timestamp
  // field is a free running counter, not a fraction of the second, so it is
  // not used.
  const vscpEvent ev = qe.view();
  if ((0 != ev.year) && (ev.month >= 1) && (ev.month <= 12) && (ev.day >= 1) && (ev.day <= 31) &&
      (ev.hour < 24) && (ev.minute < 60) && (ev.second < 61)) {
    return vscp_to_unix_ns(ev.year, ev.month, ev.day, ev.hour, ev.minute, ev.second, 0);
  }
  return qe.receiveNs; // No time in the event
}

EventRecord
makeRecord(const QueuedEvent& qe, TimestampSource source)
{
  EventRecord rec;
  rec.timestampNs = eventTimeNs(qe, source);
  rec.receiveNs   = qe.receiveNs;
  rec.guid        = guidToString(qe.guid);
  rec.vscpClass   = qe.vscpClass;
  rec.vscpType    = qe.vscpType;
  rec.head        = qe.head;
  rec.priority    = static_cast<uint8_t>((qe.head >> 5) & 0x07);
  rec.obid        = qe.obid;
  rec.data        = qe.data;

  const vscpEvent ev = qe.view();
  if (vscp_isMeasurement(&ev)) {
    double value = 0;
    if (vscp_getMeasurementAsDouble(&value, &ev)) {
      rec.value = value;
    }
    const int unit = vscp_getMeasurementUnit(&ev);
    if (unit >= 0) {
      rec.unit = unit;
    }
    const int index = vscp_getMeasurementSensorIndex(&ev);
    if (index >= 0) {
      rec.sensorIndex = index;
    }
    const int zone = vscp_getMeasurementZone(&ev);
    if (zone >= 0) {
      rec.zone = zone;
    }
    const int subzone = vscp_getMeasurementSubZone(&ev);
    if (subzone >= 0) {
      rec.subzone = subzone;
    }
    // CLASS2.MEASUREMENT_STR (1040) and CLASS2.MEASUREMENT_FLOAT (1060):
    // index, zone, subzone, unit. vscp_getMeasurementZone() gives byte 2 (the
    // subzone) as the zone for these, so take both from the data here.
    if (((VSCP_CLASS2_MEASUREMENT_STR == qe.vscpClass) || (VSCP_CLASS2_MEASUREMENT_FLOAT == qe.vscpClass)) &&
        (qe.data.size() >= 4)) {
      rec.zone    = qe.data[1];
      rec.subzone = qe.data[2];
    }
  }
  return rec;
}

} // namespace vscpdb
