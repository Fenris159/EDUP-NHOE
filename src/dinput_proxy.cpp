#include <windows.h>
#include <unknwn.h>
#include "edtrace/haptics_config.hpp"
#include "edtrace/restoration_runtime.hpp"
#include <array>
#include <cstring>
#include <string>
#include <vector>

#ifdef ED_DINPUT_EARLY_CHAIN
extern "C" __declspec(dllimport) HRESULT WINAPI DirectInput8Create(
    HINSTANCE instance, DWORD version, REFIID iid, void** result, IUnknown* outer);
#endif

namespace {
HMODULE self = nullptr;
INIT_ONCE initialized = INIT_ONCE_STATIC_INIT;
DWORD backend_error = ERROR_NOT_READY;
using CreateFn = HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, void**, IUnknown*);
using ClassFn = HRESULT (WINAPI*)(REFCLSID, REFIID, void**);
using SimpleFn = HRESULT (WINAPI*)();
using FormatFn = const void* (WINAPI*)();
CreateFn create = nullptr;
ClassFn get_class = nullptr;
SimpleFn can_unload = nullptr, register_server = nullptr, unregister_server = nullptr;
FormatFn format = nullptr;

template <typename T> T Symbol(HMODULE module, const char* name) noexcept {
  const auto raw = GetProcAddress(module, name); T result{};
  static_assert(sizeof(raw) == sizeof(result)); std::memcpy(&result, &raw, sizeof(result)); return result;
}

#ifndef ED_DINPUT_VERIFICATION_BACKEND
HMODULE LoadSystemDirectInput(HMODULE self_module, DWORD& error_out) noexcept {
  try {
    std::array<wchar_t, 32768> path{};
    const UINT count = GetSystemDirectoryW(path.data(), static_cast<UINT>(path.size()));
    if (!count || count >= path.size()) { error_out = ERROR_BAD_PATHNAME; return nullptr; }
    const std::wstring filename = std::wstring(path.data(), count) + L"\\dinput8.dll";
    HMODULE backend = LoadLibraryExW(filename.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (backend == self_module) {
      // Some Wine loader combinations reuse a basename despite the full path.
      // Only that case needs a private byte-identical system-DLL copy.
      const DWORD temp_count = GetTempPathW(static_cast<DWORD>(path.size()), path.data());
      if (!temp_count || temp_count >= path.size()) { error_out = ERROR_BAD_PATHNAME; return nullptr; }
      const std::wstring temp_root(path.data(), temp_count);
      // Best-effort cleanup of stale copies from exited processes.
      WIN32_FIND_DATAW found{};
      const HANDLE search = FindFirstFileW((temp_root + L"EDRumbleDInput-*").c_str(), &found);
      if (search != INVALID_HANDLE_VALUE) {
        do {
          if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
              !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            const auto old_dir = temp_root + found.cFileName;
            if (DeleteFileW((old_dir + L"\\ed_real_dinput8.dll").c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)
              RemoveDirectoryW(old_dir.c_str());
          }
        } while (FindNextFileW(search, &found));
        FindClose(search);
      }
      FILETIME time{}; GetSystemTimeAsFileTime(&time);
      const auto stamp = (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
      const auto folder = temp_root + L"EDRumbleDInput-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(stamp);
      if (!CreateDirectoryW(folder.c_str(), nullptr)) { error_out = GetLastError(); return nullptr; }
      const auto copy = folder + L"\\ed_real_dinput8.dll";
      if (!CopyFileW(filename.c_str(), copy.c_str(), TRUE)) { error_out = GetLastError(); return nullptr; }
      backend = LoadLibraryExW(copy.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (!backend || backend == self_module) {
      error_out = backend ? ERROR_BAD_EXE_FORMAT : GetLastError();
      return nullptr;
    }
    error_out = ERROR_SUCCESS;
    return backend;
  } catch (...) {
    error_out = ERROR_NOT_ENOUGH_MEMORY;
    return nullptr;
  }
}
#endif

#ifndef ED_DINPUT_EARLY_CHAIN
bool GetModuleDirectory(HMODULE module, std::wstring& out) {
  std::array<wchar_t, 32768> path{};
  const DWORD count = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
  if (!count || count >= path.size()) return false;
  out.assign(path.data(), count);
  const auto slash = out.find_last_of(L"\\/");
  if (slash == std::wstring::npos) return false;
  out.resize(slash);
  return true;
}

bool ReadSmallFile(const std::wstring& path, std::vector<char>& buffer) {
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(handle, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024) {
    CloseHandle(handle);
    return false;
  }
  buffer.resize(static_cast<std::size_t>(size.QuadPart));
  DWORD total = 0;
  while (total < buffer.size()) {
    DWORD chunk = 0;
    if (!ReadFile(handle, buffer.data() + total, static_cast<DWORD>(buffer.size() - total), &chunk, nullptr) || chunk == 0) {
      CloseHandle(handle);
      buffer.clear();
      return false;
    }
    total += chunk;
  }
  CloseHandle(handle);
  return true;
}

HMODULE TryLoadConfiguredChainDll(HMODULE self_module) {
  std::wstring dir;
  if (!GetModuleDirectory(self_module, dir)) return nullptr;
  std::vector<char> bytes;
  if (!ReadSmallFile(dir + L"\\nhoe.ini", bytes)) {
    return nullptr;
  }
  const auto config = edtrace::ParseHapticsConfigIni(bytes.data(), bytes.size());
  const std::string_view configured(config.proxy_chain_dll.data());
  if (configured.empty() || configured == "none" || configured == "invalid" ||
      !edtrace::IsValidProxyChainDllPath(configured)) {
    return nullptr;
  }
  const int wide_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                           configured.data(), static_cast<int>(configured.size()), nullptr, 0);
  if (wide_len <= 0) return nullptr;
  std::wstring relative(static_cast<std::size_t>(wide_len), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                          configured.data(), static_cast<int>(configured.size()),
                          relative.data(), wide_len) != wide_len) {
    return nullptr;
  }
  for (wchar_t& ch : relative) {
    if (ch == L'/') ch = L'\\';
  }
  const std::wstring full = dir + L"\\" + relative;
  const DWORD attrs = GetFileAttributesW(full.c_str());
  if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return nullptr;
  HMODULE chained = LoadLibraryExW(full.c_str(), nullptr,
                                   LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!chained) return nullptr;
  if (chained == self_module ||
      GetProcAddress(chained, "EdRumbleRestorationGetStatus") ||
      !GetProcAddress(chained, "DirectInput8Create")) {
    FreeLibrary(chained);
    return nullptr;
  }
  return chained;
}

HMODULE LoadDefaultBackend(HMODULE self_module, DWORD& error_out) noexcept {
#ifdef ED_DINPUT_VERIFICATION_BACKEND
  try {
    std::wstring dir;
    if (!GetModuleDirectory(self_module, dir)) { error_out = ERROR_BAD_PATHNAME; return nullptr; }
    const std::wstring filename = dir + L"\\backend\\ed_real_dinput8.dll";
    HMODULE backend = LoadLibraryExW(filename.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!backend || backend == self_module) {
      error_out = backend ? ERROR_BAD_EXE_FORMAT : GetLastError();
      return nullptr;
    }
    error_out = ERROR_SUCCESS;
    return backend;
  } catch (...) {
    error_out = ERROR_NOT_ENOUGH_MEMORY;
    return nullptr;
  }
#else
  return LoadSystemDirectInput(self_module, error_out);
#endif
}
#endif

void ResolveOptionalExports(HMODULE module) noexcept {
  if (!module || module == self) return;
  if (!get_class) get_class = Symbol<ClassFn>(module, "DllGetClassObject");
  if (!can_unload) can_unload = Symbol<SimpleFn>(module, "DllCanUnloadNow");
  if (!register_server) register_server = Symbol<SimpleFn>(module, "DllRegisterServer");
  if (!unregister_server) unregister_server = Symbol<SimpleFn>(module, "DllUnregisterServer");
  if (!format) format = Symbol<FormatFn>(module, "GetdfDIJoystick");
}

BOOL CALLBACK Initialize(PINIT_ONCE, PVOID, PVOID*) noexcept {
  try {
#ifdef ED_DINPUT_EARLY_CHAIN
    // A static PE import of DirectInput8Create by name from dinput8_previous.dll
    // preserves the previous proxy's PROCESS_ATTACH timing and THREAD_ATTACH
    // notifications while remaining compatible with any x64 DirectInput proxy
    // regardless of export ordinals or omitted optional COM exports.
    create = &DirectInput8Create;
    HMODULE previous = GetModuleHandleW(L"dinput8_previous.dll");
    ResolveOptionalExports(previous);
    if (!get_class || !can_unload || !register_server || !unregister_server || !format) {
      DWORD fallback_error = ERROR_SUCCESS;
      if (HMODULE sys = LoadSystemDirectInput(self, fallback_error)) {
        ResolveOptionalExports(sys);
      }
    }
    backend_error = ERROR_SUCCESS;
    return TRUE;
#else
    if (HMODULE chained = TryLoadConfiguredChainDll(self)) {
      create = Symbol<CreateFn>(chained, "DirectInput8Create");
      ResolveOptionalExports(chained);
      if (!get_class || !can_unload || !register_server || !unregister_server || !format) {
        DWORD fallback_error = ERROR_SUCCESS;
        if (HMODULE fallback = LoadDefaultBackend(self, fallback_error)) {
          ResolveOptionalExports(fallback);
        }
      }
      backend_error = create ? ERROR_SUCCESS : ERROR_PROC_NOT_FOUND;
      return TRUE;
    }
    HMODULE backend = LoadDefaultBackend(self, backend_error);
    if (!backend) return TRUE;
    create = Symbol<CreateFn>(backend, "DirectInput8Create");
    ResolveOptionalExports(backend);
    backend_error = create ? ERROR_SUCCESS : ERROR_PROC_NOT_FOUND;
#endif
  } catch (...) { backend_error = ERROR_NOT_ENOUGH_MEMORY; }
  return TRUE;
}
void Ensure() noexcept { InitOnceExecuteOnce(&initialized, Initialize, nullptr, nullptr); }
HRESULT Missing() noexcept { return HRESULT_FROM_WIN32(backend_error ? backend_error : ERROR_PROC_NOT_FOUND); }
}

extern "C" BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) { self = module; DisableThreadLibraryCalls(module); }
  return TRUE;
}
#ifdef ED_DINPUT_EARLY_CHAIN
extern "C" HRESULT WINAPI EdProxyDirectInput8Create(
    HINSTANCE instance, DWORD version, REFIID iid, void** result, IUnknown* outer) {
#else
extern "C" HRESULT WINAPI DirectInput8Create(
    HINSTANCE instance, DWORD version, REFIID iid, void** result, IUnknown* outer) {
#endif
  const DWORD incoming = GetLastError(); Ensure();
  edtrace::RequestRestorationStart(self);
  SetLastError(incoming);
  // The original interface pointer and every COM method remain unwrapped.
  return create ? create(instance, version, iid, result, outer) : Missing();
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** result) {
  const DWORD incoming = GetLastError(); Ensure(); edtrace::RequestRestorationStart(self); SetLastError(incoming);
  return get_class ? get_class(clsid, iid, result) : Missing();
}
extern "C" HRESULT WINAPI DllCanUnloadNow() {
  const DWORD incoming = GetLastError(); Ensure(); SetLastError(incoming); return can_unload ? can_unload() : Missing();
}
extern "C" HRESULT WINAPI DllRegisterServer() {
  const DWORD incoming = GetLastError(); Ensure(); SetLastError(incoming); return register_server ? register_server() : Missing();
}
extern "C" HRESULT WINAPI DllUnregisterServer() {
  const DWORD incoming = GetLastError(); Ensure(); SetLastError(incoming); return unregister_server ? unregister_server() : Missing();
}
extern "C" const void* WINAPI GetdfDIJoystick() {
  const DWORD incoming = GetLastError(); Ensure(); SetLastError(incoming); return format ? format() : nullptr;
}
extern "C" DWORD WINAPI EdRumbleRestorationGetStatus(edtrace::RestorationStatus* result, DWORD size) {
  if (!result || size != sizeof(edtrace::RestorationStatus)) return ERROR_INVALID_PARAMETER;
  *result = edtrace::RestorationGetStatus(); return ERROR_SUCCESS;
}
extern "C" DWORD WINAPI EdRumbleRestorationStop(DWORD timeout_ms) { return edtrace::RestorationStop(timeout_ms); }
