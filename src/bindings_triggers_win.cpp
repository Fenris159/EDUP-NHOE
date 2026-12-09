#include "edtrace/bindings_triggers_win.hpp"

#include <array>
#include <cstring>
#include <string>
#include <string_view>

namespace edtrace {
namespace {

constexpr std::size_t kMaxStartPresetBytes = 16384;
constexpr std::size_t kMaxBindsBytes = 1024 * 1024;
constexpr std::size_t kRootHeaderProbeBytes = 1024;

enum class ReadFileStatus : std::uint8_t {
  Unchanged = 0,
  Loaded,
  Missing,
  TransientFailure,
};

enum class StatResult : std::uint8_t {
  Exists = 0,
  Missing,
  TransientError,
};

struct FindHandleGuard {
  HANDLE handle = INVALID_HANDLE_VALUE;
  ~FindHandleGuard() noexcept {
    if (handle != INVALID_HANDLE_VALUE) FindClose(handle);
  }
  FindHandleGuard(const FindHandleGuard&) = delete;
  FindHandleGuard& operator=(const FindHandleGuard&) = delete;
};

bool AsciiEqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

std::string WideToUtf8(const wchar_t* text) {
  if (!text || !text[0]) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) return {};
  std::string out(static_cast<std::size_t>(needed - 1), '\0');
  if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr, nullptr) <= 0) {
    return {};
  }
  return out;
}

std::wstring Utf8ToWide(std::string_view text) {
  if (text.empty()) return {};
  const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  if (MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                          out.data(), needed) <= 0) {
    return {};
  }
  return out;
}

bool SamePathIgnoreCase(const std::wstring& a, const std::wstring& b) noexcept {
  return a.size() == b.size() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool ResolveDefaultUserBindingsDir(std::wstring& out_dir) noexcept {
  try {
    std::wstring local_app_data;
    // Dynamic lookup of SHGetKnownFolderPath (FOLDERID_LocalAppData) avoids extra link dependencies.
    // {F1B32785-6FBA-4FCF-9D55-7B8E7F157091}
    static constexpr GUID kFolderIdLocalAppData = {
        0xF1B32785u, 0x6FBAu, 0x4FCFu, {0x9Du, 0x55u, 0x7Bu, 0x8Eu, 0x7Fu, 0x15u, 0x70u, 0x91u}};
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
          if (SUCCEEDED(get_known(&kFolderIdLocalAppData, 0, nullptr, &known)) && known) {
            local_app_data.assign(known);
            task_free(known);
          }
        }
        FreeLibrary(ole32);
      }
      FreeLibrary(shell32);
    }
    const auto read_env = [](const wchar_t* name) -> std::wstring {
      std::wstring buf(1024, L'\0');
      const DWORD n = GetEnvironmentVariableW(name, buf.data(), static_cast<DWORD>(buf.size()));
      if (n > 0 && n < buf.size()) {
        buf.resize(n);
        return buf;
      }
      if (n >= buf.size() && n <= 32768) {
        buf.resize(n);
        const DWORD n2 = GetEnvironmentVariableW(name, buf.data(), n);
        if (n2 > 0 && n2 < n) {
          buf.resize(n2);
          return buf;
        }
      }
      return {};
    };
    if (local_app_data.empty()) local_app_data = read_env(L"LOCALAPPDATA");
    if (local_app_data.empty()) {
      std::wstring profile = read_env(L"USERPROFILE");
      if (!profile.empty()) {
        while (!profile.empty() && (profile.back() == L'\\' || profile.back() == L'/')) {
          profile.pop_back();
        }
        local_app_data = std::move(profile) + L"\\AppData\\Local";
      }
    }
    while (!local_app_data.empty() &&
           (local_app_data.back() == L'\\' || local_app_data.back() == L'/')) {
      local_app_data.pop_back();
    }
    if (local_app_data.empty()) {
      out_dir.clear();
      return false;
    }
    out_dir = local_app_data + L"\\Frontier Developments\\Elite Dangerous\\Options\\Bindings";
    return true;
  } catch (...) {
    out_dir.clear();
    return false;
  }
}

StatResult StatRegularFile(const std::wstring& path, DWORD& size_low, DWORD& size_high,
                           FILETIME& write_time) noexcept {
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) {
    const DWORD err = GetLastError();
    size_low = 0;
    size_high = 0;
    write_time = {};
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
      return StatResult::Missing;
    }
    return StatResult::TransientError;
  }
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    size_low = 0;
    size_high = 0;
    write_time = {};
    return StatResult::Missing;
  }
  size_low = info.nFileSizeLow;
  size_high = info.nFileSizeHigh;
  write_time = info.ftLastWriteTime;
  return StatResult::Exists;
}

StatResult StatDirectoryWriteTime(const std::wstring& path, FILETIME& write_time) noexcept {
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) {
    const DWORD err = GetLastError();
    write_time = {};
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
      return StatResult::Missing;
    }
    return StatResult::TransientError;
  }
  if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
    write_time = {};
    return StatResult::Missing;
  }
  write_time = info.ftLastWriteTime;
  return StatResult::Exists;
}

ReadFileStatus ReadConsistentFile(const std::wstring& path, std::size_t max_bytes,
                                  bool force_read, bool& stamp_exists, DWORD& stamp_size_low,
                                  DWORD& stamp_size_high, FILETIME& stamp_write_time,
                                  std::string& out_contents, bool commit_stamp = true) noexcept {
  try {
    DWORD size_low = 0, size_high = 0;
    FILETIME write_time{};
    const StatResult stat = StatRegularFile(path, size_low, size_high, write_time);
    if (stat == StatResult::TransientError) {
      return ReadFileStatus::TransientFailure;
    }
    if (stat == StatResult::Missing) {
      const bool changed = force_read || stamp_exists;
      if (commit_stamp) {
        stamp_exists = false;
        stamp_size_low = 0;
        stamp_size_high = 0;
        stamp_write_time = {};
      }
      out_contents.clear();
      return changed ? ReadFileStatus::Missing : ReadFileStatus::Unchanged;
    }
    if (size_high != 0 || size_low > max_bytes) {
      return ReadFileStatus::TransientFailure;
    }
    const bool same = !force_read && stamp_exists &&
                      stamp_size_low == size_low && stamp_size_high == size_high &&
                      stamp_write_time.dwLowDateTime == write_time.dwLowDateTime &&
                      stamp_write_time.dwHighDateTime == write_time.dwHighDateTime;
    if (same) return ReadFileStatus::Unchanged;

    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      return ReadFileStatus::TransientFailure;
    }
    BY_HANDLE_FILE_INFORMATION handle_info{};
    if (!GetFileInformationByHandle(file, &handle_info) ||
        handle_info.nFileSizeHigh != 0 || handle_info.nFileSizeLow > max_bytes ||
        handle_info.nFileSizeLow != size_low ||
        handle_info.ftLastWriteTime.dwLowDateTime != write_time.dwLowDateTime ||
        handle_info.ftLastWriteTime.dwHighDateTime != write_time.dwHighDateTime) {
      CloseHandle(file);
      return ReadFileStatus::TransientFailure;
    }
    const std::size_t expected_bytes = static_cast<std::size_t>(size_low);
    std::string contents;
    contents.reserve(expected_bytes);
    std::array<char, 8192> chunk{};
    DWORD read_bytes = 0;
    bool ok = true;
    bool overflow = false;
    for (;;) {
      if (!ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &read_bytes, nullptr)) {
        ok = false;
        break;
      }
      if (!read_bytes) break;
      if (contents.size() + read_bytes > max_bytes) {
        overflow = true;
        break;
      }
      contents.append(chunk.data(), read_bytes);
    }
    BY_HANDLE_FILE_INFORMATION post_handle{};
    const bool post_handle_ok = ok && !overflow && GetFileInformationByHandle(file, &post_handle) != 0;
    CloseHandle(file);

    DWORD after_size_low = 0, after_size_high = 0;
    FILETIME after_write_time{};
    const StatResult after_stat = StatRegularFile(path, after_size_low, after_size_high, after_write_time);
    const bool consistent = post_handle_ok && contents.size() == expected_bytes &&
        post_handle.nFileSizeHigh == 0 && post_handle.nFileSizeLow == size_low &&
        post_handle.ftLastWriteTime.dwLowDateTime == write_time.dwLowDateTime &&
        post_handle.ftLastWriteTime.dwHighDateTime == write_time.dwHighDateTime &&
        after_stat == StatResult::Exists && after_size_high == size_high && after_size_low == size_low &&
        after_write_time.dwLowDateTime == write_time.dwLowDateTime &&
        after_write_time.dwHighDateTime == write_time.dwHighDateTime;
    if (!consistent) {
      return ReadFileStatus::TransientFailure;
    }
    if (commit_stamp) {
      stamp_exists = true;
      stamp_size_low = size_low;
      stamp_size_high = size_high;
      stamp_write_time = write_time;
    }
    out_contents = std::move(contents);
    return ReadFileStatus::Loaded;
  } catch (...) {
    return ReadFileStatus::TransientFailure;
  }
}

bool ReadFilePrefix(const std::wstring& path, std::size_t max_bytes, std::string& out_prefix) noexcept {
  try {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::string buf(max_bytes, '\0');
    DWORD read_bytes = 0;
    const BOOL ok = ReadFile(file, buf.data(), static_cast<DWORD>(max_bytes), &read_bytes, nullptr);
    CloseHandle(file);
    if (!ok || read_bytes == 0) return false;
    buf.resize(read_bytes);
    out_prefix = std::move(buf);
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace

void BindingsTriggerWatcher::Configure(const std::wstring& game_directory,
                                       const std::wstring& user_bindings_override) noexcept {
  try {
    user_bindings_dir_.clear();
    control_schemes_dir_.clear();
    if (!user_bindings_override.empty()) {
      user_bindings_dir_ = user_bindings_override;
      while (!user_bindings_dir_.empty() &&
             (user_bindings_dir_.back() == L'\\' || user_bindings_dir_.back() == L'/')) {
        user_bindings_dir_.pop_back();
      }
    } else {
      ResolveDefaultUserBindingsDir(user_bindings_dir_);
    }
    if (!game_directory.empty()) {
      std::wstring base = game_directory;
      while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
      control_schemes_dir_ = std::move(base) + L"\\ControlSchemes";
    }
    user_dir_stamp_ = {};
    start_preset_stamp_ = {};
    preset_names_ = {};
    tracked_files_ = {};
    tracked_file_count_ = 0;
    parsed_sides_ = {};
    routing_ = {};
    mode_applied_ = false;
    initialized_ = false;
    bindings_loaded_ = false;
    pending_retry_ = false;
    vanished_retry_polls_ = 0;
  } catch (...) {
    initialized_ = false;
  }
}

bool BindingsTriggerWatcher::ResolvePresetPath(std::string_view preset_name,
                                               std::wstring& out_path) const noexcept {
  out_path.clear();
  if (!IsSafePresetName(preset_name)) return false;
  try {
    // Pass 1: Fast filename match in user Options\Bindings directory (picks highest version).
    if (!user_bindings_dir_.empty()) {
      WIN32_FIND_DATAW find_data{};
      const std::wstring pattern = user_bindings_dir_ + L"\\*.binds";
      FindHandleGuard find{FindFirstFileW(pattern.c_str(), &find_data)};
      if (find.handle != INVALID_HANDLE_VALUE) {
        BindsFileVersion best_ver{};
        std::wstring best_file;
        do {
          if ((find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
          const std::string utf8_name = WideToUtf8(find_data.cFileName);
          if (utf8_name.empty()) continue;
          const BindsFileVersion ver = MatchPresetBindsFilename(preset_name, utf8_name);
          if (BetterPresetBindsVersion(ver, best_ver)) {
            best_ver = ver;
            best_file = user_bindings_dir_ + L"\\" + find_data.cFileName;
          }
        } while (FindNextFileW(find.handle, &find_data));
        if (best_ver.matches && !best_file.empty()) {
          out_path = std::move(best_file);
          return true;
        }
      }
    }

    // Pass 2: Stock preset in <GameDir>\ControlSchemes\<preset_name>.binds.
    if (!control_schemes_dir_.empty()) {
      const std::wstring wide_name = Utf8ToWide(preset_name);
      if (!wide_name.empty()) {
        const std::wstring candidate = control_schemes_dir_ + L"\\" + wide_name + L".binds";
        DWORD lo = 0, hi = 0;
        FILETIME ft{};
        if (StatRegularFile(candidate, lo, hi, ft) == StatResult::Exists) {
          out_path = candidate;
          return true;
        }
      }
    }

    // Pass 3: Fallback scan of user *.binds <Root PresetName="..."> headers for renamed files.
    if (!user_bindings_dir_.empty()) {
      WIN32_FIND_DATAW find_data{};
      const std::wstring pattern = user_bindings_dir_ + L"\\*.binds";
      FindHandleGuard find{FindFirstFileW(pattern.c_str(), &find_data)};
      if (find.handle != INVALID_HANDLE_VALUE) {
        BindsFileVersion best_ver{};
        std::wstring best_file;
        do {
          if ((find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
          const std::wstring full = user_bindings_dir_ + L"\\" + find_data.cFileName;
          std::string prefix;
          if (!ReadFilePrefix(full, kRootHeaderProbeBytes, prefix)) continue;
          std::array<char, kPresetNameCapacity> root_name{};
          BindsFileVersion ver{};
          if (ParseBindsRootHeader(prefix, root_name, ver) &&
              AsciiEqualsIgnoreCase(std::string_view(root_name.data()), preset_name) &&
              BetterPresetBindsVersion(ver, best_ver)) {
            best_ver = ver;
            best_file = full;
          }
        } while (FindNextFileW(find.handle, &find_data));
        if (best_ver.matches && !best_file.empty()) {
          out_path = std::move(best_file);
          return true;
        }
      }
    }
    return false;
  } catch (...) {
    out_path.clear();
    return false;
  }
}

void BindingsTriggerWatcher::RebuildTrackedFiles() noexcept {
  try {
    std::array<TrackedBindsFile, 3> next{};
    std::size_t next_count = 0;
    const auto add_category = [&](std::string_view preset_name, std::uint8_t cat_bit) {
      std::wstring path;
      if (!ResolvePresetPath(preset_name, path) || path.empty()) return;
      for (std::size_t i = 0; i < next_count; ++i) {
        if (SamePathIgnoreCase(next[i].path, path)) {
          next[i].category_mask |= cat_bit;
          return;
        }
      }
      if (next_count < next.size()) {
        next[next_count].path = std::move(path);
        next[next_count].category_mask = cat_bit;
        ++next_count;
      }
    };
    add_category(preset_names_.Ship(), kBindsCategoryShip);
    add_category(preset_names_.Srv(), kBindsCategorySrv);
    add_category(preset_names_.OnFoot(), kBindsCategoryOnFoot);

    // Preserve previous file stamps only when both path and category_mask match,
    // so an unchanged menu exit performs zero XML re-reads while any preset change
    // triggers a clean re-parse.
    for (std::size_t i = 0; i < next_count; ++i) {
      for (std::size_t j = 0; j < tracked_file_count_; ++j) {
        if (SamePathIgnoreCase(next[i].path, tracked_files_[j].path) &&
            next[i].category_mask == tracked_files_[j].category_mask) {
          next[i].stamp = tracked_files_[j].stamp;
          break;
        }
      }
    }
    tracked_files_ = std::move(next);
    tracked_file_count_ = next_count;
  } catch (...) {
    tracked_files_ = {};
    tracked_file_count_ = 0;
  }
}

bool BindingsTriggerWatcher::Refresh(TriggerHandedness mode, bool force_resolve) noexcept {
  const TriggerRouting prev_routing = routing_;
  const TriggerHandedness prev_mode = last_mode_;
  const bool prev_loaded = bindings_loaded_;
  const bool prev_applied = mode_applied_;

  if (mode != TriggerHandedness::Auto) {
    last_mode_ = mode;
    routing_ = ResolveTriggerRouting(mode, {});
    bindings_loaded_ = false;
    pending_retry_ = false;
    vanished_retry_polls_ = 0;
    initialized_ = false;
    mode_applied_ = true;
    return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
           prev_loaded != bindings_loaded_;
  }

  last_mode_ = TriggerHandedness::Auto;
  mode_applied_ = true;

  if (user_bindings_dir_.empty()) {
    parsed_sides_ = {};
    routing_ = {};
    bindings_loaded_ = false;
    pending_retry_ = false;
    vanished_retry_polls_ = 0;
    initialized_ = true;
    return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
           prev_loaded != bindings_loaded_;
  }

  try {
    FILETIME dir_write_time{};
    const StatResult dir_stat = StatDirectoryWriteTime(user_bindings_dir_, dir_write_time);
    if (dir_stat == StatResult::TransientError) {
      pending_retry_ = true;
      routing_ = ResolveTriggerRouting(TriggerHandedness::Auto, parsed_sides_);
      return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
             prev_loaded != bindings_loaded_;
    }
    const bool dir_exists = (dir_stat == StatResult::Exists);
    const bool dir_changed = !initialized_ || dir_exists != user_dir_stamp_.exists ||
                             dir_write_time.dwLowDateTime != user_dir_stamp_.write_time.dwLowDateTime ||
                             dir_write_time.dwHighDateTime != user_dir_stamp_.write_time.dwHighDateTime;

    const std::wstring start_path = user_bindings_dir_ + L"\\StartPreset.4.start";
    std::string start_text;
    const bool force_start_read = !initialized_;
    const ReadFileStatus start_status = ReadConsistentFile(
        start_path, kMaxStartPresetBytes, force_start_read,
        start_preset_stamp_.exists, start_preset_stamp_.size_low,
        start_preset_stamp_.size_high, start_preset_stamp_.write_time,
        start_text, true);

    if (start_status == ReadFileStatus::TransientFailure) {
      pending_retry_ = true;
      routing_ = ResolveTriggerRouting(TriggerHandedness::Auto, parsed_sides_);
      return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
             prev_loaded != bindings_loaded_;
    }

    if (start_status == ReadFileStatus::Missing) {
      preset_names_ = {};
      tracked_files_ = {};
      tracked_file_count_ = 0;
      parsed_sides_ = {};
      routing_ = {};
      bindings_loaded_ = false;
      pending_retry_ = false;
      vanished_retry_polls_ = 0;
      user_dir_stamp_ = {dir_exists, 0, 0, dir_write_time};
      initialized_ = true;
      return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
             prev_loaded != bindings_loaded_;
    }

    bool need_resolve = !initialized_ || force_resolve || pending_retry_ || dir_changed ||
                        (vanished_retry_polls_ > 0);
    if (vanished_retry_polls_ > 0) --vanished_retry_polls_;
    if (start_status == ReadFileStatus::Loaded) {
      preset_names_ = ParseStartPresetText(start_text);
      need_resolve = true;
    }

    bool files_changed = !initialized_ || pending_retry_ || (start_status == ReadFileStatus::Loaded);
    if (need_resolve) {
      const std::size_t old_count = tracked_file_count_;
      std::array<std::wstring, 3> old_paths{};
      std::array<std::uint8_t, 3> old_masks{};
      for (std::size_t i = 0; i < old_count; ++i) {
        old_paths[i] = tracked_files_[i].path;
        old_masks[i] = tracked_files_[i].category_mask;
      }
      RebuildTrackedFiles();
      if (tracked_file_count_ != old_count) {
        files_changed = true;
      } else {
        for (std::size_t i = 0; i < tracked_file_count_; ++i) {
          if (!SamePathIgnoreCase(tracked_files_[i].path, old_paths[i]) ||
              tracked_files_[i].category_mask != old_masks[i]) {
            files_changed = true;
            break;
          }
        }
      }
      if (tracked_file_count_ == 0 && old_count > 0 && preset_names_.Valid()) {
        // Active preset file vanished (e.g. atomic replace/version upgrade); retry
        // directory resolution across the next several polls even within coarse mtime.
        vanished_retry_polls_ = 10;
      } else if (tracked_file_count_ > 0) {
        vanished_retry_polls_ = 0;
      }
    }

    // Cheap stat check across active .binds files when not already marked dirty.
    if (!files_changed) {
      for (std::size_t i = 0; i < tracked_file_count_; ++i) {
        DWORD lo = 0, hi = 0;
        FILETIME ft{};
        const StatResult stat = StatRegularFile(tracked_files_[i].path, lo, hi, ft);
        if (stat == StatResult::TransientError) {
          pending_retry_ = true;
          routing_ = ResolveTriggerRouting(TriggerHandedness::Auto, parsed_sides_);
          return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
                 prev_loaded != bindings_loaded_;
        }
        const bool exists = (stat == StatResult::Exists);
        const auto& st = tracked_files_[i].stamp;
        if (exists != st.exists || lo != st.size_low || hi != st.size_high ||
            ft.dwLowDateTime != st.write_time.dwLowDateTime ||
            ft.dwHighDateTime != st.write_time.dwHighDateTime) {
          files_changed = true;
          if (!exists && !need_resolve) {
            const std::size_t before = tracked_file_count_;
            RebuildTrackedFiles();
            if (tracked_file_count_ == 0 && before > 0 && preset_names_.Valid()) {
              vanished_retry_polls_ = 10;
            }
          }
          break;
        }
      }
    }

    if (files_changed) {
      ParsedBindingSides fresh_sides{};
      std::array<FileStamp, 3> fresh_stamps{};
      bool parsed_any = false;
      for (std::size_t i = 0; i < tracked_file_count_; ++i) {
        std::string xml;
        FileStamp st = tracked_files_[i].stamp;
        const ReadFileStatus status = ReadConsistentFile(
            tracked_files_[i].path, kMaxBindsBytes, true,
            st.exists, st.size_low, st.size_high, st.write_time,
            xml, true);
        if (status == ReadFileStatus::TransientFailure) {
          pending_retry_ = true;
          routing_ = ResolveTriggerRouting(TriggerHandedness::Auto, parsed_sides_);
          return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
                 prev_loaded != bindings_loaded_;
        }
        if (status == ReadFileStatus::Loaded) {
          if (ParseBindsXmlSides(xml, fresh_sides, tracked_files_[i].category_mask)) {
            parsed_any = true;
          }
        } else if (status == ReadFileStatus::Missing && preset_names_.Valid()) {
          vanished_retry_polls_ = 10;
        }
        fresh_stamps[i] = st;
      }
      for (std::size_t i = 0; i < tracked_file_count_; ++i) {
        tracked_files_[i].stamp = fresh_stamps[i];
      }
      parsed_sides_ = fresh_sides;
      bindings_loaded_ = parsed_any;
      pending_retry_ = false;
      initialized_ = true;
    }

    user_dir_stamp_ = {dir_exists, 0, 0, dir_write_time};
    routing_ = ResolveTriggerRouting(TriggerHandedness::Auto, parsed_sides_);
    return !prev_applied || prev_mode != last_mode_ || prev_routing != routing_ ||
           prev_loaded != bindings_loaded_;
  } catch (...) {
    pending_retry_ = true;
    return false;
  }
}

}  // namespace edtrace
