// spool.h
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

#ifndef VSCPL2DRV_DB_SPOOL_H
#define VSCPL2DRV_DB_SPOOL_H

#include "record.h"

#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace vscpdb {

/*!
  Events on disk while the database is down or slower than the events come
  in. Events are appended to segment files (spool-<n>.vscpdb) of about
  segmentBytes; the oldest segment is read back and deleted when its events
  are in the database. Each record has a length and a CRC-32, so a record
  cut off by a crash is found and skipped.

  Not thread safe: the caller locks.
*/
class Spool {
public:
  /// What is dropped when the spool is full: count of events, for the log
  using DropFn = std::function<void(uint64_t events, const std::string& file)>;

  Spool(std::string folder, uint64_t maxBytes, uint64_t segmentBytes, DropFn onDrop = nullptr);
  ~Spool();

  /// Create the folder and find segments left from before; throws std::runtime_error
  void open(void);

  /// Close the segment being written
  void close(void);

  bool empty(void) const { return m_segments.empty(); }

  /// Bytes in all segments
  uint64_t bytes(void) const { return m_bytes; }

  /// Number of segment files
  size_t segments(void) const { return m_segments.size(); }

  /// Add an event at the end (newest). Drops the oldest segment when full.
  void append(const QueuedEvent& ev);

  /// Write events to a new segment before all others (they are older than everything spooled)
  void prepend(const std::deque<QueuedEvent>& events);

  /// Write buffered data to disk
  void flush(void);

  /*!
    Read the oldest segment. Returns false if the spool is empty. The
    segment stays on disk until remove(id) is called with the id returned.
  */
  bool readOldest(std::vector<QueuedEvent>& events, uint64_t& id);

  /// Delete a segment that has been read
  void remove(uint64_t id);

  /// Encoding of one record (for tests)
  static std::vector<uint8_t> encode(const QueuedEvent& ev);

  /// Read all valid records of a segment file; returns false if it is not a spool file
  static bool readFile(const std::string& path, std::vector<QueuedEvent>& events, bool& truncated);

private:
  std::string pathOf(uint64_t id) const;
  void openWriteSegment(void);
  void dropOldest(void);

  std::string m_folder;
  uint64_t m_maxBytes;
  uint64_t m_segmentBytes;
  DropFn m_onDrop;

  std::map<uint64_t, uint64_t> m_segments; ///< id -> bytes
  uint64_t m_bytes = 0;
  uint64_t m_nextId = 1000000000000ULL; ///< Ids below this are for prepend()
  FILE* m_write     = nullptr;          ///< Segment being written
  uint64_t m_writeId = 0;
};

/// CRC-32 (IEEE, as zlib)
uint32_t
crc32(const uint8_t* data, size_t size);

} // namespace vscpdb

#endif
