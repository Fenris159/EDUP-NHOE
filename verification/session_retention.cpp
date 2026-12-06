#include "edtrace/session_retention.hpp"

#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {
namespace fs = std::filesystem;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  std::exit(1);
}

void Write(const fs::path& file) {
  fs::create_directories(file.parent_path());
  std::ofstream out(file);
  out << "fixture";
  out.close();
  Check(static_cast<bool>(out), "create fixture file");
}
}

int wmain(int argc, wchar_t** argv) {
  Check(argc == 2, "owned fixture root required");
  const fs::path root(argv[1]);
  const auto pid = std::to_wstring(GetCurrentProcessId());
  const auto current = pid + L"-1";
  const auto live = pid + L"-18446744073709551615";
  const auto old_reused_pid = root / (pid + L"-2");
  const auto status = L"restoration-status.json";
  Write(root / current / status);
  Write(root / live / status);
  Write(old_reused_pid / status);
  Write(old_reused_pid / L"controller-routing.log");
  Write(old_reused_pid / L"macos-haptics-status.json");
  Write(old_reused_pid / L"macos-haptics-status-1.json");
  Write(old_reused_pid / (L"native-gain-" + pid + L".jsonl"));
  Write(old_reused_pid / (L"onfoot-events-" + pid + L"-4.jsonl"));
  Write(old_reused_pid / (L"authored-trigger-" + pid + L"-5.jsonl"));
  for (unsigned stamp = 1000; stamp < 1080; ++stamp)
    Write(old_reused_pid / (L"authored-trigger-" + pid + L"-" + std::to_wstring(stamp) + L".jsonl"));
  {
    std::ofstream instance(old_reused_pid / L"process-instance.txt", std::ios::binary);
    const std::wstring marker = L"00000000000000000001";
    instance.write(reinterpret_cast<const char*>(marker.data()), marker.size() * sizeof(wchar_t));
  }
  const auto legacy_live = root / (pid + L"-3");
  Write(legacy_live / status);
  {
    std::ofstream partial(legacy_live / L"process-instance.txt",std::ios::binary);
    partial.write(reinterpret_cast<const char*>(L"1"),sizeof(wchar_t));
  }
  const auto unmarked_live = root / (pid + L"-5");
  Write(unmarked_live / status);

  // The highest possible DWORD is never an allocated Windows process ID.
  for (int stamp = 10; stamp <= 15; ++stamp) {
    Write(root / (L"4294967295-" + std::to_wstring(stamp)) / status);
  }
  const auto user_data = root / L"4294967295-10";
  Write(user_data / L"saved.txt");
  Write(user_data / L"nested" / status);
  Write(user_data / L"onfoot-events-4294967295-backup.jsonl");
  const auto foreign_folder = root / L"4294967296-9";
  Write(foreign_folder / status);
  for (int stamp = 100; stamp <= 104; ++stamp)
    Write(root / (L"4294967295-" + std::to_wstring(stamp)) / L"saved.txt");
  const auto empty_folder = root / L"4294967295-200";
  fs::create_directories(empty_folder);

  edtrace::PruneDiagnosticSessions(root.native(), current);

  Check(fs::exists(root / current / status), "current session is preserved");
  Check(fs::exists(root / live / status), "other live session is preserved");
  Check(!fs::exists(old_reused_pid), "old logs are removed after PID reuse");
  Check(fs::exists(legacy_live / status) && fs::exists(unmarked_live / status),
        "a live PID with absent or partial identity is preserved despite an earlier session timestamp");
  Check(!fs::exists(root / L"4294967295-11"), "old inactive session is removed");
  for (int stamp = 12; stamp <= 15; ++stamp) {
    Check(fs::exists(root / (L"4294967295-" + std::to_wstring(stamp)) / status),
          "four newest inactive sessions are preserved");
  }
  Check(!fs::exists(user_data / status), "old mod log is removed beside user files");
  Check(fs::exists(user_data / L"saved.txt") && fs::exists(user_data / L"nested" / status) &&
        fs::exists(user_data / L"onfoot-events-4294967295-backup.jsonl"), "unrecognized files and subdirectories are preserved");
  Check(fs::exists(foreign_folder / status), "out-of-range PID is ignored");
  Check(fs::exists(empty_folder), "an unrelated empty PID-shaped folder is preserved");
  const auto rollback_live = root / (pid + L"-4");
  Write(rollback_live / status);
  fs::copy_file(root / current / L"process-instance.txt", rollback_live / L"process-instance.txt");
  edtrace::PruneDiagnosticSessions(root.native(), current);
  Check(fs::exists(rollback_live / status), "a live process instance survives a session clock rollback");

  // Timestamp-first format (YYYY-MM-DD_HH-MM-SS_pid<PID>[_<SEQ>]) formatting, sorting,
  // legacy-vs-new mixed pruning, and strict rejection of malformed names.
  const fs::path ts_root = root / L"timestamped";
  fs::create_directories(ts_root);
  SYSTEMTIME sample{};
  sample.wYear = 2026; sample.wMonth = 12; sample.wDay = 6;
  sample.wHour = 3; sample.wMinute = 5; sample.wSecond = 9;
  const auto formatted = edtrace::FormatDiagnosticSessionName(6480, sample);
  Check(formatted == L"2026-12-06_03-05-09_pid6480", "timestamped folder name uses zero-padded date, time, and pid");
  Check(edtrace::FormatDiagnosticSessionName(6480, sample, 2) == L"2026-12-06_03-05-09_pid6480_2",
        "collision sequence suffix appends cleanly when sequence >= 2");
  Check(edtrace::FormatDiagnosticSessionName(6480, sample, 1) == formatted,
        "sequence 1 omits collision suffix");

  const auto ts_current = edtrace::FormatDiagnosticSessionName(GetCurrentProcessId(), sample);
  Write(ts_root / ts_current / status);
  // Mix 2 older legacy folders (2025) + 4 newer timestamped folders (2026) + collision suffixes.
  Write(ts_root / L"4294967295-133800000000000000" / status);
  Write(ts_root / L"4294967295-133900000000000000" / status);
  Write(ts_root / L"2026-01-01_00-00-00_pid4294967295" / status);
  Write(ts_root / L"2026-06-15_12-30-00_pid4294967295" / status);
  Write(ts_root / L"2026-06-15_12-30-00_pid4294967295_2" / status);
  Write(ts_root / L"2026-06-15_12-30-00_pid4294967295_10" / status);
  Write(ts_root / L"2026-06-15_12-30-00_pid4294967295_3" / status);
  // Malformed timestamped names must be ignored as foreign folders.
  const auto bad_date = ts_root / L"2026-02-31_12-00-00_pid4294967295";
  const auto bad_seq = ts_root / L"2026-01-01_00-00-00_pid4294967295_1";
  const auto bad_pid = ts_root / L"2026-01-01_00-00-00_pid04294967295";
  const auto bad_extra = ts_root / L"2026-01-01_00-00-00_pid4294967295_backup";
  Write(bad_date / status);
  Write(bad_seq / status);
  Write(bad_pid / status);
  Write(bad_extra / status);

  edtrace::PruneDiagnosticSessions(ts_root.native(), ts_current);

  Check(fs::exists(ts_root / ts_current / status), "timestamped current session is preserved");
  Check(!fs::exists(ts_root / L"4294967295-133800000000000000"), "older legacy folder is pruned against newer timestamped folders");
  Check(!fs::exists(ts_root / L"4294967295-133900000000000000"), "second older legacy folder is pruned against newer timestamped folders");
  Check(!fs::exists(ts_root / L"2026-01-01_00-00-00_pid4294967295"), "fifth-oldest timestamped inactive folder is pruned");
  // The four newest inactive sessions are 2026-06-15_12-30-00 base + _2 + _3 + _10 (numeric sequence order).
  Check(fs::exists(ts_root / L"2026-06-15_12-30-00_pid4294967295" / status) &&
        fs::exists(ts_root / L"2026-06-15_12-30-00_pid4294967295_2" / status) &&
        fs::exists(ts_root / L"2026-06-15_12-30-00_pid4294967295_3" / status) &&
        fs::exists(ts_root / L"2026-06-15_12-30-00_pid4294967295_10" / status),
        "four newest timestamped sessions (including numeric collision suffixes) are preserved");
  Check(fs::exists(bad_date / status) && fs::exists(bad_seq / status) &&
        fs::exists(bad_pid / status) && fs::exists(bad_extra / status),
        "malformed timestamped folders are left untouched");
  return 0;
}
