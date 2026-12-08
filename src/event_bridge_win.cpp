#include "edtrace/event_bridge_win.hpp"

#include <array>
#include <atomic>
#include <cstring>
#include <string>

namespace edtrace {
namespace {

SRWLOCK bridge_lock = SRWLOCK_INIT;
HANDLE file_handle = INVALID_HANDLE_VALUE;
HANDLE mapping_handle = nullptr;
EventBridgeBuffer* mapped_view = nullptr;
EventBridgeRingWriter writer{};
std::wstring cached_default_dir;
bool cached_default_dir_resolved = false;

std::atomic<bool> stats_enabled{false};
std::atomic<bool> stats_active{false};
std::atomic<DWORD> stats_error{ERROR_SUCCESS};
std::atomic<std::uint64_t> stats_published{0};

std::uint64_t CurrentUnixMs() noexcept {
  FILETIME ft{};
  GetSystemTimeAsFileTime(&ft);
  const std::uint64_t raw =
      (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | static_cast<std::uint64_t>(ft.dwLowDateTime);
  constexpr std::uint64_t kUnixEpoch100ns = 116444736000000000ULL;
  return raw >= kUnixEpoch100ns ? (raw - kUnixEpoch100ns) / 10000ULL : 0ULL;
}

std::uint64_t MakeSessionId(std::uint64_t unix_ms, DWORD pid) noexcept {
  LARGE_INTEGER qpc{};
  QueryPerformanceCounter(&qpc);
  std::uint64_t id = (unix_ms << 20) ^ (static_cast<std::uint64_t>(pid) << 4) ^
                     (static_cast<std::uint64_t>(qpc.QuadPart) & 0xFFFFFu);
  return id ? id : 1u;
}

bool ResolveDefaultEliteDirLocked(std::wstring& out_dir) noexcept {
  try {
    if (cached_default_dir_resolved) {
      out_dir = cached_default_dir;
      return !out_dir.empty();
    }
    std::wstring saved_games;
    // Dynamic lookup of SHGetKnownFolderPath (FOLDERID_SavedGames) avoids extra link dependencies.
    // {4C5C32FF-BB9D-43B0-B5B4-2D72E54EAAA4}
    static constexpr GUID kFolderIdSavedGames = {
        0x4C5C32FFu, 0xBB9Du, 0x43B0u, {0xB5u, 0xB4u, 0x2Du, 0x72u, 0xE5u, 0x4Eu, 0xAAu, 0xA4u}};
    using GetKnownFolderFn = HRESULT(WINAPI*)(const GUID*, DWORD, HANDLE, PWSTR*);
    using CoTaskMemFreeFn = void(WINAPI*)(LPVOID);
    if (HMODULE shell32 = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
      if (HMODULE ole32 = LoadLibraryExW(L"ole32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        const auto raw_known = GetProcAddress(shell32, "SHGetKnownFolderPath");
        const auto raw_free = GetProcAddress(ole32, "CoTaskMemFree");
        GetKnownFolderFn get_known = nullptr;
        CoTaskMemFreeFn task_free = nullptr;
        if (raw_known && raw_free) {
          std::memcpy(&get_known, &raw_known, sizeof(get_known));
          std::memcpy(&task_free, &raw_free, sizeof(task_free));
          PWSTR known = nullptr;
          if (SUCCEEDED(get_known(&kFolderIdSavedGames, 0, nullptr, &known)) && known) {
            saved_games.assign(known);
            task_free(known);
          }
        }
        FreeLibrary(ole32);
      }
      FreeLibrary(shell32);
    }
    if (saved_games.empty()) {
      std::wstring profile(1024, L'\0');
      const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", profile.data(), static_cast<DWORD>(profile.size()));
      if (n > 0 && n < profile.size()) {
        profile.resize(n);
        saved_games = std::move(profile) + L"\\Saved Games";
      } else if (n >= profile.size() && n <= 32768) {
        profile.resize(n);
        const DWORD n2 = GetEnvironmentVariableW(L"USERPROFILE", profile.data(), n);
        if (n2 > 0 && n2 < n) {
          profile.resize(n2);
          saved_games = std::move(profile) + L"\\Saved Games";
        }
      }
    }
    while (!saved_games.empty() && (saved_games.back() == L'\\' || saved_games.back() == L'/')) {
      saved_games.pop_back();
    }
    cached_default_dir_resolved = true;
    if (saved_games.empty()) {
      cached_default_dir.clear();
      return false;
    }
    cached_default_dir = saved_games + L"\\Frontier Developments\\Elite Dangerous";
    out_dir = cached_default_dir;
    return true;
  } catch (...) {
    return false;
  }
}

void CloseLocked() noexcept {
  if (mapped_view) {
    writer.Close(CurrentUnixMs());
    UnmapViewOfFile(mapped_view);
    mapped_view = nullptr;
  }
  if (mapping_handle) {
    CloseHandle(mapping_handle);
    mapping_handle = nullptr;
  }
  if (file_handle != INVALID_HANDLE_VALUE) {
    CloseHandle(file_handle);
    file_handle = INVALID_HANDLE_VALUE;
  }
  stats_active.store(false, std::memory_order_release);
}

DWORD StartAtPathLocked(const wchar_t* file_path) noexcept {
  if (mapped_view) return ERROR_SUCCESS;
  if (!file_path || !file_path[0]) {
    stats_error.store(ERROR_INVALID_PARAMETER, std::memory_order_release);
    return ERROR_INVALID_PARAMETER;
  }
  HANDLE file = CreateFileW(
      file_path,
      GENERIC_READ | GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      OPEN_ALWAYS,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    const DWORD err = GetLastError();
    stats_error.store(err ? err : ERROR_OPEN_FAILED, std::memory_order_release);
    return stats_error.load(std::memory_order_relaxed);
  }
  BY_HANDLE_FILE_INFORMATION info{};
  if (!GetFileInformationByHandle(file, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 ||
      info.nNumberOfLinks > 1) {
    CloseHandle(file);
    stats_error.store(ERROR_ACCESS_DENIED, std::memory_order_release);
    return ERROR_ACCESS_DENIED;
  }
  // Refuse to overwrite a non-empty file whose content is neither an existing EDEV ring
  // nor a zero-initialized partial buffer left by an aborted first launch.
  const std::uint64_t existing_bytes =
      (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | static_cast<std::uint64_t>(info.nFileSizeLow);
  if (existing_bytes > 0) {
    if (existing_bytes < sizeof(std::uint32_t)) {
      CloseHandle(file);
      stats_error.store(ERROR_INVALID_DATA, std::memory_order_release);
      return ERROR_INVALID_DATA;
    }
    std::array<std::uint8_t, sizeof(EventBridgeHeader)> probe{};
    const DWORD to_read = existing_bytes < probe.size()
        ? static_cast<DWORD>(existing_bytes)
        : static_cast<DWORD>(probe.size());
    DWORD read_count = 0;
    if (!ReadFile(file, probe.data(), to_read, &read_count, nullptr) || read_count != to_read) {
      const DWORD err = GetLastError();
      CloseHandle(file);
      stats_error.store(err ? err : ERROR_READ_FAULT, std::memory_order_release);
      return stats_error.load(std::memory_order_relaxed);
    }
    std::uint32_t magic = 0;
    std::memcpy(&magic, probe.data(), sizeof(magic));
    bool all_zero_header = (existing_bytes == sizeof(EventBridgeBuffer) && to_read == probe.size());
    for (std::size_t i = 0; all_zero_header && i < probe.size(); ++i) {
      if (probe[i] != 0) all_zero_header = false;
    }
    const bool valid_existing = (magic == kEventBridgeMagic) || all_zero_header;
    if (!valid_existing) {
      CloseHandle(file);
      stats_error.store(ERROR_INVALID_DATA, std::memory_order_release);
      return ERROR_INVALID_DATA;
    }
  }
  // Never truncate or SetEndOfFile an existing >= buffer-sized file so already-attached
  // MemoryMappedFile readers on Windows never trigger ERROR_USER_MAPPED_FILE.
  // CreateFileMappingW grows a brand-new 0-byte file automatically to sizeof(EventBridgeBuffer).
  HANDLE mapping = CreateFileMappingW(
      file,
      nullptr,
      PAGE_READWRITE,
      0,
      static_cast<DWORD>(sizeof(EventBridgeBuffer)),
      nullptr);
  if (!mapping) {
    const DWORD err = GetLastError();
    CloseHandle(file);
    stats_error.store(err ? err : ERROR_GEN_FAILURE, std::memory_order_release);
    return stats_error.load(std::memory_order_relaxed);
  }
  void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(EventBridgeBuffer));
  if (!view) {
    const DWORD err = GetLastError();
    CloseHandle(mapping);
    CloseHandle(file);
    stats_error.store(err ? err : ERROR_GEN_FAILURE, std::memory_order_release);
    return stats_error.load(std::memory_order_relaxed);
  }

  file_handle = file;
  mapping_handle = mapping;
  mapped_view = static_cast<EventBridgeBuffer*>(view);
  const std::uint64_t unix_ms = CurrentUnixMs();
  const DWORD pid = GetCurrentProcessId();
  writer.Initialize(mapped_view, pid, MakeSessionId(unix_ms, pid), unix_ms);
  stats_published.store(0, std::memory_order_relaxed);
  stats_error.store(ERROR_SUCCESS, std::memory_order_release);
  stats_active.store(true, std::memory_order_release);
  return ERROR_SUCCESS;
}

}  // namespace

DWORD EventBridgeStart() noexcept {
  stats_enabled.store(true, std::memory_order_release);
  AcquireSRWLockExclusive(&bridge_lock);
  if (mapped_view) {
    ReleaseSRWLockExclusive(&bridge_lock);
    return ERROR_SUCCESS;
  }
  std::wstring elite_dir;
  if (!ResolveDefaultEliteDirLocked(elite_dir)) {
    stats_error.store(ERROR_PATH_NOT_FOUND, std::memory_order_release);
    ReleaseSRWLockExclusive(&bridge_lock);
    return ERROR_PATH_NOT_FOUND;
  }
  // Require the existing Elite Dangerous Journal folder (parent may be a user junction/symlink).
  // Never invent bogus Frontier Developments folders in unrelated prefixes or test sandboxes.
  const DWORD dir_attr = GetFileAttributesW(elite_dir.c_str());
  if (dir_attr == INVALID_FILE_ATTRIBUTES || (dir_attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    stats_error.store(ERROR_PATH_NOT_FOUND, std::memory_order_release);
    ReleaseSRWLockExclusive(&bridge_lock);
    return ERROR_PATH_NOT_FOUND;
  }
  const std::wstring file_path = elite_dir + L"\\" + kEventBridgeFileName;
  const DWORD err = StartAtPathLocked(file_path.c_str());
  ReleaseSRWLockExclusive(&bridge_lock);
  return err;
}

DWORD EventBridgeStartAtPath(const wchar_t* file_path) noexcept {
  stats_enabled.store(true, std::memory_order_release);
  AcquireSRWLockExclusive(&bridge_lock);
  const DWORD err = StartAtPathLocked(file_path);
  ReleaseSRWLockExclusive(&bridge_lock);
  return err;
}

void EventBridgePublish(const TelemetryEvent& event) noexcept {
  if (!stats_active.load(std::memory_order_acquire)) return;
  if (!TryAcquireSRWLockExclusive(&bridge_lock)) return;
  if (mapped_view) {
    const std::uint64_t count = writer.Publish(event, CurrentUnixMs());
    stats_published.store(count, std::memory_order_relaxed);
  }
  ReleaseSRWLockExclusive(&bridge_lock);
}

void EventBridgeHeartbeat() noexcept {
  if (!stats_active.load(std::memory_order_acquire)) return;
  if (!TryAcquireSRWLockExclusive(&bridge_lock)) return;
  if (mapped_view) {
    writer.Heartbeat(CurrentUnixMs());
  }
  ReleaseSRWLockExclusive(&bridge_lock);
}

void EventBridgeSetError(DWORD error) noexcept {
  stats_error.store(error, std::memory_order_release);
}

void EventBridgeStop() noexcept {
  stats_enabled.store(false, std::memory_order_release);
  AcquireSRWLockExclusive(&bridge_lock);
  CloseLocked();
  stats_error.store(ERROR_SUCCESS, std::memory_order_release);
  ReleaseSRWLockExclusive(&bridge_lock);
}

EventBridgeStats EventBridgeGetStats() noexcept {
  return {
      stats_enabled.load(std::memory_order_acquire),
      stats_active.load(std::memory_order_acquire),
      stats_error.load(std::memory_order_acquire),
      stats_published.load(std::memory_order_relaxed),
  };
}

}  // namespace edtrace
