// config.h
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

#ifndef VSCPL2DRV_DB_CONFIG_H
#define VSCPL2DRV_DB_CONFIG_H

#include "db.h"
#include "record.h"
#include "writer.h"

#include <vscp.h>

#include <cstdint>
#include <string>
#include <vector>

namespace vscpdb {

/// One "class:type" item of include/exclude; -1 is any
struct ClassType {
  int vscpClass = -1;
  int vscpType  = -1;
  bool matches(uint16_t c, uint16_t t) const
  {
    return ((vscpClass < 0) || (vscpClass == c)) && ((vscpType < 0) || (vscpType == t));
  }
};

/// "10:6", "10:*", "10" or "*" (also "*:*"); throws std::invalid_argument
/// "class", "class:type" or "*"; numbers (decimal or 0x hex) or the tokens
/// of vscp-class.h and vscp-type.h (VSCP_CLASS1_MEASUREMENT:VSCP_TYPE_MEASUREMENT_TEMPERATURE)
ClassType
parseClassType(const std::string& text);

/// A class (isClass) or type token, any case; -1 if there is none with that name
int
lookupToken(const std::string& name, bool isClass);

/// A GUID where any byte can be * (any value): "FF:FF:...:00:*"
struct GuidPattern {
  uint8_t guid[16] = { 0 };
  uint8_t mask[16] = { 0 }; ///< 0xff: the byte must match
  bool matches(const uint8_t* g) const
  {
    for (int i = 0; i < 16; i++) {
      if ((g[i] & mask[i]) != (guid[i] & mask[i])) {
        return false;
      }
    }
    return true;
  }
};

GuidPattern
parseGuidPattern(const std::string& text);

/// The filter string "priority,class,type,GUID" with class and type tokens
/// replaced by their numbers
std::string
resolveFilterTokens(const std::string& filter);

/// One aggregate: statistics of measurements per period (aggregate.periods)
struct AggregateConfig {
  std::string name;
  int64_t periodNs = 0;
  std::vector<ClassType> include; ///< Empty: all measurements
  std::vector<ClassType> exclude;
  std::vector<GuidPattern> includeGuids; ///< Empty: all GUIDs
  std::vector<GuidPattern> excludeGuids;

  /// True if the measurement of a record is aggregated by this
  bool accepts(const EventRecord& rec) const;
};

/// A period: seconds as a number, or a string with s, m, h or d ("15m",
/// "1h", "1d"); throws std::invalid_argument
int64_t
parsePeriodNs(const std::string& text);

/// Only save measurements whose value has changed ("changed-only")
struct ChangedOnly {
  bool enable      = false;
  double minChange = 0;     ///< Smallest change (absolute) that is saved; 0: any change
  uint32_t maxInterval = 0; ///< Seconds: also save an unchanged value when the last one saved is this old; 0: never
};

struct LogSettings {
  bool consoleEnable = true;
  std::string consoleLevel   = "info";
  std::string consolePattern = "[vscpl2drv-db %c] [%^%l%$] %v";
  bool fileEnable          = false;
  std::string fileLevel    = "info";
  std::string filePattern  = "[vscpl2drv-db %c] [%^%l%$] %v";
  std::string filePath     = "/var/log/vscp/vscpl2drv-db.log";
  uint64_t fileMaxSize     = 5 * 1024 * 1024;
  uint32_t fileMaxFiles    = 7;
};

/// The driver configuration (the JSON file given in path-config)
struct DriverConfig {
  bool debug = false;
  LogSettings logging;

  vscpEventFilter filter{};       ///< in-filter/in-mask (all events by default)
  std::vector<ClassType> include; ///< Empty: all classes
  std::vector<ClassType> exclude;
  std::vector<GuidPattern> includeGuids; ///< Empty: all GUIDs
  std::vector<GuidPattern> excludeGuids;

  TimestampSource timestamp = TimestampSource::Event;

  DbSettings db;
  bool createSchema = true;
  SqlSet sql; ///< The driver's SQL with the configured overrides applied

  size_t batchSize       = 500;    ///< Events per transaction
  uint32_t batchDelayMs  = 200;    ///< Longest an event waits for a batch to fill
  size_t queueSize       = 100000; ///< Events in memory

  bool spoolEnable          = true;
  std::string spoolPath     = "/var/lib/vscp/vscpl2drv-db/spool";
  uint64_t spoolMaxBytes    = 1024ULL * 1024 * 1024;
  uint64_t spoolSegmentBytes = 16ULL * 1024 * 1024;

  uint32_t reconnectDelay    = 1;  ///< Seconds
  uint32_t reconnectDelayMax = 60; ///< Seconds
  uint32_t statsInterval     = 300; ///< Seconds between statistics in the log, 0 never

  std::vector<AggregateConfig> aggregates; ///< Empty: no aggregates
  bool saveEvents          = true;         ///< Save each event (false: only the aggregates)
  ChangedOnly changedOnly;                 ///< Save a measurement only when its value changed
  uint32_t aggregateDelay  = 10;           ///< Seconds after a period ends before it is written

  /// True if an event is to be saved (filter, include/exclude, include-guids/exclude-guids)
  bool accepts(const vscpEvent* pev) const;
};

/// Read the configuration file; throws std::runtime_error with what is wrong
DriverConfig
loadConfig(const std::string& path);

/// Parse configuration JSON text (path is used for messages and relative files)
DriverConfig
parseConfig(const std::string& jsonText, const std::string& path = "");

} // namespace vscpdb

#endif
