#include "edtrace/session_retention.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace edtrace {
namespace {
constexpr std::size_t retained_inactive_sessions = 4;
constexpr DWORD special_entry = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT;
constexpr wchar_t instance_file[] = L"process-instance.txt";
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using Search = std::unique_ptr<void, decltype(&FindClose)>;

bool ReadNumber(std::wstring_view text, ULONGLONG& number) {
  if (text.empty()) return false;
  number = 0;
  for (const auto character : text) {
    if (character < L'0' || character > L'9') return false;
    const auto digit = static_cast<unsigned>(character - L'0');
    if (number > (std::numeric_limits<ULONGLONG>::max() - digit) / 10) return false;
    number = number * 10 + digit;
  }
  return number != 0;
}

bool ReadFixedDigits(std::wstring_view text, WORD& value) {
  if (text.empty()) return false;
  ULONGLONG parsed = 0;
  for (const auto character : text) {
    if (character < L'0' || character > L'9') return false;
    parsed = parsed * 10 + static_cast<unsigned>(character - L'0');
  }
  if (parsed > std::numeric_limits<WORD>::max()) return false;
  value = static_cast<WORD>(parsed);
  return true;
}

bool ParseTimestampedSession(std::wstring_view name, DWORD& pid, ULONGLONG& started, ULONGLONG& sequence) {
  // Format: YYYY-MM-DD_HH-MM-SS_pid<PID>[_<SEQ>]
  if (name.size() < 24 || name[4] != L'-' || name[7] != L'-' || name[10] != L'_' ||
      name[13] != L'-' || name[16] != L'-' || name.substr(19, 4) != L"_pid")
    return false;
  SYSTEMTIME local{};
  if (!ReadFixedDigits(name.substr(0, 4), local.wYear) ||
      !ReadFixedDigits(name.substr(5, 2), local.wMonth) ||
      !ReadFixedDigits(name.substr(8, 2), local.wDay) ||
      !ReadFixedDigits(name.substr(11, 2), local.wHour) ||
      !ReadFixedDigits(name.substr(14, 2), local.wMinute) ||
      !ReadFixedDigits(name.substr(17, 2), local.wSecond))
    return false;
  if (local.wYear < 1601 || local.wYear > 9999 || local.wMonth < 1 || local.wMonth > 12 ||
      local.wDay < 1 || local.wDay > 31 || local.wHour > 23 || local.wMinute > 59 || local.wSecond > 59)
    return false;
  FILETIME local_ft{};
  if (!SystemTimeToFileTime(&local, &local_ft)) return false;

  const auto tail = name.substr(23);
  const auto suffix = tail.find(L'_');
  const auto pid_part = suffix == tail.npos ? tail : tail.substr(0, suffix);
  ULONGLONG parsed_pid = 0;
  if (pid_part.empty() || pid_part[0] == L'0' || !ReadNumber(pid_part, parsed_pid) ||
      parsed_pid > std::numeric_limits<DWORD>::max())
    return false;

  ULONGLONG parsed_seq = 0;
  if (suffix != tail.npos) {
    const auto seq_part = tail.substr(suffix + 1);
    if (seq_part.empty() || seq_part[0] == L'0' || !ReadNumber(seq_part, parsed_seq) || parsed_seq < 2)
      return false;
  }

  FILETIME utc_ft{};
  SYSTEMTIME utc{};
  if (!(TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) && SystemTimeToFileTime(&utc, &utc_ft)) &&
      !LocalFileTimeToFileTime(&local_ft, &utc_ft)) {
    utc_ft = local_ft;
  }
  const ULONGLONG ticks = (static_cast<ULONGLONG>(utc_ft.dwHighDateTime) << 32) | utc_ft.dwLowDateTime;
  if (!ticks) return false;
  pid = static_cast<DWORD>(parsed_pid);
  started = ticks;
  sequence = parsed_seq;
  return true;
}

bool ParseSessionName(std::wstring_view name, DWORD& pid, ULONGLONG& started, ULONGLONG& sequence) {
  if (ParseTimestampedSession(name, pid, started, sequence)) return true;
  const auto divider = name.find(L'-');
  ULONGLONG parsed_pid = 0, parsed_started = 0;
  if (divider == name.npos || !ReadNumber(name.substr(0, divider), parsed_pid) ||
      parsed_pid > std::numeric_limits<DWORD>::max() || !ReadNumber(name.substr(divider + 1), parsed_started))
    return false;
  pid = static_cast<DWORD>(parsed_pid);
  started = parsed_started;
  sequence = 0;
  return true;
}

struct Session {
  std::wstring name;
  DWORD pid;
  ULONGLONG started;
  ULONGLONG sequence;
  Handle directory;
};

ULONGLONG ProcessInstance(HANDLE process) {
  FILETIME created{}, exited{}, kernel{}, user{};
  if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
  return (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

ULONGLONG ReadInstance(const std::wstring& path) {
  Handle file(CreateFileW((path + L"\\" + instance_file).c_str(), GENERIC_READ,
                         FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr), CloseHandle);
  if (file.get() == INVALID_HANDLE_VALUE) { file.release(); return 0; }
  BY_HANDLE_FILE_INFORMATION info{};
  std::array<wchar_t, 21> text{};
  DWORD read = 0;
  if (!GetFileInformationByHandle(file.get(), &info) || (info.dwFileAttributes & special_entry) ||
      !ReadFile(file.get(), text.data(), sizeof(text), &read, nullptr) ||
      read != 20 * sizeof(wchar_t)) return 0;
  ULONGLONG result = 0;
  return ReadNumber({text.data(), read / sizeof(wchar_t)}, result) ? result : 0;
}

void WriteInstance(const std::wstring& path) {
  const auto created = ProcessInstance(GetCurrentProcess());
  if (!created) return;
  auto text = std::to_wstring(created);
  text.insert(0, 20 - text.size(), L'0');
  Handle file(CreateFileW((path + L"\\" + instance_file).c_str(), GENERIC_WRITE,
                         FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr), CloseHandle);
  if (file.get() == INVALID_HANDLE_VALUE) { file.release(); return; }
  DWORD written = 0;
  const auto size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
  if (!WriteFile(file.get(), text.data(), size, &written, nullptr) || written != size) {
    file.reset();
    DeleteFileW((path + L"\\" + instance_file).c_str());
  }
}

bool IsInactive(const Session& session, const std::wstring& path) {
  const auto raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, session.pid);
  if (!raw) return GetLastError() == ERROR_INVALID_PARAMETER;
  const Handle process(raw, CloseHandle);
  if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) return true;

  const auto recorded = ReadInstance(path);
  const auto actual = ProcessInstance(process.get());
  // A process creation value is stable for its lifetime. A session's wall
  // clock timestamp cannot establish PID reuse after a clock correction.
  return recorded && actual && recorded != actual;
}

bool IsSessionLog(std::wstring_view name, const std::wstring& pid) {
  if (name == L"restoration-status.json" || name == L"controller-routing.log" || name == L"controller-routing.log.1" ||
      name == L"macos-haptics-status.json" ||
      name == L"native-gain-" + pid + L".jsonl") return true;

  constexpr std::wstring_view mac_prefix = L"macos-haptics-status-", mac_suffix = L".json";
  if (name.size() > mac_prefix.size() + mac_suffix.size() && name.substr(0, mac_prefix.size()) == mac_prefix &&
      name.substr(name.size() - mac_suffix.size()) == mac_suffix) {
    ULONGLONG attempt;
    return ReadNumber(name.substr(mac_prefix.size(), name.size() - mac_prefix.size() - mac_suffix.size()), attempt);
  }

  for (const auto prefix : {L"onfoot-events-", L"authored-trigger-"}) {
    const std::wstring stem = prefix + pid + L"-";
    constexpr std::wstring_view suffix = L".jsonl";
    if (name.size() <= stem.size() + suffix.size() || name.substr(0, stem.size()) != stem ||
        name.substr(name.size() - suffix.size()) != suffix) continue;
    ULONGLONG stamp;
    return ReadNumber(name.substr(stem.size(), name.size() - stem.size() - suffix.size()), stamp);
  }
  return false;
}

Handle OpenDirectory(const std::wstring& path, bool remove = false) {
  // Pin the directory while using paths below it. A redirected directory is
  // never a cleanup target.
  const auto raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_LIST_DIRECTORY | (remove ? DELETE : 0),
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  Handle directory(raw == INVALID_HANDLE_VALUE ? nullptr : raw, CloseHandle);
  BY_HANDLE_FILE_INFORMATION info{};
  if (directory && (!GetFileInformationByHandle(directory.get(), &info) ||
                    (info.dwFileAttributes & special_entry) != FILE_ATTRIBUTE_DIRECTORY)) directory.reset();
  return directory;
}

template <typename Visit>
bool EachRegularFile(HANDLE directory, Visit visit) {
  alignas(FILE_ID_BOTH_DIR_INFO) std::array<BYTE,4096> buffer{};
  auto kind = FileIdBothDirectoryRestartInfo;
  while (GetFileInformationByHandleEx(directory,kind,buffer.data(),static_cast<DWORD>(buffer.size()))) {
    kind = FileIdBothDirectoryInfo;
    std::size_t offset = 0;
    for (;;) {
      constexpr auto head = offsetof(FILE_ID_BOTH_DIR_INFO,FileName);
      if (offset > buffer.size()-head) return false;
      const auto& entry = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer.data()+offset);
      if (entry.FileNameLength % sizeof(wchar_t) || entry.FileNameLength > buffer.size()-offset-head) return false;
      if (!(entry.FileAttributes & special_entry) &&
          !visit(std::wstring_view(entry.FileName,entry.FileNameLength/sizeof(wchar_t)))) return true;
      if (!entry.NextEntryOffset) break;
      if (entry.NextEntryOffset < head+entry.FileNameLength ||
          entry.NextEntryOffset > buffer.size()-offset ||
          entry.NextEntryOffset % alignof(FILE_ID_BOTH_DIR_INFO)) return false;
      offset += entry.NextEntryOffset;
    }
  }
  return GetLastError() == ERROR_NO_MORE_FILES;
}

bool HasSessionLog(HANDLE directory, DWORD pid) {
  bool found = false;
  EachRegularFile(directory,[&](std::wstring_view name) {
    found = IsSessionLog(name,std::to_wstring(pid));
    return !found;
  });
  return found;
}

void RemoveSession(const std::wstring& path, Session& session) {
  if (!session.directory || !HasSessionLog(session.directory.get(),session.pid) || !IsInactive(session,path)) return;
  const auto pid_text = std::to_wstring(session.pid);
  std::vector<std::wstring> logs;
  if (!EachRegularFile(session.directory.get(),[&](std::wstring_view name) {
    if (IsSessionLog(name,pid_text) || name == instance_file)
      logs.emplace_back(name);
    return true;
  })) return;
  for (const auto& name : logs) DeleteFileW((path + L"\\" + name).c_str());
  // Delete the pinned instance. A path-based removal after closing its handle
  // could remove a directory swapped into the same name.
  FILE_DISPOSITION_INFO disposition{TRUE};
  SetFileInformationByHandle(session.directory.get(), FileDispositionInfo, &disposition, sizeof(disposition));
}
}  // namespace

std::wstring FormatDiagnosticSessionName(DWORD pid, const SYSTEMTIME& local_time, unsigned sequence) {
  wchar_t prefix[32]{};
  std::swprintf(prefix, sizeof(prefix) / sizeof(prefix[0]),
                L"%04u-%02u-%02u_%02u-%02u-%02u_pid",
                static_cast<unsigned>(local_time.wYear),
                static_cast<unsigned>(local_time.wMonth),
                static_cast<unsigned>(local_time.wDay),
                static_cast<unsigned>(local_time.wHour),
                static_cast<unsigned>(local_time.wMinute),
                static_cast<unsigned>(local_time.wSecond));
  std::wstring name = std::wstring(prefix) + std::to_wstring(pid);
  if (sequence >= 2) name += L"_" + std::to_wstring(sequence);
  return name;
}

void PruneDiagnosticSessions(const std::wstring& root, std::wstring_view current_session) noexcept {
  try {
    const auto directory = OpenDirectory(root);
    if (!directory) return;
    {
      const auto current_path = root + L"\\" + std::wstring(current_session);
      const auto current = OpenDirectory(current_path);
      if (current) WriteInstance(current_path);
    }
    WIN32_FIND_DATAW entry{};
    const auto raw = FindFirstFileW((root + L"\\*").c_str(), &entry);
    if (raw == INVALID_HANDLE_VALUE) return;
    std::vector<Session> sessions;
    {
      const Search search(raw, FindClose);
      do {
        if ((entry.dwFileAttributes & special_entry) != FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring_view name(entry.cFileName);
        if (name == current_session) continue;
        DWORD pid = 0;
        ULONGLONG started = 0, sequence = 0;
        if (!ParseSessionName(name, pid, started, sequence)) continue;
        const auto path = root + L"\\" + std::wstring(name);
        Session session{std::wstring(name), pid, started, sequence, OpenDirectory(path,true)};
        if (session.directory && HasSessionLog(session.directory.get(), session.pid) && IsInactive(session, path))
          sessions.push_back(std::move(session));
      } while (FindNextFileW(search.get(), &entry));
      if (GetLastError() != ERROR_NO_MORE_FILES) return;
    }
    std::sort(sessions.begin(), sessions.end(), [](const Session& a, const Session& b) {
      if (a.started != b.started) return a.started > b.started;
      if (a.sequence != b.sequence) return a.sequence > b.sequence;
      return a.name > b.name;
    });
    for (std::size_t i = retained_inactive_sessions; i < sessions.size(); ++i) {
      RemoveSession(root + L"\\" + sessions[i].name, sessions[i]);
    }
  } catch (...) {
    // Diagnostics cleanup must never prevent haptics startup.
  }
}
}  // namespace edtrace
