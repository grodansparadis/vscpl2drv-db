// test_core.cpp
//
// vscpl2drv-db without a database: SQL placeholders and statement splitting,
// events to records (measurements, timestamps), the configuration and the
// event selection.
//

#include "testutil.h"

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
  check(5 == splitStatements(defaultSql(DbType::SQLite).schema).size(), "SQLite schema: 5 statements");
  check(5 == splitStatements(defaultSql(DbType::PostgreSQL).schema).size(), "PostgreSQL schema: 5 statements");
  check(3 == splitStatements(defaultSql(DbType::MariaDB).schema).size(), "MariaDB schema: 3 statements");
  check(5 == splitStatements(defaultSql(DbType::MSSQL).schema).size(), "MSSQL schema: 5 batches");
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

} // namespace

int
main()
{
  testTemplates();
  testSplit();
  testRecords();
  testConfig();
  return testutil::result("core");
}
