// spool.cpp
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

#include "spool.h"

#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace fs = std::filesystem;

namespace vscpdb {

namespace {

const char MAGIC[8]          = { 'V', 'S', 'C', 'P', 'D', 'B', 'S', '1' };
const size_t FIXED_PAYLOAD   = 8 + 2 + 4 + 2 + 1 + 8 + 2 + 2 + 16 + 2; // Without the data
const size_t MAX_PAYLOAD     = FIXED_PAYLOAD + VSCP_MAX_DATA;
const char* const PREFIX     = "spool-";
const char* const EXTENSION  = ".vscpdb";

template<typename T>
void
put(std::vector<uint8_t>& out, T value)
{
  for (size_t i = 0; i < sizeof(T); i++) {
    out.push_back(static_cast<uint8_t>((static_cast<uint64_t>(value) >> (8 * i)) & 0xff));
  }
}

template<typename T>
T
get(const uint8_t*& p)
{
  uint64_t v = 0;
  for (size_t i = 0; i < sizeof(T); i++) {
    v |= static_cast<uint64_t>(p[i]) << (8 * i);
  }
  p += sizeof(T);
  return static_cast<T>(v);
}

uint32_t
get32(const uint8_t* p)
{
  return get<uint32_t>(p);
}

} // namespace

uint32_t
crc32(const uint8_t* data, size_t size)
{
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) {
        c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
      }
      table[i] = c;
    }
    init = true;
  }
  uint32_t crc = 0xffffffffu;
  for (size_t i = 0; i < size; i++) {
    crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
  }
  return ~crc;
}

std::vector<uint8_t>
Spool::encode(const QueuedEvent& ev)
{
  std::vector<uint8_t> payload;
  payload.reserve(FIXED_PAYLOAD + ev.data.size());
  put<int64_t>(payload, ev.receiveNs);
  put<uint16_t>(payload, ev.head);
  put<uint32_t>(payload, ev.obid);
  put<uint16_t>(payload, ev.year);
  put<uint8_t>(payload, ev.month);
  put<uint64_t>(payload, ev.timeBlock);
  put<uint16_t>(payload, ev.vscpClass);
  put<uint16_t>(payload, ev.vscpType);
  payload.insert(payload.end(), ev.guid.begin(), ev.guid.end());
  const uint16_t size = static_cast<uint16_t>(std::min<size_t>(ev.data.size(), VSCP_MAX_DATA));
  put<uint16_t>(payload, size);
  payload.insert(payload.end(), ev.data.begin(), ev.data.begin() + size);

  std::vector<uint8_t> out;
  out.reserve(8 + payload.size());
  put<uint32_t>(out, static_cast<uint32_t>(payload.size()));
  put<uint32_t>(out, crc32(payload.data(), payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

bool
Spool::readFile(const std::string& path, std::vector<QueuedEvent>& events, bool& truncated)
{
  truncated = false;
  FILE* f   = std::fopen(path.c_str(), "rb");
  if (nullptr == f) {
    return false;
  }
  char magic[8];
  if ((1 != std::fread(magic, sizeof(magic), 1, f)) || (0 != std::memcmp(magic, MAGIC, sizeof(MAGIC)))) {
    std::fclose(f);
    return false;
  }
  std::vector<uint8_t> payload(MAX_PAYLOAD);
  for (;;) {
    uint8_t hdr[8];
    const size_t got = std::fread(hdr, 1, sizeof(hdr), f);
    if (0 == got) {
      break; // End of file
    }
    if (sizeof(hdr) != got) {
      truncated = true;
      break;
    }
    const uint32_t len = get32(hdr);
    const uint32_t crc = get32(hdr + 4);
    if ((len < FIXED_PAYLOAD) || (len > MAX_PAYLOAD) || (1 != std::fread(payload.data(), len, 1, f)) ||
        (crc32(payload.data(), len) != crc)) {
      truncated = true; // Cut off by a crash: what follows cannot be trusted
      break;
    }
    const uint8_t* p = payload.data();
    QueuedEvent ev;
    ev.receiveNs = get<int64_t>(p);
    ev.head      = get<uint16_t>(p);
    ev.obid      = get<uint32_t>(p);
    ev.year      = get<uint16_t>(p);
    ev.month     = get<uint8_t>(p);
    ev.timeBlock = get<uint64_t>(p);
    ev.vscpClass = get<uint16_t>(p);
    ev.vscpType  = get<uint16_t>(p);
    std::memcpy(ev.guid.data(), p, 16);
    p += 16;
    const uint16_t size = get<uint16_t>(p);
    if (FIXED_PAYLOAD + size != len) {
      truncated = true;
      break;
    }
    ev.data.assign(p, p + size);
    events.push_back(std::move(ev));
  }
  std::fclose(f);
  return true;
}

Spool::Spool(std::string folder, uint64_t maxBytes, uint64_t segmentBytes, DropFn onDrop)
  : m_folder(std::move(folder))
  , m_maxBytes(maxBytes)
  , m_segmentBytes(std::max<uint64_t>(segmentBytes, 4096))
  , m_onDrop(std::move(onDrop))
{
}

Spool::~Spool()
{
  close();
}

std::string
Spool::pathOf(uint64_t id) const
{
  char name[64];
  std::snprintf(name, sizeof(name), "%s%020llu%s", PREFIX, static_cast<unsigned long long>(id), EXTENSION);
  return (fs::path(m_folder) / name).string();
}

void
Spool::open(void)
{
  close();
  m_segments.clear();
  m_bytes = 0;
  std::error_code ec;
  fs::create_directories(m_folder, ec);
  if (!fs::is_directory(m_folder)) {
    throw std::runtime_error("Spool folder " + m_folder + " cannot be created: " + ec.message());
  }
  const std::string prefix(PREFIX);
  const std::string extension(EXTENSION);
  for (const auto& entry : fs::directory_iterator(m_folder)) {
    if (!entry.is_regular_file()) {
      continue;
    }
    const std::string name = entry.path().filename().string();
    if ((name.size() <= prefix.size() + extension.size()) || (0 != name.compare(0, prefix.size(), prefix)) ||
        (0 != name.compare(name.size() - extension.size(), extension.size(), extension))) {
      continue;
    }
    const std::string digits = name.substr(prefix.size(), name.size() - prefix.size() - extension.size());
    if (digits.find_first_not_of("0123456789") != std::string::npos) {
      continue;
    }
    const uint64_t id    = std::stoull(digits);
    const uint64_t bytes = entry.file_size();
    m_segments[id]       = bytes;
    m_bytes += bytes;
    m_nextId = std::max(m_nextId, id + 1);
  }
}

void
Spool::close(void)
{
  if (nullptr != m_write) {
    std::fclose(m_write);
    m_write   = nullptr;
    m_writeId = 0;
  }
}

void
Spool::openWriteSegment(void)
{
  const uint64_t id = m_nextId++;
  m_write           = std::fopen(pathOf(id).c_str(), "wb");
  if (nullptr == m_write) {
    throw std::runtime_error("Unable to create spool file " + pathOf(id));
  }
  std::fwrite(MAGIC, sizeof(MAGIC), 1, m_write);
  m_writeId       = id;
  m_segments[id]  = sizeof(MAGIC);
  m_bytes += sizeof(MAGIC);
}

void
Spool::append(const QueuedEvent& ev)
{
  if (nullptr == m_write) {
    openWriteSegment();
  }
  const auto rec = encode(ev);
  if (1 != std::fwrite(rec.data(), rec.size(), 1, m_write)) {
    throw std::runtime_error("Unable to write to spool file " + pathOf(m_writeId) + " (disk full?)");
  }
  m_segments[m_writeId] += rec.size();
  m_bytes += rec.size();
  if (m_segments[m_writeId] >= m_segmentBytes) {
    close(); // The next event starts a new segment
  }
  while ((m_bytes > m_maxBytes) && (m_segments.size() > 1)) {
    dropOldest();
  }
}

void
Spool::prepend(const std::deque<QueuedEvent>& events)
{
  if (events.empty()) {
    return;
  }
  // Below every id in use (ids of prepended segments count down)
  uint64_t id = m_segments.empty() ? (m_nextId++) : (m_segments.begin()->first - 1);
  FILE* f     = std::fopen(pathOf(id).c_str(), "wb");
  if (nullptr == f) {
    throw std::runtime_error("Unable to create spool file " + pathOf(id));
  }
  uint64_t bytes = std::fwrite(MAGIC, sizeof(MAGIC), 1, f) * sizeof(MAGIC);
  for (const auto& ev : events) {
    const auto rec = encode(ev);
    bytes += std::fwrite(rec.data(), 1, rec.size(), f);
  }
  const bool ok = (0 == std::fflush(f));
  std::fclose(f);
  if (!ok) {
    throw std::runtime_error("Unable to write spool file " + pathOf(id) + " (disk full?)");
  }
  m_segments[id] = bytes;
  m_bytes += bytes;
}

void
Spool::flush(void)
{
  if (nullptr != m_write) {
    std::fflush(m_write);
  }
}

bool
Spool::readOldest(std::vector<QueuedEvent>& events, uint64_t& id)
{
  events.clear();
  if (m_segments.empty()) {
    return false;
  }
  id = m_segments.begin()->first;
  if ((nullptr != m_write) && (id == m_writeId)) {
    close(); // Read the segment being written: later events start a new one
  }
  bool truncated = false;
  readFile(pathOf(id), events, truncated);
  return true;
}

void
Spool::remove(uint64_t id)
{
  const auto it = m_segments.find(id);
  if (it == m_segments.end()) {
    return;
  }
  if ((nullptr != m_write) && (id == m_writeId)) {
    close();
  }
  std::error_code ec;
  fs::remove(pathOf(id), ec);
  m_bytes -= std::min(m_bytes, it->second);
  m_segments.erase(it);
}

void
Spool::dropOldest(void)
{
  if (m_segments.empty()) {
    return;
  }
  const uint64_t id = m_segments.begin()->first;
  if ((nullptr != m_write) && (id == m_writeId)) {
    close();
  }
  std::vector<QueuedEvent> events;
  bool truncated = false;
  readFile(pathOf(id), events, truncated);
  const std::string path = pathOf(id);
  remove(id);
  if (m_onDrop) {
    m_onDrop(events.size(), path);
  }
}

} // namespace vscpdb
