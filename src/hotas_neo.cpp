#include "hotas_neo.hpp"
#include <windows.h>
#include <cstring>

namespace edtrace {
namespace {
// Windows x64 TFHT 2026_TFHT_3. The installed SDK owns USB sessions and report framing.
struct DeviceInfo {
  DWORD size;
  WCHAR name[260];
  WORD vendor, product;
  BYTE rest[0x648 - 0x210];
};
struct Vibration {
  DWORD size;
  WORD low, high, left, right;
};
#pragma pack(push, 1)
struct Property {
  DWORD size, type;
  BYTE reserved[36];
  Vibration* data;
  DWORD bytes;
};
#pragma pack(pop)
static_assert(sizeof(DeviceInfo) == 0x648 && sizeof(Property) == 56 && sizeof(Vibration) == 12);

struct Session {
  HMODULE module;
  int (*init)(DWORD, void*);
  int (*update)(DWORD, DWORD*);
  int (*count)(DWORD*);
  int (*info)(DWORD, DeviceInfo*);
  int (*open)(DWORD, DWORD*);
  int (*set)(DWORD, DWORD, Property*);
  int (*close)(DWORD);
  int (*exit)();
  DWORD handle;
} sdk{};

template<class T> bool Bind(T& fn, const char* name) {
  auto address = GetProcAddress(sdk.module, name);
  std::memcpy(&fn, &address, sizeof(fn));
  return address != nullptr;
}

bool IsNeo(DWORD index) {
  DeviceInfo info{};
  info.size = sizeof(info);
  return sdk.info(index, &info) == 0 && info.vendor == 0x044f && info.product == 0x2800;
}

bool Update() {
  DWORD changes = 0;
  return sdk.update(0, &changes) == 0;
}
}

bool HotasNeoStart() {
  if (sdk.module) return true;
  sdk.module = LoadLibraryExW(L"tmhotascpl.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!sdk.module) return false;
  if (Bind(sdk.init, "tm_api_init") && Bind(sdk.update, "tm_api_update") &&
      Bind(sdk.count, "tm_api_get_device_count") && Bind(sdk.info, "tm_api_get_device_info") &&
      Bind(sdk.open, "tm_api_open_device") && Bind(sdk.set, "tm_api_set_properties") &&
      Bind(sdk.close, "tm_api_close_device") && Bind(sdk.exit, "tm_api_exit") &&
      sdk.init(0x800, nullptr) == 0) return true;
  FreeLibrary(sdk.module);
  sdk = {};
  return false;
}

bool HotasNeoReady() {
  if (!sdk.module || !Update()) return false;
  if (sdk.handle) return IsNeo(sdk.handle);
  DWORD count = 0;
  if (sdk.count(&count) != 0) return false;
  DWORD match = count;
  for (DWORD i = 0; i < count; ++i) {
    if (!IsNeo(i)) continue;
    if (match != count) return false;
    match = i;
  }
  DWORD handle = 0;
  if (match == count || sdk.open(match, &handle) != 0) return false;
  if (!IsNeo(handle)) {
    sdk.close(handle);
    return false;
  }
  sdk.handle = handle;
  return true;
}

bool HotasNeoWrite(float level) {
  const auto strength = static_cast<WORD>(level * 65535);
  Vibration pulse{sizeof(Vibration), strength, strength, 0, 0};
  Property property{sizeof(Property), 0x10, {}, &pulse, sizeof(pulse)};
  const int result = sdk.set(sdk.handle, 0x03003000, &property);
  // This SDK also returns -2 after queuing a valid vibration change.
  return (result == 0 || result == -2) && Update();
}

bool HotasNeoStop() {
  if (!sdk.module) return true;
  bool stopped = true;
  if (sdk.handle) {
    stopped = HotasNeoWrite(0);
    Sleep(20);
    sdk.close(sdk.handle);
  }
  sdk.exit();
  FreeLibrary(sdk.module);
  sdk = {};
  return stopped;
}

bool HotasNeoTest(float gain, unsigned duration) {
  if (!HotasNeoStart()) return false;
  const auto deadline = GetTickCount64() + 5000;
  while (!HotasNeoReady() && GetTickCount64() < deadline) Sleep(20);
  bool ok = sdk.handle != 0;
  for (int i = 0; ok && i < 25; ++i) {
    Sleep(20);
    ok = Update();
  }
  if (ok) ok = HotasNeoWrite(gain);
  const auto end = GetTickCount64() + duration;
  while (ok && GetTickCount64() < end) {
    Sleep(20);
    ok = Update();
  }
  return HotasNeoStop() && ok;
}
}
