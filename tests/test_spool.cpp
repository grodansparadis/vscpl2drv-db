// test_spool.cpp
//
// The disk spool of vscpl2drv-db: order, segments, prepend, the size limit,
// records cut off by a crash, and spool files left from a previous run.
//

#include "testutil.h"

#include "spool.h"

#include <filesystem>
#include <fstream>

using namespace vscpdb;
using testutil::check;

namespace {

QueuedEvent
event(uint32_t n, size_t dataSize = 8)
{
  QueuedEvent qe;
  qe.receiveNs = 1000000000LL * n;
  qe.head      = 0x0100;
  qe.obid      = n;
  qe.year      = 0xffff;
  qe.month     = 0xff;
  qe.timeBlock = 0x1122334455667788ULL + n;
  qe.vscpClass = 10;
  qe.vscpType  = static_cast<uint16_t>(n & 0xffff);
  for (int i = 0; i < 16; i++) {
    qe.guid[i] = static_cast<uint8_t>(i + n);
  }
  for (size_t i = 0; i < dataSize; i++) {
    qe.data.push_back(static_cast<uint8_t>(n + i));
  }
  return qe;
}

bool
same(const QueuedEvent& a, const QueuedEvent& b)
{
  return (a.receiveNs == b.receiveNs) && (a.head == b.head) && (a.obid == b.obid) && (a.year == b.year) &&
         (a.month == b.month) && (a.timeBlock == b.timeBlock) && (a.vscpClass == b.vscpClass) &&
         (a.vscpType == b.vscpType) && (a.guid == b.guid) && (a.data == b.data);
}

/// Everything in the spool, oldest first (segments removed)
std::vector<QueuedEvent>
drain(Spool& spool)
{
  std::vector<QueuedEvent> all, part;
  uint64_t id = 0;
  while (spool.readOldest(part, id)) {
    all.insert(all.end(), part.begin(), part.end());
    spool.remove(id);
  }
  return all;
}

} // namespace

int
main()
{
  check(0xcbf43926u == crc32(reinterpret_cast<const uint8_t*>("123456789"), 9), "CRC-32 check value");

  // Round trip and order, over several segments
  {
    testutil::TempDir dir("vscpdb-spool");
    Spool spool(dir.path("spool"), 1ULL << 30, 4096);
    spool.open();
    check(spool.empty(), "A new spool is empty");
    for (uint32_t n = 1; n <= 500; n++) {
      spool.append(event(n, n % 300));
    }
    spool.flush();
    check(spool.segments() > 5, "Segments of about 4 KB: " + std::to_string(spool.segments()));
    const auto all = drain(spool);
    bool ok = (500 == all.size());
    for (uint32_t n = 1; ok && (n <= 500); n++) {
      ok = same(all[n - 1], event(n, n % 300));
    }
    check(ok, "All events back, in order and unchanged (" + std::to_string(all.size()) + ")");
    check(spool.empty() && (0 == spool.bytes()), "Empty after reading everything");
  }

  // prepend: events written at close go before the spooled ones
  {
    testutil::TempDir dir("vscpdb-spool");
    Spool spool(dir.path(), 1ULL << 30, 1 << 20);
    spool.open();
    spool.append(event(10));
    spool.append(event(11));
    spool.prepend({ event(1), event(2) });
    const auto all = drain(spool);
    check((4 == all.size()) && same(all[0], event(1)) && same(all[1], event(2)) && same(all[2], event(10)),
          "Prepended events come first");
  }

  // Left from a previous run, and a record cut off by a crash
  {
    testutil::TempDir dir("vscpdb-spool");
    {
      Spool spool(dir.path(), 1ULL << 30, 1 << 20);
      spool.open();
      for (uint32_t n = 1; n <= 3; n++) {
        spool.append(event(n));
      }
      spool.close();
    }
    // Cut the last record in half
    std::string file;
    for (const auto& e : std::filesystem::directory_iterator(dir.path())) {
      file = e.path().string();
    }
    const auto size = std::filesystem::file_size(file);
    std::filesystem::resize_file(file, size - 10);

    Spool again(dir.path(), 1ULL << 30, 1 << 20);
    again.open();
    check(!again.empty() && (1 == again.segments()), "A spool from before is found");
    again.append(event(4)); // New events after the old ones
    const auto all = drain(again);
    check((3 == all.size()) && same(all[0], event(1)) && same(all[1], event(2)) && same(all[2], event(4)),
          "The cut record is skipped, the rest kept in order (" + std::to_string(all.size()) + ")");

    std::vector<QueuedEvent> evs;
    bool truncated = false;
    std::ofstream(dir.path("spool-00000000000000000001.vscpdb")) << "not a spool file";
    check(!Spool::readFile(dir.path("spool-00000000000000000001.vscpdb"), evs, truncated),
          "A file that is not a spool file is refused");
  }

  // The size limit drops the oldest segment and reports it
  {
    testutil::TempDir dir("vscpdb-spool");
    uint64_t droppedEvents = 0;
    Spool spool(dir.path(), 20000, 4096, [&](uint64_t n, const std::string&) { droppedEvents += n; });
    spool.open();
    for (uint32_t n = 1; n <= 1000; n++) {
      spool.append(event(n, 32));
    }
    check(spool.bytes() <= 20000 + 4096, "The spool stays near its maximum size: " + std::to_string(spool.bytes()));
    const auto all = drain(spool);
    check(droppedEvents > 0, "Dropped events are reported");
    check(all.size() + droppedEvents == 1000, "Kept + dropped = all (" + std::to_string(all.size()) + " + " +
                                                std::to_string(droppedEvents) + ")");
    check(!all.empty() && same(all.back(), event(1000, 32)), "The newest events are kept");
  }

  return testutil::result("spool");
}
