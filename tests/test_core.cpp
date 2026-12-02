// test_core.cpp
//
// vscpl2drv-db without a database: SQL placeholders and statement splitting,
// events to records (measurements, timestamps), the configuration and the
// event selection.
//

#include "testutil.h"
#include "aggregate.h"
#include "changed.h"

#include "config.h"
#include "record.h"
#include "sql.h"
#include "writer.h"

#ifdef _WIN32
#include <winsock2.h> // vscphelper.h uses Windows types (HANDLE)
#include <windows.h>
#endif
#include <vscphelper.h>

#include <stdexcept>

using namespace vscpdb;
using testutil::check;

namespace {

void
testTemplates()
{
  SqlTemplate t("INSERT INTO x (a, b, c) VALUES (:timestamp, :guid, :value)", ParamStyle::Question);
  check("INSERT INTO x (a, b, c) VALUES (?, ?, ?)" == t.sql(), "? placeholders: " + t.sql());
  check((3 == t.names().size()) && ("timestamp" == t.names()[0]) && ("value" == t.names()[2]), "Placeholder order");

  SqlTemplate pg("SELECT :guid, :guid, x::text, ':class', \":type\", 1 -- :obid\n /* :head */ , $$ :size $$",
                 ParamStyle::Dollar);
  check("SELECT $1, $2, x::text, ':class', \":type\", 1 -- :obid\n /* :head */ , $$ :size $$" == pg.sql(),
        "Quotes, comments, :: and $$ are left alone: " + pg.sql());
  check(2 == pg.names().size(), "A name used twice is two parameters");

  SqlTemplate upper("VALUES (:TimeStamp)", ParamStyle::Question);
  check((1 == upper.names().size()) && ("timestamp" == upper.names()[0]), "Names ignore case");

  bool threw = false;
  try {
    SqlTemplate bad("VALUES (:nosuchthing)", ParamStyle::Question);
  }
  catch (const std::invalid_argument&) {
    threw = true;
  }
  check(threw, "An unknown placeholder is an error");

  EventRecord rec;
  rec.timestampNs = 1764547200123456789LL;
  rec.guid        = "FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:01";
  rec.vscpClass   = 10;
  rec.vscpType    = 6;
  rec.value       = 21.5;
  rec.unit        = 1;
  rec.data        = { 0x0a, 0xff };
  rec.guidId      = 7;
  SqlTemplate all("VALUES (:timestamp, :guid_id, :class, :type, :value, :unit, :sensorindex, :data, :data_hex, :size)",
                  ParamStyle::Question);
  const auto p = all.params(rec);
  check(std::get<int64_t>(p[0]) == 1764547200123456789LL, "timestamp is 64-bit ns");
  check(std::get<int64_t>(p[1]) == 7, "guid_id");
  check((std::get<int64_t>(p[2]) == 10) && (std::get<int64_t>(p[3]) == 6), "class and type");
  check(std::get<double>(p[4]) == 21.5, "value");
  check(std::get<int64_t>(p[5]) == 1, "unit");
  check(std::holds_alternative<Null>(p[6]), "No sensor index is NULL");
  check((std::get<Blob>(p[7]) == Blob{ 0x0a, 0xff }), "data");
  check(std::get<std::string>(p[8]) == "0AFF", "data_hex");
  check(std::get<int64_t>(p[9]) == 2, "size");
}

void
testSplit()
{
  auto s = splitStatements("CREATE TABLE a (x TEXT DEFAULT ';');\n-- comment; here\nCREATE INDEX i ON a (x);\n\n");
  check((2 == s.size()) && (s[0] == "CREATE TABLE a (x TEXT DEFAULT ';')"), "Split at ; outside strings");

  s = splitStatements("IF 1=1\nCREATE TABLE a (x INT)\nGO\n  go  \nCREATE VIEW v AS SELECT 1;\nGO\n");
  check((2 == s.size()) && (0 == s[0].find("IF 1=1")) && (s[1] == "CREATE VIEW v AS SELECT 1"),
        "Split at GO lines (" + std::to_string(s.size()) + ")");

  s = splitStatements("CREATE FUNCTION f() RETURNS int AS $body$ BEGIN RETURN 1; END; $body$ LANGUAGE plpgsql;");
  check((1 == s.size()), "A $tag$ block is one statement");

  s = splitStatements("-- only a comment;\n/* and ; another */\n");
  check(s.empty(), "Comments alone are no statements");

  // The SQL that comes with the driver splits as intended
  check(9 == splitStatements(defaultSql(DbType::SQLite).schema).size(), "SQLite schema: 9 statements");
  check(9 == splitStatements(defaultSql(DbType::PostgreSQL).schema).size(), "PostgreSQL schema: 9 statements");
  check(5 == splitStatements(defaultSql(DbType::MariaDB).schema).size(), "MariaDB schema: 5 statements");
  check(9 == splitStatements(defaultSql(DbType::MSSQL).schema).size(), "MSSQL schema: 9 batches");
  for (const DbType t : { DbType::SQLite, DbType::PostgreSQL, DbType::MariaDB, DbType::MSSQL }) {
    const SqlSet sql = defaultSql(t);
    SqlTemplate ins(sql.insert, ParamStyle::Question);
    check(ins.uses("guid_id") && ins.uses("timestamp") && ins.uses("value") && ins.uses("data"),
          dbTypeName(t) + " insert uses the GUID id, time, value and data");
  }
}

void
testRecords()
{
  // CLASS1.MEASUREMENT temperature as a float: 21.5 degrees C, sensor 2
  testutil::TestEvent t(VSCP_CLASS1_MEASUREMENT, 6, testutil::measurementFloat(21.5f, 1, 2), 0x42);
  t.at(1764547200123456789ULL);
  QueuedEvent qe = QueuedEvent::fromEvent(t.get(), 1000);
  EventRecord r  = makeRecord(qe, TimestampSource::Event);
  check(r.timestampNs == 1764547200123456789LL, "UNIX_NS frame: the event's own ns time");
  check(r.value && testutil::approx(*r.value, 21.5), "Float measurement value");
  check(r.unit && (1 == *r.unit), "Unit");
  check(r.sensorIndex && (2 == *r.sensorIndex), "Sensor index");
  check(r.guid == "FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:42", "GUID text: " + r.guid);
  check(r.data == t.data, "Data kept for measurements too");
  check(1000 == makeRecord(qe, TimestampSource::Receive).timestampNs, "timestamp receive: the receive time");

  // CLASS2.MEASUREMENT_FLOAT (1060): double, zone and subzone
  testutil::TestEvent l2(VSCP_CLASS2_MEASUREMENT_FLOAT, 6, testutil::measurementDouble(-12.25, 3, 4, 5, 2));
  r = makeRecord(QueuedEvent::fromEvent(l2.get(), 5), TimestampSource::Event);
  check(r.value && testutil::approx(*r.value, -12.25), "Level II double value");
  check(r.unit && (2 == *r.unit) && r.sensorIndex && (3 == *r.sensorIndex), "Level II unit and index");
  check(r.zone && (4 == *r.zone) && r.subzone && (5 == *r.subzone), "Level II zone and subzone");

  // Not a measurement: no value, the raw data
  testutil::TestEvent raw(VSCP_CLASS1_INFORMATION, 3, { 0x01, 0x02, 0x03 });
  raw.ev.head = 3 << 5; // Priority 3
  r           = makeRecord(QueuedEvent::fromEvent(raw.get(), 77), TimestampSource::Event);
  check(!r.value && !r.unit && !r.sensorIndex, "No measurement values for other events");
  check((r.data == std::vector<uint8_t>{ 1, 2, 3 }) && (3 == r.priority), "Raw data and priority");
  check(77 == r.timestampNs, "No time in the event: the receive time");

  // Original frame: date and time to the second
  testutil::TestEvent old(VSCP_CLASS1_INFORMATION, 3, {});
  old.ev.year   = 2026;
  old.ev.month  = 12;
  old.ev.day    = 1;
  old.ev.hour   = 10;
  old.ev.minute = 20;
  old.ev.second = 30;
  old.ev.timestamp = 123456; // A free running counter, not used
  r = makeRecord(QueuedEvent::fromEvent(old.get(), 5), TimestampSource::Event);
  check(r.timestampNs == 1796120430LL * 1000000000LL, "Original frame date: " + std::to_string(r.timestampNs));

  // A view of a queued event is the same event
  const vscpEvent v = qe.view();
  check((v.vscp_class == VSCP_CLASS1_MEASUREMENT) && (v.sizeData == 5) && (v.pdata[0] == t.data[0]),
        "QueuedEvent::view");
}

void
testConfig()
{
  DriverConfig c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "/tmp/x.db" } })j");
  check((DbType::SQLite == c.db.type) && (500 == c.batchSize) && c.spoolEnable && c.createSchema,
        "Defaults");
  check(c.sql.insert == defaultSql(DbType::SQLite).insert, "The driver's SQL by default");

  c = parseConfig(R"j({
    // Comments are allowed
    "database": { "type": "postgres", "name": "vscp", "host": "db", "port": 5433 },
    "sql": { "insert": "INSERT INTO t (a) VALUES (:value)" },
    "include": ["10", "15:4"], "exclude": ["10:6"],
    "timestamp": "receive",
    "batch": { "size": 50, "max-delay-ms": 10 }, "queue": { "size": 60 },
    "spool": { "enable": false, "max-size-mb": 2 }
  })j", "/etc/vscp/db.json");
  check((DbType::PostgreSQL == c.db.type) && (5433 == c.db.port) && ("db" == c.db.host), "Database settings");
  check(c.sql.insert == "INSERT INTO t (a) VALUES (:value)", "insert can be replaced");
  check(c.sql.schema == defaultSql(DbType::PostgreSQL).schema, "The rest stays the driver's");
  check((TimestampSource::Receive == c.timestamp) && (50 == c.batchSize) && !c.spoolEnable, "Other settings");
  check(c.spoolMaxBytes == 2ULL * 1024 * 1024, "Spool size in MB");

  testutil::TestEvent m(10, 7, {}), m6(10, 6, {}), d4(15, 4, {}), d5(15, 5, {}), o(20, 1, {});
  check(c.accepts(m.get()) && !c.accepts(m6.get()), "include 10, exclude 10:6");
  check(c.accepts(d4.get()) && !c.accepts(d5.get()) && !c.accepts(o.get()), "include 15:4 only");

  // GUID filter: only GUIDs ending with 02
  c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "x" },
    "filter": { "in-filter": "0,0,0,00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:02",
                "in-mask":   "0,0,0,00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:FF" } })j");
  testutil::TestEvent g1(10, 6, {}, 1), g2(10, 6, {}, 2);
  check(!c.accepts(g1.get()) && c.accepts(g2.get()), "in-filter/in-mask on the GUID");

  // Tokens of vscp-class.h and vscp-type.h, any case
  c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "x" },
    "include": ["VSCP_CLASS1_MEASUREMENT", "vscp_class2_measurement_float:VSCP_TYPE_MEASUREMENT_TEMPERATURE"],
    "exclude": ["VSCP_CLASS1_MEASUREMENT:VSCP_TYPE_MEASUREMENT_TEMPERATURE"] })j");
  testutil::TestEvent f6(1060, 6, {}), f7(1060, 7, {});
  check(c.accepts(m.get()) && !c.accepts(m6.get()) && c.accepts(f6.get()) && !c.accepts(f7.get()),
        "include/exclude with tokens");
  check((10 == lookupToken("VSCP_CLASS1_MEASUREMENT", true)) && (6 == lookupToken("VSCP_TYPE_MEASUREMENT_TEMPERATURE", false)) &&
          (-1 == lookupToken("VSCP_TYPE_MEASUREMENT_TEMPERATURE", true)) && (512 == lookupToken("VSCP_CLASS2_LEVEL1_PROTOCOL", true)),
        "Token lookup");
  check("0,10,6,FF:00" == resolveFilterTokens("0,VSCP_CLASS1_MEASUREMENT, VSCP_TYPE_MEASUREMENT_TEMPERATURE,FF:00"),
        "Tokens in the filter string");
  c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "x" },
    "filter": { "in-filter": "0,VSCP_CLASS1_MEASUREMENT,VSCP_TYPE_MEASUREMENT_TEMPERATURE,00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00",
                "in-mask":   "0,0xffff,0xffff,00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00" } })j");
  check(c.accepts(m6.get()) && !c.accepts(m.get()) && !c.accepts(d4.get()), "in-filter with tokens");

  // Several GUIDs, * for any byte
  c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "x" },
    "include-guids": ["FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:01",
                      "ff:ff:ff:ff:ff:ff:ff:ff:00:00:00:00:00:00:00:03"],
    "exclude-guids": [] })j");
  testutil::TestEvent g3(10, 6, {}, 3), g4(10, 6, {}, 4);
  check(c.accepts(g1.get()) && !c.accepts(g2.get()) && c.accepts(g3.get()) && !c.accepts(g4.get()),
        "include-guids: several GUIDs");
  c = parseConfig(R"j({ "database": { "type": "sqlite", "path": "x" },
    "include-guids": ["FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:*"],
    "exclude-guids": ["FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:02", "*:*:*:*:*:*:*:*:*:*:*:*:*:*:*:04"] })j");
  testutil::TestEvent other(10, 6, {}, 1);
  other.ev.GUID[0] = 0x12;
  check(c.accepts(g1.get()) && !c.accepts(g2.get()) && c.accepts(g3.get()) && !c.accepts(g4.get()) &&
          !c.accepts(other.get()),
        "include-guids with *, exclude-guids");

  struct Bad {
    const char* json;
    const char* expect;
  } bad[] = { { "{}", "database" },
              { R"j({ "database": { "type": "oracle" } })j", "Unknown database type" },
              { R"j({ "database": { "type": "sqlite" } })j", "path" },
              { R"j({ "database": { "type": "mssql" } })j", "name" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "sql": { "insert": "VALUES (:bogus)" } })j",
                "Unknown placeholder" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include": ["ten"] })j", "not a class" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include": ["VSCP_CLASS1_MEASURMENT"] })j",
                "not a class token" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include": ["VSCP_TYPE_MEASUREMENT_TEMPERATURE"] })j",
                "it is a type token" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include": ["10:VSCP_CLASS1_DATA"] })j",
                "it is a class token" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "filter": { "in-filter": "0,VSCP_CLASS1_NOPE,0,00:00:00:00:00:00:00:00:00:00:00:00:00:00:00:00" } })j",
                "not a class token" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include-guids": ["FF:FF"] })j", "fewer than 16" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include-guids": ["FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:00:01"] })j",
                "more than 16" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "include-guids": ["FF:FF:FF:FF:FF:FF:FF:FF:00:00:00:00:00:00:00:XY"] })j",
                "not a GUID" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "exclude-guids": "FF" })j", "list of GUIDs" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "timestamp": "now" })j", "timestamp" },
              { R"j({ "database": { "type": "sqlite", "path": "x" }, "batch": { "size": 0 } })j", "batch.size" },
              { "{ not json", "not valid JSON" } };
  for (const auto& b : bad) {
    std::string msg;
    try {
      parseConfig(b.json);
    }
    catch (const std::exception& e) {
      msg = e.what();
    }
    check(msg.find(b.expect) != std::string::npos,
          std::string("Bad config gives a clear error (") + b.expect + "): '" + msg + "'");
  }

  check((parseClassType("10:6").vscpClass == 10) && (parseClassType("0x0a:*").vscpType == -1) &&
          (parseClassType("*").vscpClass == -1),
        "class:type patterns");
}

const int64_t SEC  = 1000000000LL;
const int64_t HOUR = 3600 * SEC;

EventRecord
measurement(int64_t t, double value, uint8_t guidLsb = 1, int sensor = 0, uint16_t cls = 10, uint16_t type = 6)
{
  EventRecord r;
  r.timestampNs = t;
  r.receiveNs   = t;
  r.guidBytes.fill(0xff);
  r.guidBytes[15] = guidLsb;
  r.guid          = guidToString(r.guidBytes);
  r.vscpClass     = cls;
  r.vscpType      = type;
  r.value         = value;
  r.unit          = 1;
  r.sensorIndex   = sensor;
  return r;
}

void
testAggregates()
{
  // Statistics
  {
    std::vector<double> v = { 2, 4, 4, 4, 5, 5, 7, 9 };
    AggregateRow row;
    computeStatistics(v, row);
    check(8 == row.count, "count");
    check(testutil::approx(5, row.mean), "mean");
    check(testutil::approx(4.5, row.median), "median of an even count: the mean of the two middle values");
    check(testutil::approx(std::sqrt(32.0 / 7.0), row.stddev), "sample standard deviation");
    check(testutil::approx(40, row.sum) && testutil::approx(2, row.min) && testutil::approx(9, row.max),
          "sum, min, max");
    std::vector<double> odd = { 3, -1, 2 };
    computeStatistics(odd, row);
    check(testutil::approx(2, row.median) && testutil::approx(-1, row.min), "median of an odd count");
    std::vector<double> one = { 7.25 };
    computeStatistics(one, row);
    check((1 == row.count) && testutil::approx(7.25, row.median) && (0 == row.stddev), "one value: stddev 0");
  }

  // Periods are aligned to multiples of their length since 1970 UTC
  check(0 == periodStart(HOUR - 1, HOUR), "period start");
  check(HOUR == periodStart(HOUR, HOUR), "period start at the boundary");
  check(-HOUR == periodStart(-1, HOUR), "period start before 1970");

  const int64_t P = 1796083200LL * SEC; // A whole hour (2026-12-01T00:00:00Z)
  {
    AggregateSpec spec;
    spec.name     = "hour";
    spec.periodNs = HOUR;
    Aggregator agg({ spec }, 10 * SEC);
    for (int i = 0; i < 4; i++) {
      agg.add(measurement(P + i * 60 * SEC, 10 + i, 1));     // 10, 11, 12, 13
      agg.add(measurement(P + i * 60 * SEC, 100 * (i + 1), 2)); // Another node
    }
    EventRecord info = measurement(P + 5 * SEC, 0, 3, 0, 30, 3);
    info.value.reset();
    agg.add(info); // Not a measurement: not aggregated
    check((2 == agg.open()) && (8 == agg.values()), "two sensors, eight values");

    std::vector<AggregateRow> rows;
    agg.collect(P + HOUR + 5 * SEC, false, rows);
    check(rows.empty(), "not done before end + delay");

    // An event received after end + delay: the hour is done
    agg.add(measurement(P + HOUR + 20 * SEC, 50, 1));
    agg.collect(P + HOUR + 20 * SEC, false, rows);
    check(2 == rows.size(), "the hour is done for both sensors");
    const AggregateRow* node1 = nullptr;
    for (const auto& r : rows) {
      if (r.guid.substr(45) == "01") {
        node1 = &r;
      }
    }
    check(node1 && testutil::approx(13, node1->last) && (P + 3 * 60 * SEC == node1->lastNs), "last value of the period");
    check(node1 && (4 == node1->count) && testutil::approx(11.5, node1->mean) && testutil::approx(11.5, node1->median) &&
            testutil::approx(46, node1->sum) && testutil::approx(10, node1->min) && testutil::approx(13, node1->max) &&
            node1->complete && (P == node1->periodStartNs) && (P + HOUR == node1->periodEndNs) &&
            (10 == node1->vscpClass) && (6 == node1->vscpType) && (0 == *node1->sensorIndex) && (1 == *node1->unit),
          "the row of a sensor");

    // A value for the hour that is done is late
    agg.add(measurement(P + 30 * SEC, 99, 1));
    check(1 == agg.late(), "late values are counted, not added");

    // Nothing waiting: the clock closes the next hour
    rows.clear();
    agg.collect(P + 2 * HOUR + 5 * SEC, true, rows);
    check(rows.empty(), "idle, but not after the delay yet");
    agg.collect(P + 2 * HOUR + 10 * SEC, true, rows);
    check((1 == rows.size()) && (1 == rows[0].count) && testutil::approx(50, rows[0].mean), "idle: closed by the clock");
    check((0 == agg.open()) && (0 == agg.values()), "nothing left");

    // At stop: the open periods, complete only if they have ended
    agg.add(measurement(P + 3 * HOUR, 1, 1));
    rows.clear();
    agg.collectAll(P + 3 * HOUR + 60 * SEC, rows);
    check((1 == rows.size()) && !rows[0].complete, "at stop: a period that has not ended is not complete");
  }

  // Last value: the latest time, not the last one received; equal times: the one added last
  {
    AggregateSpec spec;
    spec.name     = "hour";
    spec.periodNs = HOUR;
    Aggregator agg({ spec }, 0);
    agg.add(measurement(P + 30 * SEC, 7, 1));
    agg.add(measurement(P + 10 * SEC, 99, 1)); // Older, came later (from the spool)
    agg.add(measurement(P + 30 * SEC, 8, 1));  // Same time as the first
    std::vector<AggregateRow> rows;
    agg.collectAll(P + 2 * HOUR, rows);
    check((1 == rows.size()) && testutil::approx(8, rows[0].last) && (P + 30 * SEC == rows[0].lastNs) &&
            testutil::approx(99, rows[0].max),
          "last value is the one with the latest time");
  }

  // Two periods and a filter
  {
    AggregateSpec quarter;
    quarter.name     = "15m";
    quarter.periodNs = 15 * 60 * SEC;
    AggregateSpec day;
    day.name     = "day";
    day.periodNs = 24 * HOUR;
    day.accepts  = [](const EventRecord& r) { return 2 == r.guidBytes[15]; };
    Aggregator agg({ quarter, day }, 0);
    agg.add(measurement(P + 60 * SEC, 1, 1));
    agg.add(measurement(P + 20 * 60 * SEC, 2, 2));
    std::vector<AggregateRow> rows;
    agg.collectAll(P + 25 * HOUR, rows);
    int quarters = 0;
    int days     = 0;
    for (const auto& r : rows) {
      quarters += ("15m" == r.name) ? 1 : 0;
      days += ("day" == r.name) ? 1 : 0;
    }
    check((2 == quarters) && (1 == days), "each aggregate has its own periods and filter");
  }

  // Filters of the configuration
  {
    AggregateConfig ac;
    ac.include = { parseClassType("10") };
    ac.exclude = { parseClassType("10:7") };
    ac.includeGuids = { parseGuidPattern("FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:*") };
    ac.excludeGuids = { parseGuidPattern("FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:FF:09") };
    check(ac.accepts(measurement(P, 1, 1)), "aggregate include");
    check(!ac.accepts(measurement(P, 1, 1, 0, 10, 7)), "aggregate exclude");
    check(!ac.accepts(measurement(P, 1, 1, 0, 1040, 6)), "aggregate include: other class");
    check(!ac.accepts(measurement(P, 1, 9)), "aggregate exclude-guids");
  }

  // Periods
  check(15 * 60 * SEC == parsePeriodNs("15m"), "15m");
  check(HOUR == parsePeriodNs("1h") && HOUR == parsePeriodNs("3600") && HOUR == parsePeriodNs("3600s"), "1h");
  check(24 * HOUR == parsePeriodNs("1D"), "1d");
  for (const char* bad : { "0", "1w", "367d", "h", "-1h", "" }) {
    bool threw = false;
    try {
      parsePeriodNs(bad);
    }
    catch (const std::invalid_argument&) {
      threw = true;
    }
    check(threw, std::string("bad period '") + bad + "'");
  }

  // Configuration
  const std::string db = "\"database\": { \"type\": \"sqlite\", \"path\": \"x.db\" }";
  {
    DriverConfig cfg = parseConfig("{ " + db + " }");
    check(cfg.aggregates.empty() && cfg.saveEvents && cfg.sql.aggregateInsert.empty(),
          "no aggregates: aggregate-insert not used");
    cfg = parseConfig("{ " + db + ", \"aggregate\": { \"delay\": 5, \"save-events\": false, \"periods\": ["
                      "{ \"period\": \"1h\", \"include\": [\"10\"] }, { \"name\": \"daily\", \"period\": 86400 },"
                      "{ \"period\": \"1m\", \"enable\": false } ] } }");
    check((2 == cfg.aggregates.size()) && ("1h" == cfg.aggregates[0].name) && ("daily" == cfg.aggregates[1].name) &&
            (24 * HOUR == cfg.aggregates[1].periodNs) && (1 == cfg.aggregates[0].include.size()) &&
            (5 == cfg.aggregateDelay) && !cfg.saveEvents && !cfg.sql.aggregateInsert.empty(),
          "aggregate configuration");
  }
  struct Bad {
    std::string json;
    const char* expect;
  } bads[] = {
    { ", \"aggregate\": { \"periods\": [ { \"period\": \"1h\" }, { \"period\": \"1h\" } ] }", "Two aggregates" },
    { ", \"aggregate\": { \"periods\": [ { \"name\": \"x\" } ] }", "period is missing" },
    { ", \"aggregate\": { \"periods\": [ { \"period\": \"2w\" } ] }", "periods[0].period" },
    { ", \"aggregate\": { \"save-events\": false, \"periods\": [] }", "nothing would be saved" },
    { ", \"aggregate\": { }", "aggregate.periods is missing" },
    { ", \"aggregate\": { \"periods\": [ { \"period\": 60, \"include\": [\"BOGUS\"] } ] }", "periods[0].include" },
    { ", \"aggregate\": { \"periods\": [ { \"period\": 60 } ] }, \"sql\": { \"aggregate-insert\": \"INSERT INTO t VALUES (:value)\" }",
      ":value" },
  };
  for (const auto& b : bads) {
    std::string msg;
    try {
      parseConfig("{ " + db + b.json + " }");
    }
    catch (const std::exception& e) {
      msg = e.what();
    }
    check(msg.find(b.expect) != std::string::npos,
          std::string("Bad aggregate config gives a clear error (") + b.expect + "): '" + msg + "'");
  }

  // :last and :last_timestamp
  {
    SqlTemplate tpl("INSERT INTO a VALUES (:last, :last_timestamp)", ParamStyle::Question, SqlTemplate::aggregateNames());
    AggregateRow row;
    row.last   = 4.25;
    row.lastNs = P + 5;
    const auto p = tpl.params(row);
    check((2 == p.size()) && (std::get<double>(p[0]) == 4.25) && (std::get<int64_t>(p[1]) == P + 5),
          "aggregate placeholders :last and :last_timestamp");
  }

  // Aggregate placeholders
  {
    SqlTemplate tpl("INSERT INTO a VALUES (:name, :period, :period_start, :count, :median, :complete, :sensorindex)",
                    ParamStyle::Dollar, SqlTemplate::aggregateNames());
    AggregateRow row;
    row.name          = "hour";
    row.periodStartNs = P;
    row.periodEndNs   = P + HOUR;
    row.count         = 3;
    row.median        = 2.5;
    row.complete      = false;
    const auto p      = tpl.params(row);
    check(("INSERT INTO a VALUES ($1, $2, $3, $4, $5, $6, $7)" == tpl.sql()) && (7 == p.size()), "aggregate template");
    check((std::get<std::string>(p[0]) == "hour") && (std::get<int64_t>(p[1]) == 3600) &&
            (std::get<int64_t>(p[2]) == P) && (std::get<int64_t>(p[3]) == 3) && (std::get<double>(p[4]) == 2.5) &&
            (std::get<int64_t>(p[5]) == 0) && std::holds_alternative<Null>(p[6]),
          "aggregate parameters");
  }
}

void
testChangedOnly()
{
  const int64_t SEC = 1000000000LL;
  const int64_t T   = 1796083200LL * SEC;

  // Configuration
  const std::string db = "\"database\": { \"type\": \"sqlite\", \"path\": \"x.db\" }";
  check(!parseConfig("{ " + db + " }").changedOnly.enable, "changed-only is off by default");
  check(parseConfig("{ " + db + ", \"changed-only\": true }").changedOnly.enable, "changed-only: true");
  {
    DriverConfig cfg =
      parseConfig("{ " + db + ", \"changed-only\": { \"min-change\": 0.5, \"max-interval\": 900 } }");
    check(cfg.changedOnly.enable && (0.5 == cfg.changedOnly.minChange) && (900 == cfg.changedOnly.maxInterval),
          "changed-only object (enabled without 'enable')");
    cfg = parseConfig("{ " + db + ", \"changed-only\": { \"enable\": false, \"min-change\": 1 } }");
    check(!cfg.changedOnly.enable, "changed-only enable false");
  }
  for (const char* bad : { "\"changed-only\": 1", "\"changed-only\": { \"min-change\": -1 } }",
                           "\"changed-only\": { \"max-interval\": \"1h\" } }" }) {
    std::string msg;
    try {
      parseConfig("{ " + db + ", " + bad + " }");
    }
    catch (const std::exception& e) {
      msg = e.what();
    }
    check(!msg.empty(), std::string("bad changed-only config is refused: ") + bad);
  }

  auto rec = [&](int64_t t, double v, uint8_t guidLsb = 1, int sensor = 0) {
    return measurement(t, v, guidLsb, sensor);
  };

  // Any change
  {
    ChangedOnly co;
    co.enable = true;
    ChangeFilter f(co);
    std::deque<EventRecord> batch = { rec(T, 20), rec(T + SEC, 20), rec(T + 2 * SEC, 21), rec(T + 3 * SEC, 21),
                                      rec(T + 4 * SEC, 20), rec(T, 20, 2), rec(T, 20, 1, 1) };
    EventRecord info = rec(T, 0);
    info.value.reset(); // Not a measurement
    batch.push_back(info);
    batch.push_back(info);
    const auto save = f.decide(batch);
    const std::vector<bool> expect = { true, false, true, false, true, true, true, true, true };
    check(save == expect, "first value, changes, other node and sensor index saved; repeats not; others always");
    check(0 == f.sensors(), "decide() does not change the state");

    // Only what was written counts: the first record was written, the rest not
    f.saved(batch[0]);
    std::deque<EventRecord> again(batch.begin() + 1, batch.end());
    const auto save2 = f.decide(again);
    check(!save2[0] && save2[1] && !save2[2] && save2[3], "decided again the same way after a lost connection");
    check(1 == f.sensors(), "one sensor saved");
  }

  // min-change: compared with the last value saved, so a drift is saved once it adds up
  {
    ChangedOnly co;
    co.enable    = true;
    co.minChange = 0.5;
    ChangeFilter f(co);
    std::deque<EventRecord> batch = { rec(T, 20.0), rec(T + 1, 20.2), rec(T + 2, 20.4), rec(T + 3, 20.5),
                                      rec(T + 4, 20.1), rec(T + 5, 19.9) };
    const auto save = f.decide(batch);
    const std::vector<bool> expect = { true, false, false, true, false, true };
    check(save == expect, "min-change against the last value saved");
  }

  // max-interval: an unchanged value is saved when the last one saved is that old
  {
    ChangedOnly co;
    co.enable      = true;
    co.maxInterval = 60;
    ChangeFilter f(co);
    std::deque<EventRecord> batch = { rec(T, 5), rec(T + 30 * SEC, 5), rec(T + 59 * SEC, 5), rec(T + 60 * SEC, 5),
                                      rec(T + 100 * SEC, 5), rec(T + 120 * SEC, 5) };
    const auto save = f.decide(batch);
    const std::vector<bool> expect = { true, false, false, true, false, true };
    check(save == expect, "max-interval");
  }
}

} // namespace

int
main()
{
  testTemplates();
  testSplit();
  testRecords();
  testConfig();
  testAggregates();
  testChangedOnly();
  return testutil::result("core");
}
