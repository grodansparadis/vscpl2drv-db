// testutil.h - small helpers shared by the vscpl2drv-db tests

#ifndef VSCPL2DRV_DB_TESTUTIL_H
#define VSCPL2DRV_DB_TESTUTIL_H

#include <vscp.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace testutil {

inline int failures = 0;

inline void
check(bool ok, const std::string& what)
{
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
    failures++;
  }
}

inline bool
approx(double a, double b, double eps = 1e-6)
{
  return std::fabs(a - b) <= eps;
}

inline int
result(const char* name)
{
  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("PASS %s\n", name);
  return EXIT_SUCCESS;
}

/// A new empty folder under the system temp folder, removed by the destructor
class TempDir {
public:
  explicit TempDir(const char* prefix)
  {
    std::random_device rd;
    m_path = std::filesystem::temp_directory_path() / (std::string(prefix) + "-" + std::to_string(rd()));
    std::filesystem::create_directories(m_path);
  }
  ~TempDir()
  {
    if (!std::getenv("VSCPDB_KEEP_TEMP")) {
      std::error_code ec;
      std::filesystem::remove_all(m_path, ec);
    }
  }
  // With "/" also on Windows, so a path can go into JSON as it is
  std::string path(const std::string& name = "") const { return name.empty() ? m_path.generic_string() : (m_path / name).generic_string(); }

private:
  std::filesystem::path m_path;
};

/// An event with its data in the event's own buffer
struct TestEvent {
  vscpEvent ev{};
  std::vector<uint8_t> data;
  TestEvent(uint16_t cls, uint16_t type, std::vector<uint8_t> d, uint8_t guidLsb = 1)
    : data(std::move(d))
  {
    std::memset(&ev, 0, sizeof(ev));
    ev.vscp_class = cls;
    ev.vscp_type  = type;
    for (int i = 0; i < 8; i++) {
      ev.GUID[i] = 0xff;
    }
    ev.GUID[15] = guidLsb;
    ev.sizeData = static_cast<uint16_t>(data.size());
    ev.pdata    = data.empty() ? nullptr : data.data();
  }
  /// UNIX_NS frame with this time
  TestEvent& at(uint64_t ns)
  {
    ev.head         = static_cast<uint16_t>((ev.head & ~VSCP_HEADER16_FRAME_VERSION_MASK) | VSCP_HEADER16_FRAME_VERSION_UNIX_NS);
    ev.year         = 0xffff;
    ev.month        = 0xff;
    ev.timestamp_ns = ns;
    return *this;
  }
  const vscpEvent* get(void) { ev.pdata = data.empty() ? nullptr : data.data(); return &ev; }
};

/// CLASS1.MEASUREMENT data: 32-bit float, unit and sensor index
inline std::vector<uint8_t>
measurementFloat(float value, uint8_t unit, uint8_t index)
{
  uint32_t bits;
  std::memcpy(&bits, &value, 4);
  return { static_cast<uint8_t>(0xa0 | ((unit & 3) << 3) | (index & 7)), static_cast<uint8_t>(bits >> 24),
           static_cast<uint8_t>(bits >> 16), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits) };
}

/// CLASS2.MEASUREMENT_FLOAT (1060) data: index, zone, subzone, unit, 64-bit double
inline std::vector<uint8_t>
measurementDouble(double value, uint8_t index, uint8_t zone, uint8_t subzone, uint8_t unit)
{
  uint64_t bits;
  std::memcpy(&bits, &value, 8);
  std::vector<uint8_t> d = { index, zone, subzone, unit };
  for (int i = 7; i >= 0; i--) {
    d.push_back(static_cast<uint8_t>(bits >> (8 * i)));
  }
  return d;
}

} // namespace testutil

#endif
