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
#include <cctype>
#include <filesystem>
#include <fstream>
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
  for (const char* key : { "include", "exclude" }) {
    if (!j.contains(key)) {
      continue;
    }
    if (!j[key].is_array()) {
      throw std::runtime_error(std::string("'") + key + "' must be a list like [\"10:6\", \"15:*\"]");
    }
    auto& list = (std::string("include") == key) ? cfg.include : cfg.exclude;
    for (const auto& item : j[key]) {
      if (!item.is_string()) {
        throw std::runtime_error(std::string("'") + key + "' items must be strings like \"10:6\"");
      }
      try {
        list.push_back(parseClassType(item.get<std::string>()));
      }
      catch (const std::invalid_argument& e) {
        throw std::runtime_error(std::string(key) + ": " + e.what());
      }
    }
  }

  for (const char* key : { "include-guids", "exclude-guids" }) {
    if (!j.contains(key)) {
      continue;
    }
    if (!j[key].is_array()) {
      throw std::runtime_error(std::string("'") + key + "' must be a list of GUIDs");
    }
    auto& list = (std::string("include-guids") == key) ? cfg.includeGuids : cfg.excludeGuids;
    for (const auto& item : j[key]) {
      if (!item.is_string()) {
        throw std::runtime_error(std::string("'") + key + "' items must be GUID strings");
      }
      try {
        list.push_back(parseGuidPattern(item.get<std::string>()));
      }
      catch (const std::invalid_argument& e) {
        throw std::runtime_error(std::string(key) + ": " + e.what());
      }
    }
  }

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
                  { "insert", &cfg.sql.insert } };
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
