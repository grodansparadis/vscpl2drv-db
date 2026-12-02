// test_backends.cpp
//
// vscpl2drv-db against database servers. Each server is given as the JSON of
// a "database" configuration section in an environment variable; servers that
// are not given are skipped:
//
//   VSCPDB_TEST_POSTGRESQL  {"type":"postgresql","host":"localhost","port":5432,"name":"vscp",...}
//   VSCPDB_TEST_MARIADB     {"type":"mariadb","host":"127.0.0.1","port":3306,"name":"vscp",...}
//   VSCPDB_TEST_MSSQL       {"type":"mssql","connection-string":"DRIVER=...;SERVER=...;..."}
//   VSCPDB_TEST_SQLITE      {"type":"sqlite","path":"/tmp/x.sqlite3"} (also run without it)
//
// The tables vscp_aggregate, vscp_event and vscp_guid (and the views) are DROPPED first: use a
// database for tests only.
//

#include "testutil.h"

#include "config.h"
#include "driver.h"
#include "writer.h"

#include <chrono>
#include <cstdlib>
#include <thread>

using namespace vscpdb;
using testutil::check;
using namespace std::chrono;

namespace {

int64_t
count(Connection& conn, const std::string& sql, const EventRecord* rec = nullptr)
{
  SqlTemplate t(sql, conn.paramStyle());
  auto st = conn.prepare(t.sql());
  return st->queryInt64(rec ? t.params(*rec) : std::vector<ParamValue>{}).value_or(-1);
}

EventRecord
record(int64_t ts, uint8_t guidLsb, uint16_t cls, uint16_t type)
{
  EventRecord r;
  r.timestampNs = ts;
  r.receiveNs   = ts + 1;
  char guid[48];
  std::snprintf(guid, sizeof(guid), "FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:%02X", guidLsb);
  r.guid      = guid;
  r.vscpClass = cls;
  r.vscpType  = type;
  return r;
}

void
dropTables(Connection& conn, DbType type)
{
  const std::string prefix = (DbType::MSSQL == type) ? "dbo." : "";
  for (const std::string& stmt : { "DROP VIEW IF EXISTS " + prefix + "vscp_aggregate_view",
                                   "DROP TABLE IF EXISTS " + prefix + "vscp_aggregate",
                                   "DROP VIEW IF EXISTS " + prefix + "vscp_event_view",
                                   "DROP TABLE IF EXISTS " + prefix + "vscp_event",
                                   "DROP TABLE IF EXISTS " + prefix + "vscp_guid" }) {
    conn.exec(stmt);
  }
}

void
runBackend(const std::string& name, const std::string& sectionJson)
{
  std::printf("--- %s\n", name.c_str());
  DriverConfig cfg;
  try {
    cfg = parseConfig("{ \"database\": " + sectionJson + " }");
  }
  catch (const std::exception& e) {
    check(false, name + ": bad VSCPDB_TEST_ setting: " + e.what());
    return;
  }
  if (!dbTypeAvailable(cfg.db.type)) {
    std::printf("SKIP %s: not built with support for it\n", name.c_str());
    return;
  }
  const std::string n = name + ": ";
  LogFn log           = [&](int level, const std::string& msg) {
    if (level >= 2) {
      std::printf("  (%s log) %s\n", name.c_str(), msg.c_str());
    }
  };

  try {
    // A clean start
    {
      auto conn = connect(cfg.db);
      std::printf("  %s\n", conn->version().c_str());
      dropTables(*conn, cfg.db.type);
    }

    // Schema twice (must be repeatable), then records
    Writer w(cfg.db, cfg.sql, true, log);
    w.open();
    w.close();
    w.open();

    auto conn = connect(cfg.db);
    std::deque<EventRecord> batch;
    const int64_t T0 = 1796120430123456789LL; // ns, needs all 64 bits
    for (int i = 0; i < 1000; i++) {
      EventRecord r = record(T0 + i, static_cast<uint8_t>(i % 5), 10, 6);
      r.value       = 21.5 + i / 1000.0;
      r.unit        = 1;
      r.sensorIndex = i % 8;
      r.data        = { static_cast<uint8_t>(i), 0x00, 0xff };
      batch.push_back(r);
    }
    EventRecord raw = record(T0 + 5000, 9, 30, 3); // Not a measurement: NULLs and all byte values
    for (int b = 0; b < 256; b++) {
      raw.data.push_back(static_cast<uint8_t>(b));
    }
    batch.push_back(raw);
    uint64_t written = 0, rejected = 0;
    w.write(batch, written, rejected);
    check(batch.empty() && (1001 == written) && (0 == rejected),
          n + "1001 records written (" + std::to_string(written) + ", rejected " + std::to_string(rejected) + ")");
    check(1001 == count(*conn, "SELECT COUNT(*) FROM vscp_event"), n + "1001 rows");
    check(6 == count(*conn, "SELECT COUNT(*) FROM vscp_guid"), n + "6 GUIDs");
    check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_event WHERE timestamp_ns = :timestamp", &raw),
          n + "64-bit ns timestamp exact");
    check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_event WHERE data = :data", &raw),
          n + "256 byte values in data round trip");
    check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_event WHERE timestamp_ns = :timestamp AND value IS NULL "
                            "AND unit IS NULL AND sensorindex IS NULL",
                     &raw),
          n + "NULLs for an event that is not a measurement");
    EventRecord probe = record(T0 + 123, 0, 10, 6);
    probe.value       = 21.5 + 123 / 1000.0;
    check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_event WHERE timestamp_ns = :timestamp AND value = :value",
                     &probe),
          n + "double value exact");
    check(200 == count(*conn, "SELECT COUNT(*) FROM vscp_event e JOIN vscp_guid g ON g.id = e.guid_id "
                              "WHERE g.guid = :guid",
                       &probe),
          n + "Events link to their GUID");
    check(1001 == count(*conn, "SELECT COUNT(*) FROM vscp_event_view"), n + "The view");

    // A known GUID after a reconnect is found, not added again
    w.close();
    w.open();
    batch   = { record(T0 + 9000, 1, 10, 6) }; // Also: no data bytes
    written = rejected = 0;
    w.write(batch, written, rejected);
    check((1 == written) && (0 == rejected), n + "An event without data bytes");
    check(6 == count(*conn, "SELECT COUNT(*) FROM vscp_guid"), n + "No duplicate GUID after a reconnect");

    // Aggregate rows with the driver's aggregate-insert
    {
      SqlSet withAgg          = cfg.sql;
      withAgg.aggregateInsert = defaultSql(cfg.db.type).aggregateInsert;
      Writer aw(cfg.db, withAgg, false, log);
      aw.open();
      const int64_t P = 1796119200000000000LL; // 2026-12-01T10:00:00Z
      std::deque<AggregateRow> rows;
      for (int i = 0; i < 2; i++) {
        AggregateRow a;
        a.name          = "hour";
        a.periodStartNs = P;
        a.periodEndNs   = P + 3600000000000LL;
        a.guid          = (0 == i) ? record(0, 1, 10, 6).guid : record(0, 77, 10, 6).guid; // Known, and a new GUID
        a.vscpClass     = 10;
        a.vscpType      = 6;
        a.sensorIndex   = 2;
        a.unit          = 1;
        a.count         = 8;
        a.mean          = 5;
        a.median        = 4.5;
        a.stddev        = 2.138089935299395;
        a.sum           = 40;
        a.min           = 2;
        a.max           = 9;
        a.last          = 7.25;
        a.complete      = (0 == i);
        rows.push_back(a);
      }
      written = rejected = 0;
      aw.writeAggregates(rows, written, rejected);
      check(rows.empty() && (2 == written) && (0 == rejected), n + "2 aggregate rows written");
      check(2 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate"), n + "2 aggregate rows");
      check(7 == count(*conn, "SELECT COUNT(*) FROM vscp_guid"), n + "A new GUID from an aggregate");
      check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate WHERE period_start_ns = 1796119200000000000 AND "
                              "period_end_ns = 1796122800000000000 AND name = 'hour' AND value_count = 8 AND "
                              "value_mean = 5 AND value_median = 4.5 AND value_sum = 40 AND value_min = 2 AND "
                              "value_max = 9 AND value_last = 7.25 AND sensorindex = 2 AND unit = 1 AND zone IS NULL AND "
                              "subzone IS NULL AND complete = 1"),
            n + "aggregate values round trip");
      check(1 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate WHERE complete = 0"), n + "complete = 0");
      check(2 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate a JOIN vscp_guid g ON g.id = a.guid_id"),
            n + "aggregates link to their GUID");
      check(2 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate_view"), n + "the aggregate view");
      check(2 == count(*conn, "SELECT COUNT(*) FROM vscp_aggregate_view WHERE value_last = 7.25"),
            n + "the aggregate view has the last value");
      aw.close();
    }

    // Bad rows are rejected one by one, the rest saved: guid_id taken from
    // :obid (a GUID id that does not exist breaks the foreign key)
    const int64_t goodId = count(*conn, "SELECT MIN(id) FROM vscp_guid");
    SqlSet custom        = cfg.sql;
    custom.insert        = "INSERT INTO vscp_event (timestamp_ns, guid_id, vscp_class, vscp_type, value) "
                           "VALUES (:timestamp, :obid, :class, :type, :value)";
    if (DbType::MSSQL == cfg.db.type) {
      custom.insert = "INSERT INTO dbo.vscp_event (timestamp_ns, guid_id, vscp_class, vscp_type, value) "
                      "VALUES (:timestamp, :obid, :class, :type, :value)";
    }
    Writer bad(cfg.db, custom, false, log);
    bad.open();
    batch.clear();
    for (int i = 0; i < 10; i++) {
      EventRecord r = record(T0 + 20000 + i, 0, 10, 6);
      r.obid        = ((3 == i) || (7 == i)) ? 999999 : static_cast<uint32_t>(goodId);
      batch.push_back(r);
    }
    written = rejected = 0;
    bad.write(batch, written, rejected);
    check((8 == written) && (2 == rejected),
          n + "Bad rows rejected, the rest saved (" + std::to_string(written) + "/" + std::to_string(rejected) + ")");
    bad.close();
    w.close();

    // Own tables without a GUID table (the insert does not use :guid_id)
    {
      const bool mssql = (DbType::MSSQL == cfg.db.type);
      conn->exec(mssql ? "DROP TABLE IF EXISTS dbo.vscp_own" : "DROP TABLE IF EXISTS vscp_own");
      SqlSet own  = cfg.sql;
      own.schema  = mssql ? "CREATE TABLE dbo.vscp_own (t BIGINT NOT NULL, guid CHAR(47) NOT NULL, v FLOAT NULL)"
                          : "CREATE TABLE vscp_own (t BIGINT NOT NULL, guid CHAR(47) NOT NULL, v DOUBLE PRECISION NULL)";
      if (DbType::MariaDB == cfg.db.type) {
        own.schema = "CREATE TABLE vscp_own (t BIGINT NOT NULL, guid CHAR(47) NOT NULL, v DOUBLE NULL)";
      }
      own.insert = std::string("INSERT INTO ") + (mssql ? "dbo." : "") + "vscp_own (t, guid, v) VALUES (:timestamp, :guid, :value)";
      conn->exec(mssql ? "DROP TABLE IF EXISTS dbo.vscp_guid_unused" : "DROP TABLE IF EXISTS vscp_guid_unused");
      own.guidInsert = "INSERT INTO vscp_guid_unused (guid) VALUES (:guid)"; // Table does not exist: must not be used
      own.guidSelect = "SELECT id FROM vscp_guid_unused WHERE guid = :guid";
      Writer ow(cfg.db, own, true, log);
      ow.open();
      std::deque<EventRecord> b2;
      for (int i = 0; i < 5; i++) {
        EventRecord r = record(T0 + 30000 + i, 1, 10, 6);
        r.value       = i;
        b2.push_back(r);
      }
      written = rejected = 0;
      ow.write(b2, written, rejected);
      check((5 == written) && (5 == count(*conn, std::string("SELECT COUNT(*) FROM ") + (mssql ? "dbo." : "") + "vscp_own")),
            n + "Own table without a GUID table");
      ow.close();
    }

    // Throughput through the whole driver
    {
      dropTables(*conn, cfg.db.type);
      DriverConfig dc       = cfg;
      dc.logging.consoleLevel = "warning";
      dc.spoolEnable        = false;
      dc.batchSize          = 1000;
      dc.queueSize          = 100000;
      dc.statsInterval      = 0;
      DbDriver drv;
      drv.open(dc);
      const int N = 50000;
      std::vector<testutil::TestEvent> evs;
      for (int g = 0; g < 32; g++) {
        evs.emplace_back(10, 6, testutil::measurementFloat(static_cast<float>(g), 1, g & 7), static_cast<uint8_t>(g));
      }
      const auto start = steady_clock::now();
      for (int i = 0; i < N; i++) {
        auto& e = evs[i % 32];
        drv.write(e.at(static_cast<uint64_t>(T0) + i).get());
      }
      const bool idle  = drv.waitIdle(120000);
      const double sec = duration<double>(steady_clock::now() - start).count();
      drv.close();
      check(idle && (N == count(*conn, "SELECT COUNT(*) FROM vscp_event")),
            n + "All events through the driver (" + std::to_string(count(*conn, "SELECT COUNT(*) FROM vscp_event")) +
              ")");
      std::printf("  Throughput: %d events in %.2f s = %.0f events/s\n", N, sec, N / sec);
    }
  }
  catch (const std::exception& e) {
    check(false, n + "exception: " + e.what());
  }
}

} // namespace

int
main()
{
  bool any = false;
  struct {
    const char* name;
    const char* env;
  } servers[] = { { "PostgreSQL", "VSCPDB_TEST_POSTGRESQL" },
                  { "MariaDB/MySQL", "VSCPDB_TEST_MARIADB" },
                  { "MSSQL", "VSCPDB_TEST_MSSQL" },
                  { "SQLite", "VSCPDB_TEST_SQLITE" } };
  for (const auto& s : servers) {
    const char* json = std::getenv(s.env);
    if ((nullptr != json) && *json) {
      runBackend(s.name, json);
      any = true;
    }
    else {
      std::printf("SKIP %s: %s is not set\n", s.name, s.env);
    }
  }
  if (!any) {
    // At least SQLite, so the test always checks something
    testutil::TempDir dir("vscpdb-backends");
    runBackend("SQLite", "{\"type\":\"sqlite\",\"path\":\"" + dir.path("t.sqlite3") + "\"}");
  }
  return testutil::result("backends");
}
