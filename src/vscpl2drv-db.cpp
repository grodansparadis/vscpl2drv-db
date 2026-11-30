// vscpl2drv-db.cpp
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
//
// The VSCP Level II driver API: the functions a VSCP daemon calls
// (vscp-tcpip-daemon, vscp-mqtt-daemon). Only these are exported; all other
// symbols are hidden (see CMakeLists.txt and cmake/driver-exports.map) so the
// driver always uses its own spdlog, fmt, json and vscp helper code.
//

#include "driver.h"
#include "version.h"

#include <canal.h>
#include <vscp.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>

#ifdef WIN32
#define VSCP_DRIVER_API __declspec(dllexport)
#else
#define VSCP_DRIVER_API __attribute__((visibility("default")))
#include <syslog.h>
#endif

namespace {

std::mutex g_mutex;
std::map<long, std::shared_ptr<vscpdb::DbDriver>> g_drivers;
long g_nextHandle = 1681; // Not 0: 0 is the error return of VSCPOpen

std::shared_ptr<vscpdb::DbDriver>
getDriver(long handle)
{
  std::lock_guard<std::mutex> lk(g_mutex);
  const auto it = g_drivers.find(handle);
  return (it != g_drivers.end()) ? it->second : nullptr;
}

void
reportError(const char* what)
{
  std::fprintf(stderr, "[vscpl2drv-db] %s\n", what);
#ifndef WIN32
  syslog(LOG_ERR, "[vscpl2drv-db] %s", what);
#endif
}

} // namespace

///////////////////////////////////////////////////////////////////////////////
// VSCPOpen
//
// pPathConfig: the driver's JSON configuration file. pguid: GUID of the
// driver (not used: the driver sends no events). Returns a handle, 0 on error.
//

extern "C" VSCP_DRIVER_API long
VSCPOpen(const char* pPathConfig, const char* pguid)
{
  if (nullptr == pPathConfig) {
    return 0;
  }
  try {
    auto drv = std::make_shared<vscpdb::DbDriver>();
    drv->open(pPathConfig, (nullptr != pguid) ? pguid : "");
    std::lock_guard<std::mutex> lk(g_mutex);
    const long handle  = g_nextHandle++;
    g_drivers[handle]  = drv;
    return handle;
  }
  catch (const std::exception& e) {
    const std::string msg = std::string("VSCPOpen failed (") + pPathConfig + "): " + e.what();
    reportError(msg.c_str());
  }
  catch (...) {
    reportError("VSCPOpen failed");
  }
  return 0;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPClose
//

extern "C" VSCP_DRIVER_API int
VSCPClose(long handle)
{
  std::shared_ptr<vscpdb::DbDriver> drv;
  {
    std::lock_guard<std::mutex> lk(g_mutex);
    const auto it = g_drivers.find(handle);
    if (it == g_drivers.end()) {
      return CANAL_ERROR_PARAMETER;
    }
    drv = it->second;
    g_drivers.erase(it);
  }
  try {
    drv->close();
  }
  catch (...) {
    return CANAL_ERROR_INTERNAL;
  }
  return CANAL_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPWrite
//
// An event from the daemon: queued for the database. Never blocks.
//

extern "C" VSCP_DRIVER_API int
VSCPWrite(long handle, const vscpEvent* pEvent, unsigned long timeout)
{
  (void)timeout;
  if (nullptr == pEvent) {
    return CANAL_ERROR_PARAMETER;
  }
  auto drv = getDriver(handle);
  if (!drv) {
    return CANAL_ERROR_MEMORY;
  }
  try {
    drv->write(pEvent);
  }
  catch (...) {
    return CANAL_ERROR_INTERNAL;
  }
  return CANAL_ERROR_SUCCESS;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPRead
//
// The driver sends no events to the daemon: waits for the timeout.
//

extern "C" VSCP_DRIVER_API int
VSCPRead(long handle, vscpEvent* pEvent, unsigned long timeout)
{
  if (nullptr == pEvent) {
    return CANAL_ERROR_PARAMETER;
  }
  auto drv = getDriver(handle);
  if (!drv) {
    return CANAL_ERROR_MEMORY;
  }
  drv->waitRead(static_cast<uint32_t>(std::min<unsigned long>(timeout, 60000)));
  return CANAL_ERROR_TIMEOUT;
}

///////////////////////////////////////////////////////////////////////////////
// VSCPGetVersion
//

extern "C" VSCP_DRIVER_API unsigned long
VSCPGetVersion(void)
{
  return static_cast<unsigned long>(MAJOR_VERSION) << 24 | static_cast<unsigned long>(MINOR_VERSION) << 16 |
         static_cast<unsigned long>(RELEASE_VERSION) << 8 | static_cast<unsigned long>(BUILD_VERSION);
}

///////////////////////////////////////////////////////////////////////////////
// VSCPGetVendorString
//

extern "C" VSCP_DRIVER_API const char*
VSCPGetVendorString(void)
{
  return VSCP_DLL_VENDOR;
}
