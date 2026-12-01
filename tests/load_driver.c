/*
 * load_driver.c
 *
 * Loads a built or installed vscpl2drv-db the way the VSCP daemons do and
 * opens it with an SQLite database in a temporary folder. It links nothing
 * itself, so on Windows it shows whether the DLLs next to the driver are all
 * it needs (a test program that links the database libraries would hide a
 * missing one: Windows reuses DLLs that are already loaded).
 *
 *   load_driver <path to libvscpl2drv-db.so/.dylib/.dll>
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
typedef HMODULE lib_t;
static lib_t
load(const char* path)
{
  /* As the daemons (dlfcn-win32): dependencies are looked for next to the DLL */
  return LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
}
static void*
sym(lib_t h, const char* name)
{
  return (void*)GetProcAddress(h, name);
}
static void
unload(lib_t h)
{
  FreeLibrary(h);
}
static void
temp_dir(char* out, size_t size)
{
  char* p;
  GetTempPathA((DWORD)size, out);
  for (p = out; *p; p++) {
    if ('\\' == *p) {
      *p = '/'; /* The path goes into JSON */
    }
  }
}
#else
#include <dlfcn.h>
typedef void* lib_t;
static lib_t
load(const char* path)
{
  return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
static void*
sym(lib_t h, const char* name)
{
  return dlsym(h, name);
}
static void
unload(lib_t h)
{
  dlclose(h);
}
static void
temp_dir(char* out, size_t size)
{
  const char* t = getenv("TMPDIR");
  snprintf(out, size, "%s/", (t && *t) ? t : "/tmp");
}
#endif

typedef long (*open_fn)(const char*, const char*);
typedef int (*close_fn)(long);
typedef unsigned long (*version_fn)(void);
typedef const char* (*vendor_fn)(void);

static void
print_error(void)
{
#ifdef _WIN32
  fprintf(stderr, "Windows error %lu\n", (unsigned long)GetLastError());
#else
  fprintf(stderr, "%s\n", dlerror());
#endif
}

int
main(int argc, char** argv)
{
  char dir[1024], cfg[1100], db[1100];
  FILE* f;
  lib_t h;
  open_fn vopen;
  close_fn vclose;
  version_fn vversion;
  vendor_fn vvendor;
  long handle;
  unsigned long v;

  if (argc < 2) {
    fprintf(stderr, "Usage: load_driver <driver library>\n");
    return 2;
  }
  h = load(argv[1]);
  if (!h) {
    fprintf(stderr, "FAIL: cannot load %s: ", argv[1]);
    print_error();
    return 1;
  }
  vopen    = (open_fn)sym(h, "VSCPOpen");
  vclose   = (close_fn)sym(h, "VSCPClose");
  vversion = (version_fn)sym(h, "VSCPGetVersion");
  vvendor  = (vendor_fn)sym(h, "VSCPGetVendorString");
  if (!vopen || !vclose || !vversion || !vvendor) {
    fprintf(stderr, "FAIL: the driver API is not exported\n");
    return 1;
  }
  v = vversion();
  printf("Loaded %s, version %lu.%lu.%lu (%s)\n", argv[1], (v >> 24) & 0xff, (v >> 16) & 0xff, (v >> 8) & 0xff,
         vvendor());

  temp_dir(dir, sizeof(dir));
  snprintf(cfg, sizeof(cfg), "%sload_driver.json", dir);
  snprintf(db, sizeof(db), "%sload_driver.sqlite3", dir);
  remove(db);
  f = fopen(cfg, "w");
  if (!f) {
    fprintf(stderr, "FAIL: cannot write %s\n", cfg);
    return 1;
  }
  fprintf(f, "{ \"database\": { \"type\": \"sqlite\", \"path\": \"%s\" }, \"spool\": { \"enable\": false } }\n", db);
  fclose(f);

  handle = vopen(cfg, "");
  if (0 == handle) {
    fprintf(stderr, "FAIL: VSCPOpen failed\n");
    return 1;
  }
  vclose(handle);
  unload(h);
  remove(cfg);
  remove(db);
  printf("PASS load_driver\n");
  return 0;
}
