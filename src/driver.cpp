// driver.cpp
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

#include "driver.h"

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace std::chrono;

namespace vscpdb {

namespace {

/// Close does not wait longer than this for the database
const milliseconds CLOSE_WRITE_TIME(5000);

std::shared_ptr<spdlog::logger>
makeLogger(const LogSettings& ls)
{
  std::vector<spdlog::sink_ptr> sinks;
  if (ls.consoleEnable) {
    auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    console->set_level(spdlog::level::from_str(ls.consoleLevel));
    console->set_pattern(ls.consolePattern);
    sinks.push_back(console);
  }
  if (ls.fileEnable) {
    try {
      auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(ls.filePath, ls.fileMaxSize, ls.fileMaxFiles);
      file->set_level(spdlog::level::from_str(ls.fileLevel));
      file->set_pattern(ls.filePattern);
      sinks.push_back(file);
    }
    catch (const spdlog::spdlog_ex& e) {
      std::fprintf(stderr, "[vscpl2drv-db] Unable to open log file %s: %s\n", ls.filePath.c_str(), e.what());
    }
  }
  // Not registered: each driver instance has its own logger
  auto logger = std::make_shared<spdlog::logger>("vscpl2drv-db", sinks.begin(), sinks.end());
  logger->set_level(spdlog::level::trace); // The sinks decide
  logger->flush_on(spdlog::level::warn);
  return logger;
}

std::string
megabytes(uint64_t bytes)
{
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return buf;
}

} // namespace

DbDriver::DbDriver() = default;

DbDriver::~DbDriver()
{
  close();
}

void
DbDriver::open(const std::string& configPath, const std::string& guid)
{
  (void)guid; // The driver sends no events of its own
  open(loadConfig(configPath));
}

void
DbDriver::open(const DriverConfig& cfg)
{
  close();
  m_cfg = cfg;
  m_log = makeLogger(cfg.logging);

  LogFn logfn = [this](int level, const std::string& msg) {
    switch (level) {
      case 0:
        m_log->debug(msg);
        break;
      case 1:
        m_log->info(msg);
        break;
      case 2:
        m_log->warn(msg);
        break;
      default:
        m_log->error(msg);
        break;
    }
  };
  SqlSet sql = cfg.sql;
  m_agg.reset();
  m_aggPending.clear();
  if (cfg.aggregates.empty()) {
    sql.aggregateInsert.clear(); // Not prepared
  }
  else {
    std::vector<AggregateSpec> specs;
    for (const auto& ac : cfg.aggregates) {
      AggregateSpec spec;
      spec.name     = ac.name;
      spec.periodNs = ac.periodNs;
      spec.accepts  = [ac](const EventRecord& rec) { return ac.accepts(rec); };
      specs.push_back(std::move(spec));
    }
    m_agg = std::make_unique<Aggregator>(std::move(specs), static_cast<int64_t>(cfg.aggregateDelay) * 1000000000LL);
  }
  m_writer = std::make_unique<Writer>(cfg.db, sql, cfg.createSchema, logfn);
  m_changed.reset();
  if (cfg.changedOnly.enable && cfg.saveEvents) {
    m_changed = std::make_unique<ChangeFilter>(cfg.changedOnly);
  }

  if (cfg.spoolEnable) {
    m_spool = std::make_unique<Spool>(cfg.spoolPath, cfg.spoolMaxBytes, cfg.spoolSegmentBytes,
                                      [this](uint64_t events, const std::string& file) {
                                        m_stats.dropped += events;
                                        m_log->error("Spool full ({} max): dropped the oldest {} events ({})",
                                                     megabytes(m_cfg.spoolMaxBytes), events, file);
                                      });
    m_spool->open();
    if (!m_spool->empty()) {
      // Events from before: new events go after them
      m_spooling = true;
      m_log->info("{} of events in the spool ({}) from before, they are saved first",
                  megabytes(m_spool->bytes()), cfg.spoolPath);
    }
  }

  m_stop = false;
  m_open = true;
  m_log->info("Started: {} database, batches of {}, queue {}, spool {}", dbTypeName(cfg.db.type), cfg.batchSize,
              cfg.queueSize, cfg.spoolEnable ? cfg.spoolPath : std::string("off"));
  for (const auto& ac : cfg.aggregates) {
    m_log->info("Aggregate '{}': statistics every {} s", ac.name, ac.periodNs / 1000000000LL);
  }
  if (!cfg.saveEvents) {
    m_log->info("Events are not saved, only the aggregates (aggregate.save-events is false)");
    if (cfg.changedOnly.enable) {
      m_log->warn("changed-only has no effect: events are not saved (aggregate.save-events is false)");
    }
  }
  else if (m_changed) {
    m_log->info("Measurements are saved only when the value changes (min-change {}, max-interval {} s)",
                cfg.changedOnly.minChange, cfg.changedOnly.maxInterval);
  }
  m_thread = std::thread(&DbDriver::worker, this);
}

void
DbDriver::close(void)
{
  if (!m_open) {
    return;
  }
  {
    std::lock_guard<std::mutex> lk(m_mutex);
    m_stop = true;
  }
  m_cv.notify_all();
  m_cvStop.notify_all();
  if (m_thread.joinable()) {
    m_thread.join();
  }
  m_open = false;
}

void
DbDriver::spoolOrDrop(QueuedEvent&& qe)
{
  try {
    m_spool->append(qe);
    m_stats.spooled++;
  }
  catch (const std::exception& e) {
    m_stats.dropped++;
    m_log->error("Event lost, spooling failed: {}", e.what());
  }
}

void
DbDriver::write(const vscpEvent* pev)
{
  if ((nullptr == pev) || !m_open) {
    return;
  }
  m_stats.received++;
  if (!m_cfg.accepts(pev)) {
    m_stats.filtered++;
    return;
  }
  QueuedEvent qe = QueuedEvent::fromEvent(pev, nowNs());

  std::lock_guard<std::mutex> lk(m_mutex);
  if (m_spooling) {
    spoolOrDrop(std::move(qe)); // After the events already spooled
    return;
  }
  if (m_queue.size() < m_cfg.queueSize) {
    m_queue.push_back(std::move(qe));
    if (m_queue.size() >= m_cfg.batchSize) {
      m_cv.notify_one();
    }
    else if (1 == m_queue.size()) {
      m_cv.notify_one();
    }
    return;
  }
  // The queue is full
  if (m_spool) {
    m_spooling = true;
    m_log->warn("Queue full ({} events): spooling to {} until the database catches up", m_cfg.queueSize,
                m_cfg.spoolPath);
    spoolOrDrop(std::move(qe));
  }
  else {
    m_queue.pop_front(); // Drop the oldest
    m_stats.dropped++;
    m_queue.push_back(std::move(qe));
  }
}

void
DbDriver::waitRead(uint32_t timeoutMs)
{
  std::unique_lock<std::mutex> lk(m_mutex);
  m_cvStop.wait_for(lk, milliseconds(timeoutMs), [this] { return m_stop.load(); });
}

size_t
DbDriver::queued(void)
{
  std::lock_guard<std::mutex> lk(m_mutex);
  return m_queue.size();
}

uint64_t
DbDriver::spoolBytes(void)
{
  std::lock_guard<std::mutex> lk(m_mutex);
  return m_spool ? m_spool->bytes() : 0;
}

bool
DbDriver::waitIdle(uint32_t timeoutMs)
{
  const auto end = steady_clock::now() + milliseconds(timeoutMs);
  while (steady_clock::now() < end) {
    {
      std::lock_guard<std::mutex> lk(m_mutex);
      if (m_queue.empty() && !m_busy && (!m_spool || m_spool->empty())) {
        return true;
      }
    }
    std::this_thread::sleep_for(milliseconds(10));
  }
  return false;
}

bool
DbDriver::connectWriter(void)
{
  try {
    m_writer->open();
    m_connected = true;
    m_log->info("Connected to {} ({})", dbTypeName(m_cfg.db.type), m_writer->version());
    return true;
  }
  catch (const std::exception& e) {
    m_log->warn("Cannot connect to the database: {}", e.what());
    m_writer->close();
    m_connected = false;
    return false;
  }
}

void
DbDriver::writeBatch(std::deque<EventRecord>& records)
{
  uint64_t written  = 0;
  uint64_t rejected = 0;
  try {
    m_writer->write(records, written, rejected);
  }
  catch (const DbError& e) {
    // Connection lost: what is left in records was not written
    m_log->warn("Database connection lost: {}", e.what());
    m_writer->close();
    m_connected = false;
  }
  m_stats.written += written;
  m_stats.rejected += rejected;
  if (m_cfg.debug && written) {
    m_log->debug("Saved {} events", written);
  }
}

// changed-only: write the records that are to be saved. As writeBatch(),
// removes the records that are done from the front of records (skipped
// ones count as done once the records before them are), so the caller
// puts back the same records as without changed-only. The last saved
// values only change for records that were written, so records that come
// again after a lost connection are decided again the same way.
void
DbDriver::writeChanged(std::deque<EventRecord>& records)
{
  const std::vector<bool> save = m_changed->decide(records);

  std::deque<EventRecord> toWrite;
  std::vector<size_t> index; // Position in records of each in toWrite
  for (size_t i = 0; i < records.size(); i++) {
    if (save[i]) {
      toWrite.push_back(records[i]);
      index.push_back(i);
    }
  }

  size_t done = records.size(); // Records (from the front) that are done
  if (!toWrite.empty()) {
    const size_t n = toWrite.size();
    writeBatch(toWrite);
    const size_t written = n - toWrite.size();
    for (size_t k = 0; k < written; k++) {
      m_changed->saved(records[index[k]]);
    }
    if (written < n) {
      done = index[written]; // The first one that was not written
    }
  }

  for (size_t i = 0; i < done; i++) {
    if (!save[i]) {
      m_stats.unchanged++;
    }
  }
  records.erase(records.begin(), records.begin() + static_cast<std::ptrdiff_t>(done));
}

void
DbDriver::processBatch(std::deque<EventRecord>& records)
{
  // What the aggregates need, as write() removes the records it is done
  // with: the measurements (without their data bytes), and the receive
  // time of each record
  std::vector<int64_t> receiveNs;
  std::vector<std::pair<size_t, EventRecord>> measurements;
  if (m_agg) {
    receiveNs.reserve(records.size());
    for (size_t i = 0; i < records.size(); i++) {
      const EventRecord& rec = records[i];
      receiveNs.push_back(rec.receiveNs);
      if (rec.value) {
        EventRecord m;
        m.timestampNs = rec.timestampNs;
        m.receiveNs   = rec.receiveNs;
        m.guid        = rec.guid;
        m.guidBytes   = rec.guidBytes;
        m.vscpClass   = rec.vscpClass;
        m.vscpType    = rec.vscpType;
        m.value       = rec.value;
        m.unit        = rec.unit;
        m.sensorIndex = rec.sensorIndex;
        m.zone        = rec.zone;
        m.subzone     = rec.subzone;
        measurements.emplace_back(i, std::move(m));
      }
    }
  }
  if (m_cfg.saveEvents) {
    if (m_changed) {
      writeChanged(records);
    }
    else {
      writeBatch(records);
    }
  }
  else {
    records.clear(); // Only the aggregates
  }
  if (m_agg) {
    // Only the records that are done: the rest are written again later
    const size_t done = receiveNs.size() - records.size();
    for (const auto& item : measurements) {
      if (item.first < done) {
        m_agg->add(item.second);
      }
    }
    for (size_t i = 0; i < done; i++) {
      m_agg->seen(receiveNs[i]);
    }
    m_stats.late = m_agg->late();
  }
}

void
DbDriver::handleAggregates(bool stopping)
{
  if (!m_agg) {
    return;
  }
  std::vector<AggregateRow> rows;
  if (stopping) {
    m_agg->collectAll(nowNs(), rows);
  }
  else {
    bool idle = false;
    {
      std::lock_guard<std::mutex> lk(m_mutex);
      idle = m_queue.empty() && !m_spooling;
    }
    m_agg->collect(nowNs(), idle, rows);
  }
  for (auto& row : rows) {
    m_aggPending.push_back(std::move(row));
  }
  if (m_aggPending.empty() || !m_writer->isOpen()) {
    return;
  }
  uint64_t written  = 0;
  uint64_t rejected = 0;
  try {
    m_writer->writeAggregates(m_aggPending, written, rejected);
  }
  catch (const DbError& e) {
    m_log->warn("Database connection lost: {}", e.what());
    m_writer->close();
    m_connected = false;
  }
  m_stats.aggregates += written;
  m_stats.rejected += rejected;
  if (m_cfg.debug && written) {
    m_log->debug("Saved {} aggregates", written);
  }
}

bool
DbDriver::replaySpool(void)
{
  std::vector<QueuedEvent> events;
  uint64_t id = 0;
  {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_spool || m_spool->empty()) {
      m_spooling = false;
      return false;
    }
    m_spool->readOldest(events, id);
  }
  if (id != m_replayId) {
    m_replayId   = id;
    m_replayDone = 0;
  }
  while (m_replayDone < events.size()) {
    if (m_stop && !m_connected) {
      return false;
    }
    const size_t end = std::min(events.size(), m_replayDone + m_cfg.batchSize);
    std::deque<EventRecord> records;
    for (size_t i = m_replayDone; i < end; i++) {
      records.push_back(makeRecord(events[i], m_cfg.timestamp));
    }
    const size_t count = records.size();
    processBatch(records);
    m_replayDone += count - records.size();
    if (!records.empty()) {
      return false; // Connection lost: go on from m_replayDone later
    }
  }
  std::lock_guard<std::mutex> lk(m_mutex);
  m_spool->remove(id);
  m_replayId   = 0;
  m_replayDone = 0;
  if (m_spool->empty()) {
    m_spooling = false; // New events go to memory again
    m_log->info("Spool replayed, back to normal");
  }
  return true;
}

void
DbDriver::logStats(bool final)
{
  size_t queued       = 0;
  uint64_t spoolBytes = 0;
  {
    std::lock_guard<std::mutex> lk(m_mutex);
    queued     = m_queue.size();
    spoolBytes = m_spool ? m_spool->bytes() : 0;
  }
  m_log->info("{}received {}, saved {}, filtered {}, rejected {}, spooled {}, lost {}, reconnects {}; "
              "queue {}, spool {}",
              final ? "Stopped: " : "", m_stats.received.load(), m_stats.written.load(), m_stats.filtered.load(),
              m_stats.rejected.load(), m_stats.spooled.load(), m_stats.dropped.load(), m_stats.reconnects.load(),
              queued, megabytes(spoolBytes));
  if (m_changed) {
    m_log->info("Changed only: {} unchanged measurements not saved; {} sensors", m_stats.unchanged.load(),
                m_changed->sensors());
  }
  if (m_agg) {
    m_log->info("Aggregates: saved {}, late measurements {}; {} periods open with {} values, {} waiting to be saved",
                m_stats.aggregates.load(), m_stats.late.load(), m_agg->open(), m_agg->values(),
                m_aggPending.size());
  }
}

void
DbDriver::worker(void)
{
  uint32_t delay     = m_cfg.reconnectDelay;
  auto lastFlush     = steady_clock::now();
  auto lastStats     = steady_clock::now();
  bool everConnected = false;

  while (!m_stop) {
    // Connect, with a growing delay between tries
    if (!m_writer->isOpen()) {
      if (connectWriter()) {
        if (everConnected) {
          m_stats.reconnects++;
        }
        everConnected = true;
        delay         = m_cfg.reconnectDelay;
      }
      else {
        std::unique_lock<std::mutex> lk(m_mutex);
        m_cv.wait_for(lk, seconds(delay), [this] { return m_stop.load(); });
        delay = std::min(delay * 2, m_cfg.reconnectDelayMax);
        continue;
      }
    }

    // A batch from memory: wait for a full batch, but not longer than max-delay-ms
    std::deque<QueuedEvent> batch;
    {
      std::unique_lock<std::mutex> lk(m_mutex);
      if (m_queue.empty() && !m_spooling) {
        m_cv.wait_for(lk, seconds(1), [this] { return m_stop || !m_queue.empty(); });
      }
      if (!m_queue.empty() && (m_queue.size() < m_cfg.batchSize) && !m_stop) {
        m_cv.wait_for(lk, milliseconds(m_cfg.batchDelayMs),
                      [this] { return m_stop || (m_queue.size() >= m_cfg.batchSize); });
      }
      const size_t n = std::min(m_queue.size(), m_cfg.batchSize);
      for (size_t i = 0; i < n; i++) {
        batch.push_back(std::move(m_queue.front()));
        m_queue.pop_front();
      }
      m_busy = !batch.empty();
    }

    if (!batch.empty()) {
      std::deque<EventRecord> records;
      for (const auto& qe : batch) {
        records.push_back(makeRecord(qe, m_cfg.timestamp));
      }
      processBatch(records);
      if (!records.empty()) {
        // Not written: back to the front of the queue (they are the oldest)
        std::lock_guard<std::mutex> lk(m_mutex);
        const size_t first = batch.size() - records.size();
        for (size_t i = batch.size(); i > first; i--) {
          m_queue.push_front(std::move(batch[i - 1]));
        }
      }
      m_busy = false;
    }
    else if (m_spooling) {
      m_busy = true;
      replaySpool();
      m_busy = false;
    }

    handleAggregates(false);

    const auto now = steady_clock::now();
    if (now - lastFlush >= seconds(1)) {
      std::lock_guard<std::mutex> lk(m_mutex);
      if (m_spool) {
        m_spool->flush();
      }
      lastFlush = now;
    }
    if (m_cfg.statsInterval && (now - lastStats >= seconds(m_cfg.statsInterval))) {
      logStats(false);
      lastStats = now;
    }
  }

  // Stopping: write what is in memory for a while, spool the rest. Not
  // connected yet (closed right after opening): one try to connect first.
  bool pending = false;
  {
    std::lock_guard<std::mutex> lk(m_mutex);
    pending = !m_queue.empty();
  }
  if (pending && !m_writer->isOpen()) {
    connectWriter();
  }
  const auto end = steady_clock::now() + CLOSE_WRITE_TIME;
  while (m_writer->isOpen() && (steady_clock::now() < end)) {
    std::deque<QueuedEvent> batch;
    {
      std::lock_guard<std::mutex> lk(m_mutex);
      const size_t n = std::min(m_queue.size(), m_cfg.batchSize);
      for (size_t i = 0; i < n; i++) {
        batch.push_back(std::move(m_queue.front()));
        m_queue.pop_front();
      }
    }
    if (batch.empty()) {
      break;
    }
    std::deque<EventRecord> records;
    for (const auto& qe : batch) {
      records.push_back(makeRecord(qe, m_cfg.timestamp));
    }
    processBatch(records);
    if (!records.empty()) {
      std::lock_guard<std::mutex> lk(m_mutex);
      const size_t first = batch.size() - records.size();
      for (size_t i = batch.size(); i > first; i--) {
        m_queue.push_front(std::move(batch[i - 1]));
      }
      break;
    }
  }
  // The periods collected so far, also those that have not ended
  if (m_agg) {
    handleAggregates(true);
    if (!m_aggPending.empty()) {
      m_log->warn("{} aggregates lost, the database could not be reached", m_aggPending.size());
      m_aggPending.clear();
    }
  }
  {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_queue.empty()) {
      if (m_spool) {
        try {
          m_spool->prepend(m_queue);
          m_stats.spooled += m_queue.size();
          m_log->info("{} events not saved yet are in the spool for the next start", m_queue.size());
        }
        catch (const std::exception& e) {
          m_stats.dropped += m_queue.size();
          m_log->error("{} events lost, spooling failed: {}", m_queue.size(), e.what());
        }
      }
      else {
        m_stats.dropped += m_queue.size();
        m_log->warn("{} events lost (no spool)", m_queue.size());
      }
      m_queue.clear();
    }
    if (m_spool) {
      m_spool->close();
    }
  }
  m_writer->close();
  m_connected = false;
  logStats(true);
  m_log->flush();
}

} // namespace vscpdb
