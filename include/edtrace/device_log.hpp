#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace edtrace {
inline constexpr wchar_t detail_marker[] = L"\\detailed-devices.enable";

inline bool DetailedDeviceLogging(const std::wstring& directory) {
  WIN32_FILE_ATTRIBUTE_DATA info{};
  if ((GetFileAttributesW(directory.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) ||
      !GetFileAttributesExW((directory + detail_marker).c_str(), GetFileExInfoStandard, &info) ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return false;
  FILETIME now{};
  GetSystemTimeAsFileTime(&now);
  auto ticks = [](FILETIME t) { return (ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
  return ticks(now) - ticks(info.ftLastWriteTime) < 24ULL * 60 * 60 * 10000000;
}

// Only append to ordinary, unshared log files. Keep one previous segment.
inline bool AppendDeviceLog(const std::wstring& path, std::string_view header, std::string_view line) {
  constexpr DWORD limit = 256 * 1024;
  if (header.size() + line.size() > limit) return false;
  const auto backup = path + L".1";
  for (int attempt = 0; attempt < 2; ++attempt) {
    const HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, attempt ? CREATE_NEW : OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
      CloseHandle(file);
      return false;
    }
    if (info.nFileSizeHigh || info.nFileSizeLow + line.size() > limit) {
      CloseHandle(file);
      if (attempt || !MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
      continue;
    }
    auto write = [file](std::string_view text) {
      DWORD written = 0;
      return WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
    };
    const bool ok = (info.nFileSizeLow || header.empty() || write(header)) && write(line);
    CloseHandle(file);
    return ok;
  }
  return false;
}
}
