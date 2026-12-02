// config.cpp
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

#include "config.h"

#ifdef _WIN32
#include <winsock2.h> // vscphelper.h uses Windows types (HANDLE)
#include <windows.h>
#endif
#include <vscphelper.h>

#include <nlohmann/json.hpp>

#include "vscptokens.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace vscpdb {

int
lookupToken(const std::string& name, bool isClass)
{
  std::string up = name;
  std::transform(up.begin(), up.end(), up.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  if (isClass) {
    for (const auto& t : vscptokens::class_tokens) {
      if (up == t.name) {
        return t.value;
      }
    }
  }
  else {
    for (const auto& t : vscptokens::type_tokens) {
      if (up == t.name) {
        return t.value;
      }
    }
  }
  return -1;
}

ClassType
parseClassType(const std::string& text)
{
  auto part = [&](const std::string& s, bool isClass) -> int {
    const auto first = s.find_first_not_of(" \t");
    const auto last  = s.find_last_not_of(" \t");
    if (std::string::npos == first) {
      throw std::invalid_argument("Empty class or type in '" + text + "'");
    }
    const std::string v = s.substr(first, last - first + 1);
    if ("*" == v) {
      return -1;
    }
    if (std::isalpha(static_cast<unsigned char>(v[0]))) {
      const int n = lookupToken(v, isClass);
      if (n < 0) {
        const bool other = (lookupToken(v, !isClass) >= 0);
        throw std::invalid_argument("'" + v + "' in '" + text + "' is not a " + (isClass ? "class" : "type") +
                                    " token" +
                                    (other ? std::string(" (it is a ") + (isClass ? "type" : "class") + " token)"
                                           : std::string(" of vscp-class.h/vscp-type.h")));
      }
      return n;
    }
    size_t used = 0;
    long n      = 0;
    try {
      n = std::stol(v, &used, 0);
    }
    catch (...) {
      used = 0;
    }
    if ((used != v.size()) || (n < 0) || (n > 0xffff)) {
      throw std::invalid_argument("'" + v + "' in '" + text + "' is not a class/type number, token or *");
    }
    return static_cast<int>(n);
  };
  ClassType ct;
  const auto colon = text.find(':');
  if (std::string::npos == colon) {
    ct.vscpClass = part(text, true);
  }
  else {
    ct.vscpClass = part(text.substr(0, colon), true);
    ct.vscpType  = part(text.substr(colon + 1), false);
  }
  return ct;
}

GuidPattern
parseGuidPattern(const std::string& text)
{
  GuidPattern p;
  std::string s;
  for (const char c : text) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      s += c;
    }
  }
  size_t pos = 0;
  for (int i = 0; i < 16; i++) {
    const size_t end    = s.find(':', pos);
    const std::string b = s.substr(pos, (std::string::npos == end) ? std::string::npos : end - pos);
    if (("*" == b) || ("**" == b)) {
      p.mask[i] = 0;
    }
    else {
      size_t used = 0;
      unsigned long n = 0;
      try {
        n = std::stoul(b, &used, 16);
      }
      catch (...) {
        used = 0;
      }
      if (b.empty() || (b.size() > 2) || (used != b.size()) || (n > 0xff)) {
        throw std::invalid_argument("'" + text + "' is not a GUID like FF:FF:FF:FF:FF:FF:FF:FE:00:00:00:00:00:00:00:*");
      }
      p.guid[i] = static_cast<uint8_t>(n);
      p.mask[i] = 0xff;
    }
    if (15 == i) {
      if (std::string::npos != end) {
        throw std::invalid_argument("'" + text + "' has more than 16 bytes");
      }
    }
    else if (std::string::npos == end) {
      throw std::invalid_argument("'" + text + "' has fewer than 16 bytes");
    }
    pos = end + 1;
  }
  return p;
}

std::string
resolveFilterTokens(const std::string& filter)
{
  // priority,class,type,GUID: tokens only in the class and type fields
  std::vector<std::string> fields;
  size_t pos = 0;
  for (int i = 0; i < 3; i++) {
    const size_t comma = filter.find(',', pos);
    if (std::string::npos == comma) {
      return filter; // Not the full form: as it is
    }
    fields.push_back(filter.substr(pos, comma - pos));
    pos = comma + 1;
  }
  for (int i = 1; i <= 2; i++) {
    std::string v = fields[i];
    v.erase(0, v.find_first_not_of(" \t"));
    v.erase(v.find_last_not_of(" \t") + 1);
    if (!v.empty() && std::isalpha(static_cast<unsigned char>(v[0]))) {
      const int n = lookupToken(v, 1 == i);
      if (n < 0) {
        throw std::invalid_argument("'" + v + "' in the filter is not a " + ((1 == i) ? "class" : "type") + " token");
      }
      fields[i] = std::to_string(n);
    }
  }
  return fields[0] + "," + fields[1] + "," + fields[2] + "," + filter.substr(pos);
}

bool
DriverConfig::accepts(const vscpEvent* pev) const
{
  if (!vscp_doLevel2Filter(pev, &filter)) {
    return false;
  }
  if (!include.empty()) {
    bool found = false;
    for (const auto& ct : include) {
      if (ct.matches(pev->vscp_class, pev->vscp_type)) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  for (const auto& ct : exclude) {
    if (ct.matches(pev->vscp_class, pev->vscp_type)) {
      return false;
    }
  }
  if (!includeGuids.empty()) {
    bool found = false;
    for (const auto& g : includeGuids) {
      if (g.matches(pev->GUID)) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  for (const auto& g : excludeGuids) {
    if (g.matches(pev->GUID)) {
      return false;
    }
  }
  return true;
}

bool
AggregateConfig::accepts(const EventRecord& rec) const
{
  if (!include.empty()) {
    bool found = false;
    for (const auto& ct : include) {
      if (ct.matches(rec.vscpClass, rec.vscpType)) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  for (const auto& ct : exclude) {
    if (ct.matches(rec.vscpClass, rec.vscpType)) {
      return false;
    }
  }
  if (!includeGuids.empty()) {
    bool found = false;
    for (const auto& g : includeGuids) {
      if (g.matches(rec.guidBytes.data())) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
  }
  for (const auto& g : excludeGuids) {
    if (g.matches(rec.guidBytes.data())) {
      return false;
    }
  }
  return true;
}

int64_t
parsePeriodNs(const std::string& text)
{
  size_t used    = 0;
  uint64_t count = 0;
  try {
    count = std::stoull(text, &used, 10);
  }
  catch (const std::exception&) {
    throw std::invalid_argument("'" + text + "' is not a period like 3600, \"15m\", \"1h\" or \"1d\"");
  }
  std::string suffix = text.substr(used);
  std::transform(suffix.begin(), suffix.end(), suffix.begin(), [](unsigned char ch) { return std::tolower(ch); });
  uint64_t unit = 0;
  if (suffix.empty() || ("s" == suffix)) {
    unit = 1;
  }
  else if ("m" == suffix) {
    unit = 60;
  }
  else if ("h" == suffix) {
    unit = 3600;
  }
  else if ("d" == suffix) {
    unit = 86400;
  }
  else {
    throw std::invalid_argument("'" + text + "' is not a period like 3600, \"15m\", \"1h\" or \"1d\"");
  }
  const uint64_t seconds = count * unit;
  if ((count < 1) || (count > 366ULL * 86400) || (seconds > 366ULL * 86400)) {
    throw std::invalid_argument("'" + text + "' must be 1 second to 366 days");
  }
  return static_cast<int64_t>(seconds) * 1000000000LL;
}

namespace {

std::string
readTextFile(const std::string& path)
{
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    throw std::runtime_error("Unable to read " + path);
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

/// A path relative to the configuration file's folder
std::string
resolve(const std::string& file, const std::string& configPath)
{
  fs::path p(file);
  if (p.is_relative() && !configPath.empty()) {
    p = fs::path(configPath).parent_path() / p;
  }
  return p.string();
}

template<typename T>
void
getIf(const json& j, const char* key, T& out)
{
  if (j.contains(key) && !j[key].is_null()) {
    try {
      out = j[key].get<T>();
    }
    catch (const json::exception&) {
      throw std::runtime_error(std::string("'") + key + "' has the wrong type");
    }
  }
}

/// A list of "class:type" in obj[key] (if there), added to list
void
parseClassTypeList(const json& obj, const char* key, std::vector<ClassType>& list, const std::string& where)
{
  if (!obj.contains(key)) {
    return;
  }
  if (!obj[key].is_array()) {
    throw std::runtime_error("'" + where + key + "' must be a list like [\"10:6\", \"15:*\"]");
  }
  for (const auto& item : obj[key]) {
    if (!item.is_string()) {
      throw std::runtime_error("'" + where + key + "' items must be strings like \"10:6\"");
    }
    try {
      list.push_back(parseClassType(item.get<std::string>()));
    }
    catch (const std::invalid_argument& e) {
      throw std::runtime_error(where + key + ": " + e.what());
    }
  }
}

/// A list of GUIDs (with *) in obj[key] (if there), added to list
void
parseGuidList(const json& obj, const char* key, std::vector<GuidPattern>& list, const std::string& where)
{
  if (!obj.contains(key)) {
    return;
  }
  if (!obj[key].is_array()) {
    throw std::runtime_error("'" + where + key + "' must be a list of GUIDs");
  }
  for (const auto& item : obj[key]) {
    if (!item.is_string()) {
      throw std::runtime_error("'" + where + key + "' items must be GUID strings");
    }
    try {
      list.push_back(parseGuidPattern(item.get<std::string>()));
    }
    catch (const std::invalid_argument& e) {
      throw std::runtime_error(where + key + ": " + e.what());
    }
  }
}

/// "changed-only": true/false, or an object
void
parseChangedOnly(const json& j, DriverConfig& cfg)
{
  if (!j.contains("changed-only") || j["changed-only"].is_null()) {
    return;
  }
  const json& c = j["changed-only"];
  if (c.is_boolean()) {
    cfg.changedOnly.enable = c.get<bool>();
    return;
  }
  if (!c.is_object()) {
    throw std::runtime_error("'changed-only' must be true, false or an object");
  }
  cfg.changedOnly.enable = true;
  getIf(c, "enable", cfg.changedOnly.enable);
  getIf(c, "min-change", cfg.changedOnly.minChange);
  getIf(c, "max-interval", cfg.changedOnly.maxInterval);
  if (!(cfg.changedOnly.minChange >= 0) || !std::isfinite(cfg.changedOnly.minChange)) {
    throw std::runtime_error("changed-only.min-change must be 0 or more");
  }
}

/// The aggregate section
void
parseAggregates(const json& j, DriverConfig& cfg)
{
  if (!j.contains("aggregate")) {
    return;
  }
  const json& a = j["aggregate"];
  if (!a.is_object()) {
    throw std::runtime_error("'aggregate' must be an object");
  }
  getIf(a, "save-events", cfg.saveEvents);
  getIf(a, "delay", cfg.aggregateDelay);
  if (!a.contains("periods")) {
    throw std::runtime_error("aggregate.periods is missing (a list of periods)");
  }
  if (!a["periods"].is_array()) {
    throw std::runtime_error("aggregate.periods must be a list");
  }
  std::set<std::string> names;
  for (size_t n = 0; n < a["periods"].size(); n++) {
    const json& p           = a["periods"][n];
    const std::string where = "aggregate.periods[" + std::to_string(n) + "].";
    if (!p.is_object()) {
      throw std::runtime_error(where.substr(0, where.size() - 1) + " must be an object");
    }
    AggregateConfig ac;
    std::string periodText;
    if (p.contains("period") && p["period"].is_number_unsigned()) {
      periodText = std::to_string(p["period"].get<uint64_t>());
    }
    else if (p.contains("period") && p["period"].is_string()) {
      periodText = p["period"].get<std::string>();
    }
    else {
      throw std::runtime_error(where + "period is missing (seconds, or a text like \"15m\", \"1h\", \"1d\")");
    }
    try {
      ac.periodNs = parsePeriodNs(periodText);
    }
    catch (const std::invalid_argument& e) {
      throw std::runtime_error(where + "period: " + e.what());
    }
    ac.name = periodText;
    getIf(p, "name", ac.name);
    if (ac.name.empty() || (ac.name.size() > 64)) {
      throw std::runtime_error(where + "name must be 1 to 64 characters");
    }
    if (!names.insert(ac.name).second) {
      throw std::runtime_error("Two aggregates are named '" + ac.name + "'");
    }
    bool enable = true;
    getIf(p, "enable", enable);
    parseClassTypeList(p, "include", ac.include, where);
    parseClassTypeList(p, "exclude", ac.exclude, where);
    parseGuidList(p, "include-guids", ac.includeGuids, where);
    parseGuidList(p, "exclude-guids", ac.excludeGuids, where);
    if (enable) {
      cfg.aggregates.push_back(ac);
    }
  }
  if (cfg.aggregateDelay > 86400) {
    throw std::runtime_error("aggregate.delay must be 0 to 86400 seconds");
  }
  if (!cfg.saveEvents && cfg.aggregates.empty()) {
    throw std::runtime_error("aggregate.save-events is false but there are no aggregates: nothing would be saved");
  }
}

} // namespace

DriverConfig
parseConfig(const std::string& jsonText, const std::string& path)
{
  json j;
  try {
    j = json::parse(jsonText, nullptr, true, true); // Comments allowed
  }
  catch (const json::parse_error& e) {
    throw std::runtime_error(std::string("Configuration is not valid JSON: ") + e.what());
  }
  if (!j.is_object()) {
    throw std::runtime_error("Configuration must be a JSON object");
  }

  DriverConfig cfg;
  vscp_clearVSCPFilter(&cfg.filter);
  getIf(j, "debug", cfg.debug);

  // Logging (same keys as the other VSCP drivers)
  if (j.contains("logging") && j["logging"].is_object()) {
    const json& l = j["logging"];
    getIf(l, "console-enable-log", cfg.logging.consoleEnable);
    getIf(l, "console-log-level", cfg.logging.consoleLevel);
    getIf(l, "console-pattern", cfg.logging.consolePattern);
    getIf(l, "file-enable-log", cfg.logging.fileEnable);
    getIf(l, "file-log-level", cfg.logging.fileLevel);
    getIf(l, "file-pattern", cfg.logging.filePattern);
    getIf(l, "file-path", cfg.logging.filePath);
    getIf(l, "file-max-size", cfg.logging.fileMaxSize);
    getIf(l, "file-max-files", cfg.logging.fileMaxFiles);
  }

  // Which events: filter/mask, then include and exclude lists
  if (j.contains("filter") && j["filter"].is_object()) {
    std::string strFilter, strMask;
    getIf(j["filter"], "in-filter", strFilter);
    getIf(j["filter"], "in-mask", strMask);
    try {
      strFilter = resolveFilterTokens(strFilter);
    }
    catch (const std::invalid_argument& e) {
      throw std::runtime_error(std::string("filter.in-filter: ") + e.what());
    }
    if (!strFilter.empty() && !vscp_readFilterFromString(&cfg.filter, strFilter)) {
      throw std::runtime_error("filter.in-filter is not a valid filter: " + strFilter);
    }
    if (!strMask.empty() && !vscp_readMaskFromString(&cfg.filter, strMask)) {
      throw std::runtime_error("filter.in-mask is not a valid mask: " + strMask);
    }
  }
  parseClassTypeList(j, "include", cfg.include, "");
  parseClassTypeList(j, "exclude", cfg.exclude, "");
  parseGuidList(j, "include-guids", cfg.includeGuids, "");
  parseGuidList(j, "exclude-guids", cfg.excludeGuids, "");

  std::string ts = "event";
  getIf(j, "timestamp", ts);
  if ("event" == ts) {
    cfg.timestamp = TimestampSource::Event;
  }
  else if ("receive" == ts) {
    cfg.timestamp = TimestampSource::Receive;
  }
  else {
    throw std::runtime_error("timestamp must be \"event\" or \"receive\", not \"" + ts + "\"");
  }

  // Database
  if (!j.contains("database") || !j["database"].is_object()) {
    throw std::runtime_error("The 'database' section is missing");
  }
  const json& d = j["database"];
  std::string type;
  getIf(d, "type", type);
  if (type.empty()) {
    throw std::runtime_error("database.type is not set (sqlite, postgresql, mariadb, mysql or mssql)");
  }
  try {
    cfg.db.type = dbTypeFromName(type);
  }
  catch (const std::invalid_argument& e) {
    throw std::runtime_error(e.what());
  }
  getIf(d, "path", cfg.db.path);
  if (!cfg.db.path.empty()) {
    cfg.db.path = resolve(cfg.db.path, path);
  }
  getIf(d, "host", cfg.db.host);
  getIf(d, "port", cfg.db.port);
  getIf(d, "name", cfg.db.name);
  getIf(d, "user", cfg.db.user);
  getIf(d, "password", cfg.db.password);
  std::string passwordFile;
  getIf(d, "password-file", passwordFile);
  if (!passwordFile.empty()) {
    std::string pw = readTextFile(resolve(passwordFile, path));
    const auto end = pw.find_first_of("\r\n");
    cfg.db.password = pw.substr(0, end);
  }
  getIf(d, "options", cfg.db.options);
  getIf(d, "connection-string", cfg.db.connectionString);
  getIf(d, "connect-timeout", cfg.db.connectTimeout);
  getIf(d, "create-schema", cfg.createSchema);
  if ((DbType::SQLite == cfg.db.type) && cfg.db.path.empty()) {
    throw std::runtime_error("database.path (the SQLite file) is not set");
  }
  if ((DbType::SQLite != cfg.db.type) && cfg.db.connectionString.empty() && cfg.db.name.empty()) {
    throw std::runtime_error("database.name is not set");
  }

  // SQL: the driver's own for the database type, items can be replaced
  cfg.sql = defaultSql(cfg.db.type);
  if (j.contains("sql") && j["sql"].is_object()) {
    const json& s = j["sql"];
    struct Item {
      const char* key;
      std::string* target;
    } items[] = { { "schema", &cfg.sql.schema },
                  { "guid-insert", &cfg.sql.guidInsert },
                  { "guid-select", &cfg.sql.guidSelect },
                  { "insert", &cfg.sql.insert },
                  { "aggregate-insert", &cfg.sql.aggregateInsert } };
    for (const auto& item : items) {
      std::string v;
      getIf(s, item.key, v);
      if (v.empty()) {
        continue;
      }
      *item.target = (0 == v.rfind("file:", 0)) ? readTextFile(resolve(v.substr(5), path)) : v;
    }
  }
  try {
    // Check the placeholders now rather than when the database is reached
    SqlTemplate(cfg.sql.insert, ParamStyle::Question);
    SqlTemplate(cfg.sql.guidInsert, ParamStyle::Question);
    SqlTemplate(cfg.sql.guidSelect, ParamStyle::Question);
    SqlTemplate(cfg.sql.aggregateInsert, ParamStyle::Question, SqlTemplate::aggregateNames());
  }
  catch (const std::invalid_argument& e) {
    throw std::runtime_error(e.what());
  }
  if (cfg.sql.insert.empty()) {
    throw std::runtime_error("sql.insert is empty");
  }

  // Throughput and buffering
  if (j.contains("batch") && j["batch"].is_object()) {
    getIf(j["batch"], "size", cfg.batchSize);
    getIf(j["batch"], "max-delay-ms", cfg.batchDelayMs);
  }
  if (j.contains("queue") && j["queue"].is_object()) {
    getIf(j["queue"], "size", cfg.queueSize);
  }
  if (j.contains("spool") && j["spool"].is_object()) {
    const json& s = j["spool"];
    getIf(s, "enable", cfg.spoolEnable);
    getIf(s, "path", cfg.spoolPath);
    uint64_t mb = 0;
    getIf(s, "max-size-mb", mb);
    if (mb) {
      cfg.spoolMaxBytes = mb * 1024 * 1024;
    }
    mb = 0;
    getIf(s, "segment-size-mb", mb);
    if (mb) {
      cfg.spoolSegmentBytes = mb * 1024 * 1024;
    }
  }
  cfg.spoolPath = resolve(cfg.spoolPath, path);
  if (j.contains("reconnect") && j["reconnect"].is_object()) {
    getIf(j["reconnect"], "delay", cfg.reconnectDelay);
    getIf(j["reconnect"], "delay-max", cfg.reconnectDelayMax);
  }
  getIf(j, "statistics-interval", cfg.statsInterval);

  parseChangedOnly(j, cfg);
  parseAggregates(j, cfg);
  if (cfg.aggregates.empty()) {
    cfg.sql.aggregateInsert.clear(); // Not used: not prepared (own schemas need no aggregate table)
  }

  if ((cfg.batchSize < 1) || (cfg.batchSize > 100000)) {
    throw std::runtime_error("batch.size must be 1 to 100000");
  }
  if (cfg.queueSize < cfg.batchSize) {
    throw std::runtime_error("queue.size must be at least batch.size");
  }
  if (cfg.reconnectDelay < 1) {
    cfg.reconnectDelay = 1;
  }
  cfg.reconnectDelayMax = std::max(cfg.reconnectDelayMax, cfg.reconnectDelay);
  return cfg;
}

DriverConfig
loadConfig(const std::string& path)
{
  return parseConfig(readTextFile(path), path);
}

} // namespace vscpdb
