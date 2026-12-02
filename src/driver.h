// driver.h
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

#ifndef VSCPL2DRV_DB_DRIVER_H
#define VSCPL2DRV_DB_DRIVER_H

#include "aggregate.h"
#include "changed.h"
#include "config.h"
#include "spool.h"
#include "writer.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace spdlog {
class logger;
}

namespace vscpdb {

/// Counters, as shown in the log
struct Statistics {
  std::atomic<uint64_t> received{ 0 }; ///< Events given to the driver
  std::atomic<uint64_t> filtered{ 0 }; ///< Not saved because of filter/include/exclude
  std::atomic<uint64_t> written{ 0 };  ///< Saved in the database
  std::atomic<uint64_t> rejected{ 0 }; ///< Refused by the database (statement error)
  std::atomic<uint64_t> spooled{ 0 };  ///< Written to the spool
  std::atomic<uint64_t> dropped{ 0 };  ///< Lost: queue full without spool, spool full, or spool error
  std::atomic<uint64_t> reconnects{ 0 };
  std::atomic<uint64_t> aggregates{ 0 }; ///< Aggregate rows saved
  std::atomic<uint64_t> late{ 0 };       ///< Measurements for a period already written (not aggregated)
  std::atomic<uint64_t> unchanged{ 0 };  ///< Measurements not saved because the value had not changed
};

/*!
  One instance of the driver (one VSCPOpen).
*/
class DbDriver {
public:
  DbDriver();
  ~DbDriver();

  /// Read the configuration and start; throws std::exception with what is wrong
  void open(const std::string& configPath, const std::string& guid);

  /// Same, with the configuration given (for tests)
  void open(const DriverConfig& cfg);

  /// Stop: write what can be written within a few seconds, spool the rest
  void close(void);

  /// An event from the daemon (VSCPWrite)
  void write(const vscpEvent* pev);

  /// Wait up to timeoutMs (the driver sends no events to the daemon)
  void waitRead(uint32_t timeoutMs);

  const Statistics& stats(void) const { return m_stats; }

  /// Events in memory and spool bytes (for tests and the log)
  size_t queued(void);
  uint64_t spoolBytes(void);

  /// True when the database is connected
  bool connected(void) const { return m_connected; }

  /// Wait until nothing is queued or spooled (tests); false on timeout
  bool waitIdle(uint32_t timeoutMs);

private:
  void worker(void);
  bool connectWriter(void);
  void writeBatch(std::deque<EventRecord>& records);
  void processBatch(std::deque<EventRecord>& records);
  void writeChanged(std::deque<EventRecord>& records);
  void handleAggregates(bool stopping);
  bool replaySpool(void);
  void logStats(bool final);
  void spoolOrDrop(QueuedEvent&& qe); // Caller holds m_mutex

  DriverConfig m_cfg;
  std::shared_ptr<spdlog::logger> m_log;
  std::unique_ptr<Writer> m_writer;
  std::unique_ptr<Spool> m_spool;
  std::unique_ptr<Aggregator> m_agg;    ///< Only with aggregates (worker thread)
  std::deque<AggregateRow> m_aggPending; ///< Done, not saved yet (worker thread)
  std::unique_ptr<ChangeFilter> m_changed; ///< Only with changed-only (worker thread)

  std::mutex m_mutex; ///< Queue, spool and m_spooling
  std::condition_variable m_cv;     ///< Events queued, or stop
  std::condition_variable m_cvStop; ///< Stop (for waitRead)
  std::deque<QueuedEvent> m_queue;
  bool m_spooling = false; ///< New events go to the spool until it is empty (keeps the order)

  std::thread m_thread;
  std::atomic<bool> m_stop{ false };
  std::atomic<bool> m_connected{ false };
  std::atomic<bool> m_busy{ false }; ///< The worker is writing a batch
  bool m_open = false;

  uint64_t m_replayId   = 0; ///< Spool segment being replayed
  size_t m_replayDone   = 0; ///< Its events already written (not written again after a reconnect)

  Statistics m_stats;
};

} // namespace vscpdb

#endif
