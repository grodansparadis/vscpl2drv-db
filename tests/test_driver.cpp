// test_driver.cpp
//
// The vscpl2drv-db library through its driver API (VSCPOpen, VSCPWrite ...),
// as a VSCP daemon uses it, with an SQLite database: events and GUIDs saved,
// filters, restart, an unreachable database (spool and replay) and a high
// event rate.
//
// Usage: test_driver <path to libvscpl2drv-db>
//

#include "testutil.h"

#include <canal.h>

#include <sqlite3.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <thread>

#ifdef WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

using testutil::check;
using namespace std::chrono;

namespace {

typedef long (*OpenFn)(const char*, const char*);
typedef int (*CloseFn)(long);
typedef int (*WriteFn)(long, const vscpEvent*, unsigned long);
typedef int (*ReadFn)(long, vscpEvent*, unsigned long);
typedef unsigned long (*VersionFn)(void);

struct Api {
  OpenFn open      = nullptr;
  CloseFn close    = nullptr;
  WriteFn write    = nullptr;
  ReadFn read      = nullptr;
  VersionFn version = nullptr;
};

Api
load(const char* path)
{
  Api api;
#ifdef WIN32
  HMODULE h = LoadLibraryA(path);
  if (!h) {
    return api;
  }
  auto sym = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(h, name)); };
#else
  void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (!h) {
    std::fprintf(stderr, "dlopen: %s\n", dlerror());
    return api;
  }
  auto sym = [&](const char* name) { return dlsym(h, name); };
#endif
  api.open    = reinterpret_cast<OpenFn>(sym("VSCPOpen"));
  api.close   = reinterpret_cast<CloseFn>(sym("VSCPClose"));
  api.write   = reinterpret_cast<WriteFn>(sym("VSCPWrite"));
  api.read    = reinterpret_cast<ReadFn>(sym("VSCPRead"));
  api.version = reinterpret_cast<VersionFn>(sym("VSCPGetVersion"));
  return api;
}

/// One integer from a query (or -1)
int64_t
queryInt(const std::string& dbPath, const std::string& sql)
{
  sqlite3* db = nullptr;
  int64_t v   = -1;
  if (SQLITE_OK == sqlite3_open_v2(dbPath.c_str(), &db, SQLITE_OPEN_READONLY, nullptr)) {
    sqlite3_busy_timeout(db, 5000);
    sqlite3_stmt* st = nullptr;
    if ((SQLITE_OK == sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr)) && (SQLITE_ROW == sqlite3_step(st))) {
      v = sqlite3_column_int64(st, 0);
    }
    sqlite3_finalize(st);
  }
  sqlite3_close(db);
  return v;
}

double
queryDouble(const std::string& dbPath, const std::string& sql)
{
  sqlite3* db = nullptr;
  double v    = -1e300;
  if (SQLITE_OK == sqlite3_open_v2(dbPath.c_str(), &db, SQLITE_OPEN_READONLY, nullptr)) {
    sqlite3_stmt* st = nullptr;
    if ((SQLITE_OK == sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr)) && (SQLITE_ROW == sqlite3_step(st))) {
      v = sqlite3_column_double(st, 0);
    }
    sqlite3_finalize(st);
  }
  sqlite3_close(db);
  return v;
}

std::string
writeConfig(const testutil::TempDir& dir, const std::string& dbPath, const std::string& extra = "")
{
  const std::string path = dir.path("vscpl2drv-db.json");
  std::ofstream(path) << "{ \"logging\": { \"console-enable-log\": true, \"console-log-level\": \"warning\" },\n"
                      << "  \"database\": { \"type\": \"sqlite\", \"path\": \"" << dbPath << "\" },\n"
                      << "  \"spool\": { \"path\": \"" << dir.path("spool") << "\" },\n"
                      << "  \"reconnect\": { \"delay\": 1, \"delay-max\": 1 }" << extra << " }\n";
  return path;
}

bool
waitFor(const std::function<bool()>& cond, int ms)
{
  const auto end = steady_clock::now() + milliseconds(ms);
  while (steady_clock::now() < end) {
    if (cond()) {
      return true;
    }
    std::this_thread::sleep_for(milliseconds(20));
  }
  return cond();
}

const uint64_t T0 = 1796120430000000000ULL; // 2026-12-01 10:20:30 UTC

} // namespace

int
main(int argc, char** argv)
{
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <libvscpl2drv-db>\n", argv[0]);
    return 2;
  }
  Api api = load(argv[1]);
  if (!api.open || !api.close || !api.write || !api.read || !api.version) {
    std::fprintf(stderr, "The driver API is not complete in %s\n", argv[1]);
    return 1;
  }
  check((api.version() >> 24) >= 26, "VSCPGetVersion");

  testutil::TempDir dir("vscpdb-driver");
  const std::string db = dir.path("data/events.sqlite3");

  // ---- Events and GUIDs ----
  {
    const std::string cfg = writeConfig(dir, db, ", \"exclude\": [\"20:*\"]");
    long h                = api.open(cfg.c_str(), "FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:00");
    check(0 != h, "VSCPOpen");

    testutil::TestEvent temp(10, 6, testutil::measurementFloat(21.5f, 1, 2), 1);
    testutil::TestEvent temp2(10, 6, testutil::measurementFloat(22.0f, 1, 2), 1);
    testutil::TestEvent hum(1060, 35, testutil::measurementDouble(45.5, 1, 0, 0, 0), 2);
    testutil::TestEvent info(30, 3, { 0x00, 0x01, 0x02 }, 2);
    testutil::TestEvent excluded(20, 9, { 9 }, 3);
    temp.at(T0);
    temp2.at(T0 + 1000);
    hum.at(T0 + 2000);
    info.at(T0 + 3000);
    excluded.at(T0 + 4000);
    for (auto* e : { &temp, &temp2, &hum, &info, &excluded }) {
      check(CANAL_ERROR_SUCCESS == api.write(h, e->get(), 0), "VSCPWrite");
    }

    vscpEvent ev{};
    const auto t = steady_clock::now();
    check(CANAL_ERROR_TIMEOUT == api.read(h, &ev, 100), "VSCPRead: no events from this driver");
    check(steady_clock::now() - t >= milliseconds(90), "VSCPRead waits for its timeout");

    check(CANAL_ERROR_SUCCESS == api.close(h), "VSCPClose");

    check(4 == queryInt(db, "SELECT COUNT(*) FROM vscp_event"), "4 events saved (one excluded)");
    check(2 == queryInt(db, "SELECT COUNT(*) FROM vscp_guid"), "2 GUIDs in their own table");
    check(static_cast<int64_t>(T0) == queryInt(db, "SELECT MIN(timestamp_ns) FROM vscp_event"),
          "64-bit ns timestamp kept exactly");
    check(testutil::approx(21.5, queryDouble(db, "SELECT value FROM vscp_event WHERE timestamp_ns = " +
                                                 std::to_string(T0))),
          "Measurement value");
    check(1 == queryInt(db, "SELECT unit FROM vscp_event WHERE timestamp_ns = " + std::to_string(T0)), "Unit");
    check(2 == queryInt(db, "SELECT sensorindex FROM vscp_event WHERE timestamp_ns = " + std::to_string(T0)),
          "Sensor index");
    check(testutil::approx(45.5, queryDouble(db, "SELECT value FROM vscp_event WHERE vscp_class = 1060")),
          "Level II measurement value");
    check(1 == queryInt(db, "SELECT COUNT(*) FROM vscp_event WHERE vscp_class = 30 AND value IS NULL AND "
                            "hex(data) = '000102'"),
          "Other events: raw data, no value");
    check(2 == queryInt(db, "SELECT COUNT(*) FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id WHERE "
                            "g.guid = 'FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:01'"),
          "Events link to their GUID");
    check(4 == queryInt(db, "SELECT COUNT(*) FROM vscp_event_view WHERE time_utc LIKE '2026-12-01T10:20:30%'"),
          "The view gives readable UTC time");
  }

  // ---- Restart: the schema and GUIDs are reused ----
  {
    const std::string cfg = writeConfig(dir, db);
    long h                = api.open(cfg.c_str(), "");
    testutil::TestEvent temp(10, 6, testutil::measurementFloat(23.0f, 1, 2), 1);
    api.write(h, temp.at(T0 + 10000).get(), 0);
    api.close(h);
    check(5 == queryInt(db, "SELECT COUNT(*) FROM vscp_event"), "Saved after a restart");
    check(2 == queryInt(db, "SELECT COUNT(*) FROM vscp_guid"), "A known GUID is not added again");
  }

  // ---- The database cannot be opened: spool, then replay in order ----
  {
    testutil::TempDir dir2("vscpdb-driver-down");
    const std::string db2 = dir2.path("down.sqlite3");
    std::filesystem::create_directories(db2); // A folder where the file should be: cannot be opened
    const std::string cfg =
      writeConfig(dir2, db2, ", \"queue\": { \"size\": 20 }, \"batch\": { \"size\": 10, \"max-delay-ms\": 10 }");
    long h = api.open(cfg.c_str(), "");
    check(0 != h, "VSCPOpen works with the database down");
    for (int i = 0; i < 100; i++) {
      testutil::TestEvent e(10, 6, testutil::measurementFloat(static_cast<float>(i), 1, 0), 7);
      api.write(h, e.at(T0 + i).get(), 0);
    }
    api.close(h); // What is still in memory goes to the spool too
    bool spooled = false;
    for (const auto& f : std::filesystem::directory_iterator(dir2.path("spool"))) {
      spooled = spooled || (f.path().extension() == ".vscpdb");
    }
    check(spooled, "Events are spooled while the database is down");

    std::filesystem::remove(db2); // The database can be opened again
    h = api.open(cfg.c_str(), "");
    check(waitFor([&] { return 100 == queryInt(db2, "SELECT COUNT(*) FROM vscp_event"); }, 20000),
          "All 100 spooled events are saved when the database is back (" +
            std::to_string(queryInt(db2, "SELECT COUNT(*) FROM vscp_event")) + ")");
    check(0 == queryInt(db2, "SELECT COUNT(*) FROM vscp_event a JOIN vscp_event b ON b.id = a.id + 1 "
                             "WHERE b.timestamp_ns < a.timestamp_ns"),
          "In the order they came");
    api.close(h);
    bool left = false;
    for (const auto& f : std::filesystem::directory_iterator(dir2.path("spool"))) {
      left = left || (f.path().extension() == ".vscpdb");
    }
    check(!left, "The spool is empty afterwards");
  }

  // ---- Aggregates ----
  {
    // Closed at stop: a long delay keeps the hour of T0 open until then
    testutil::TempDir dirA("vscpdb-driver-agg");
    const std::string dbA = dirA.path("agg.sqlite3");
    const std::string cfg = writeConfig(dirA, dbA,
                                        ", \"aggregate\": { \"delay\": 86400, \"periods\": ["
                                        "{ \"name\": \"hour\", \"period\": \"1h\", \"include\": [\"10\"] } ] }");
    long h = api.open(cfg.c_str(), "");
    check(0 != h, "VSCPOpen with aggregates");
    const float values[] = { 2, 4, 4, 4, 5, 5, 7, 9 };
    int i                = 0;
    for (float v : values) {
      testutil::TestEvent e(10, 6, testutil::measurementFloat(v, 1, 0), 1);
      api.write(h, e.at(T0 + i++ * 1000000000ULL).get(), 0);
    }
    testutil::TestEvent other(10, 6, testutil::measurementFloat(30, 1, 0), 2); // Another node
    api.write(h, other.at(T0).get(), 0);
    testutil::TestEvent notIncluded(1060, 35, testutil::measurementDouble(1, 1, 0, 0, 0), 1);
    api.write(h, notIncluded.at(T0).get(), 0);
    api.close(h);

    check(10 == queryInt(dbA, "SELECT COUNT(*) FROM vscp_event"), "events are saved as well");
    check(2 == queryInt(dbA, "SELECT COUNT(*) FROM vscp_aggregate"), "one row per sensor (class 1060 not included)");
    const std::string node1 = "FROM vscp_aggregate a JOIN vscp_guid g ON g.id = a.guid_id WHERE "
                              "g.guid = 'FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:01'";
    check(8 == queryInt(dbA, "SELECT value_count " + node1), "aggregate count");
    check(testutil::approx(5, queryDouble(dbA, "SELECT value_mean " + node1)), "aggregate mean");
    check(testutil::approx(4.5, queryDouble(dbA, "SELECT value_median " + node1)), "aggregate median");
    check(testutil::approx(std::sqrt(32.0 / 7.0), queryDouble(dbA, "SELECT value_stddev " + node1)), "aggregate stddev");
    check(testutil::approx(40, queryDouble(dbA, "SELECT value_sum " + node1)), "aggregate sum");
    check(testutil::approx(2, queryDouble(dbA, "SELECT value_min " + node1)), "aggregate min");
    check(testutil::approx(9, queryDouble(dbA, "SELECT value_max " + node1)), "aggregate max");
    check(testutil::approx(9, queryDouble(dbA, "SELECT value_last " + node1)), "aggregate last value");
    check(testutil::approx(9, queryDouble(dbA, "SELECT value_last FROM vscp_aggregate_view WHERE guid LIKE '%:01'")),
          "the view has the last value");
    check(1 == queryInt(dbA, "SELECT complete " + node1), "a period that has ended is complete");
    const int64_t hourStart = (static_cast<int64_t>(T0) / 3600000000000LL) * 3600000000000LL;
    check(hourStart == queryInt(dbA, "SELECT period_start_ns " + node1), "the period starts on the hour");
    check(hourStart + 3600000000000LL == queryInt(dbA, "SELECT period_end_ns " + node1), "and is one hour");
    check((10 == queryInt(dbA, "SELECT vscp_class " + node1)) && (6 == queryInt(dbA, "SELECT vscp_type " + node1)) &&
            (1 == queryInt(dbA, "SELECT unit " + node1)) && (0 == queryInt(dbA, "SELECT sensorindex " + node1)),
          "class, type, unit and sensor index");
    check(1 == queryInt(dbA, "SELECT COUNT(*) FROM vscp_aggregate_view WHERE name = 'hour' AND "
                             "period_start_utc = '2026-12-01T10:00:00' AND guid LIKE '%:01'"),
          "the view gives readable UTC times");
  }
  {
    // Closed while running: periods of one second, written a second after they end
    testutil::TempDir dirB("vscpdb-driver-agg-run");
    const std::string dbB = dirB.path("agg.sqlite3");
    const std::string cfg = writeConfig(dirB, dbB,
                                        ", \"timestamp\": \"receive\", \"aggregate\": { \"delay\": 1, "
                                        "\"periods\": [ { \"period\": 1 } ] }");
    long h = api.open(cfg.c_str(), "");
    int n  = 0;
    for (; n < 25; n++) {
      testutil::TestEvent e(10, 6, testutil::measurementFloat(static_cast<float>(n), 1, 0), 1);
      api.write(h, e.get(), 0);
      std::this_thread::sleep_for(milliseconds(100));
    }
    const bool written = waitFor([&] { return queryInt(dbB, "SELECT COUNT(*) FROM vscp_aggregate WHERE complete = 1") >= 2; },
                                 10000);
    check(written, "periods are written when they are done, while the driver runs");
    api.close(h);
    check(n == queryInt(dbB, "SELECT SUM(value_count) FROM vscp_aggregate"), "every value in one period, none late");
    check(0 == queryInt(dbB, "SELECT COUNT(*) FROM (SELECT period_start_ns FROM vscp_aggregate GROUP BY "
                             "period_start_ns HAVING COUNT(*) > 1)"),
          "one row per period");
  }
  {
    // Only the aggregates
    testutil::TempDir dirC("vscpdb-driver-agg-only");
    const std::string dbC = dirC.path("agg.sqlite3");
    const std::string cfg = writeConfig(dirC, dbC,
                                        ", \"aggregate\": { \"save-events\": false, \"delay\": 86400, "
                                        "\"periods\": [ { \"period\": \"1d\" } ] }");
    long h = api.open(cfg.c_str(), "");
    for (int i = 0; i < 100; i++) {
      testutil::TestEvent e(10, 6, testutil::measurementFloat(static_cast<float>(i), 1, 0), 1);
      api.write(h, e.at(T0 + i).get(), 0);
    }
    api.close(h);
    check(0 == queryInt(dbC, "SELECT COUNT(*) FROM vscp_event"), "save-events false: no events");
    check(100 == queryInt(dbC, "SELECT value_count FROM vscp_aggregate"), "save-events false: the aggregate");
    check(testutil::approx(49.5, queryDouble(dbC, "SELECT value_median FROM vscp_aggregate")), "median of 0..99");
  }

  // ---- changed-only ----
  {
    testutil::TempDir dirD("vscpdb-driver-changed");
    const std::string dbD = dirD.path("changed.sqlite3");
    const std::string cfg = writeConfig(dirD, dbD,
                                        ", \"changed-only\": { \"max-interval\": 60 }, \"aggregate\": { \"delay\": 86400, "
                                        "\"periods\": [ { \"period\": \"1h\" } ] }");
    long h = api.open(cfg.c_str(), "");
    check(0 != h, "VSCPOpen with changed-only");
    // Node 1: 20 20 20 21 21 20, then 20 again 60 s after the last one saved
    const float values[] = { 20, 20, 20, 21, 21, 20 };
    int i                = 0;
    for (float v : values) {
      testutil::TestEvent e(10, 6, testutil::measurementFloat(v, 1, 0), 1);
      api.write(h, e.at(T0 + i++ * 1000000000ULL).get(), 0);
    }
    testutil::TestEvent late(10, 6, testutil::measurementFloat(20, 1, 0), 1);
    api.write(h, late.at(T0 + 65 * 1000000000ULL).get(), 0); // 60 s after the 20 at T0 + 5 s
    testutil::TestEvent other(10, 6, testutil::measurementFloat(20, 1, 0), 2); // Another node: its first value
    api.write(h, other.at(T0).get(), 0);
    testutil::TestEvent on(20, 3, { 0, 1, 2 }, 1); // Not a measurement: always saved
    api.write(h, on.at(T0).get(), 0);
    api.write(h, on.at(T0 + 1).get(), 0);
    api.close(h);

    const std::string node1 = "FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id WHERE e.vscp_class = 10 AND "
                              "g.guid LIKE '%:01'";
    check(4 == queryInt(dbD, "SELECT COUNT(*) " + node1),
          "changed-only: 20, 21, 20 and the 20 after max-interval (" + std::to_string(queryInt(dbD, "SELECT COUNT(*) " + node1)) + ")");
    check(1 == queryInt(dbD, "SELECT COUNT(*) FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id WHERE "
                             "e.vscp_class = 10 AND g.guid LIKE '%:02'"),
          "changed-only: the first value of another node");
    check(2 == queryInt(dbD, "SELECT COUNT(*) FROM vscp_event WHERE vscp_class = 20"), "changed-only: other events always");
    check(7 == queryInt(dbD, "SELECT value_count FROM vscp_aggregate a JOIN vscp_guid g ON g.id = a.guid_id WHERE "
                             "g.guid LIKE '%:01'"),
          "aggregates have every value, also those not saved");
  }

  // ---- A high event rate ----
  {
    testutil::TempDir dir3("vscpdb-driver-rate");
    const std::string db3 = dir3.path("rate.sqlite3");
    const std::string cfg = writeConfig(dir3, db3, ", \"batch\": { \"size\": 2000 }, \"queue\": { \"size\": 50000 }");
    long h                = api.open(cfg.c_str(), "");
    const int N           = 200000;
    std::vector<testutil::TestEvent> evs;
    evs.reserve(64);
    for (int g = 0; g < 64; g++) {
      evs.emplace_back(10, 6, testutil::measurementFloat(static_cast<float>(g), 1, g & 7), static_cast<uint8_t>(g));
    }
    const auto start = steady_clock::now();
    for (int i = 0; i < N; i++) {
      auto& e = evs[i % 64];
      api.write(h, e.at(T0 + i).get(), 0);
    }
    const double writeSec = duration<double>(steady_clock::now() - start).count();
    const bool done       = waitFor([&] { return N == queryInt(db3, "SELECT COUNT(*) FROM vscp_event"); }, 120000);
    const double totalSec = duration<double>(steady_clock::now() - start).count();
    api.close(h);
    check(done, "All " + std::to_string(N) + " events saved (" +
                  std::to_string(queryInt(db3, "SELECT COUNT(*) FROM vscp_event")) + ")");
    check(64 == queryInt(db3, "SELECT COUNT(*) FROM vscp_guid"), "64 GUIDs");
    std::printf("High rate: %d events given in %.2f s (%.0f/s to the driver), saved in %.2f s (%.0f/s)\n", N,
                writeSec, N / writeSec, totalSec, N / totalSec);
  }

  return testutil::result("driver");
}
