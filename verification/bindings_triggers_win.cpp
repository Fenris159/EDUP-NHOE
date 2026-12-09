#include "edtrace/bindings_triggers_win.hpp"

#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    ++g_failures;
  }
}

bool WriteTextFile(const std::wstring& path, std::string_view text, ULONGLONG bump_filetime_100ns = 0) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  const BOOL ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                  written == text.size();
  if (ok && bump_filetime_100ns != 0) {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    const ULONGLONG raw = (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const ULONGLONG next = raw + bump_filetime_100ns;
    ft.dwLowDateTime = static_cast<DWORD>(next & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(next >> 32);
    SetFileTime(file, nullptr, nullptr, &ft);
  }
  CloseHandle(file);
  return ok;
}

const char* kRightHandedBinds =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
    "<Root PresetName=\"ControlPad\" MajorVersion=\"4\" MinorVersion=\"2\">\n"
    "  <PrimaryFire><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></PrimaryFire>\n"
    "  <BuggyPrimaryFireButton><Primary Device=\"GamePad\" Key=\"GamePad_RBumper\" /></BuggyPrimaryFireButton>\n"
    "  <BuggySecondaryFireButton><Primary Device=\"GamePad\" Key=\"GamePad_LBumper\" /></BuggySecondaryFireButton>\n"
    "  <HumanoidPrimaryFireButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></HumanoidPrimaryFireButton>\n"
    "  <HumanoidZoomButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_LTrigger\" /></HumanoidZoomButton>\n"
    "  <HumanoidThrowGrenadeButton><Primary Device=\"GamePad\" Key=\"GamePad_RBumper\" /></HumanoidThrowGrenadeButton>\n"
    "  <HumanoidMeleeButton><Primary Device=\"GamePad\" Key=\"GamePad_RThumb\" /></HumanoidMeleeButton>\n"
    "  <HumanoidReloadButton><Primary Device=\"GamePad\" Key=\"GamePad_FaceLeft\" /></HumanoidReloadButton>\n"
    "</Root>\n";

const char* kSouthpawOnFootBinds =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
    "<Root PresetName=\"Custom\" MajorVersion=\"4\" MinorVersion=\"2\">\n"
    "  <PrimaryFire><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></PrimaryFire>\n"
    "  <BuggyPrimaryFireButton><Primary Device=\"GamePad\" Key=\"GamePad_RBumper\" /></BuggyPrimaryFireButton>\n"
    "  <BuggySecondaryFireButton><Primary Device=\"GamePad\" Key=\"GamePad_LBumper\" /></BuggySecondaryFireButton>\n"
    "  <HumanoidPrimaryFireButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_LTrigger\" /></HumanoidPrimaryFireButton>\n"
    "  <HumanoidZoomButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></HumanoidZoomButton>\n"
    "  <HumanoidThrowGrenadeButton><Primary Device=\"GamePad\" Key=\"GamePad_LBumper\" /></HumanoidThrowGrenadeButton>\n"
    "  <HumanoidMeleeButton><Primary Device=\"GamePad\" Key=\"GamePad_LThumb\" /></HumanoidMeleeButton>\n"
    "  <HumanoidReloadButton><Primary Device=\"GamePad\" Key=\"GamePad_FaceLeft\" /></HumanoidReloadButton>\n"
    "</Root>\n";

const char* kSouthpawSrvBinds =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
    "<Root PresetName=\"SrvLeft\" MajorVersion=\"4\" MinorVersion=\"2\">\n"
    "  <BuggyPrimaryFireButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_LTrigger\" /></BuggyPrimaryFireButton>\n"
    "  <BuggySecondaryFireButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></BuggySecondaryFireButton>\n"
    "  <HumanoidPrimaryFireButton><Primary Device=\"GamePad\" Key=\"Pos_GamePad_RTrigger\" /></HumanoidPrimaryFireButton>\n"
    "</Root>\n";

const char* kRenamedAliasBinds =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
    "<Root PresetName=\"CustomAlias\" MajorVersion=\"4\" MinorVersion=\"2\">\n"
    "  <PrimaryFire><Primary Device=\"GamePad\" Key=\"Pos_GamePad_LTrigger\" /></PrimaryFire>\n"
    "</Root>\n";

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "Usage: bindings_triggers_win_verification <scratch_dir> <result_file>\n");
    return 2;
  }
  const std::wstring root(argv[1]);
  const std::wstring result_file(argv[2]);
  const std::wstring user_dir = root + L"\\Bindings";
  const std::wstring game_dir = root + L"\\Game";
  const std::wstring schemes_dir = game_dir + L"\\ControlSchemes";
  CreateDirectoryW(root.c_str(), nullptr);
  CreateDirectoryW(user_dir.c_str(), nullptr);
  CreateDirectoryW(game_dir.c_str(), nullptr);
  CreateDirectoryW(schemes_dir.c_str(), nullptr);

  edtrace::BindingsTriggerWatcher watcher;
  watcher.Configure(game_dir, user_dir);

  // 1) Missing StartPreset.4.start -> safe default right-handed, bindings_loaded=false
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, true), "initial refresh reports state applied");
  Check(!watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
        "missing StartPreset keeps default right-handed routing");
  Check(!watcher.Refresh(edtrace::TriggerHandedness::Auto, false),
        "repeated poll with missing StartPreset reports unchanged");

  // 2) Fallback to <GameDir>\ControlSchemes\ControlPad.binds
  Check(WriteTextFile(schemes_dir + L"\\ControlPad.binds", kRightHandedBinds), "write stock ControlPad.binds");
  Check(WriteTextFile(user_dir + L"\\StartPreset.4.start", "ControlPad\nControlPad\nControlPad\nControlPad"),
        "write StartPreset pointing to stock ControlPad");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false), "new StartPreset triggers reload");
  Check(watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
        "stock ControlPad resolves from ControlSchemes and stays right-handed");

  // 3) Version precedence in user Bindings dir (4.2 beats 4.1 & unversioned; .bak ignored)
  Check(WriteTextFile(user_dir + L"\\Custom.binds", kRightHandedBinds), "write Custom.binds");
  Check(WriteTextFile(user_dir + L"\\Custom.4.1.binds", kRightHandedBinds), "write Custom.4.1.binds");
  Check(WriteTextFile(user_dir + L"\\Custom.4.2.binds", kSouthpawOnFootBinds), "write Custom.4.2.binds");
  Check(WriteTextFile(user_dir + L"\\Custom.4.9.binds.bak", kRightHandedBinds), "write ignored .bak");
  Check(WriteTextFile(user_dir + L"\\StartPreset.4.start", "Custom\nCustom\nCustom\nCustom", 20000000ULL),
        "switch StartPreset to Custom");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, true), "switching preset refreshes routing");
  const auto r3 = watcher.Routing();
  Check(watcher.BindingsLoaded() && r3.swap_onfoot_primary && r3.swap_onfoot_ads &&
            r3.swap_onfoot_grenade && r3.swap_onfoot_melee && r3.swap_onfoot_reload &&
            !r3.swap_srv_primary && !r3.swap_srv_secondary && !r3.swap_dss_probe,
        "Custom.4.2.binds wins over 4.1/unversioned/.bak and swaps On-Foot only");
  Check(!watcher.Refresh(edtrace::TriggerHandedness::Auto, true),
        "unchanged menu exit (force_resolve=true) reports unchanged");

  // 4) Live in-place modification of Custom.4.2.binds (e.g. saved from Options -> Controls)
  Check(WriteTextFile(user_dir + L"\\Custom.4.2.binds", kRightHandedBinds, 40000000ULL),
        "overwrite Custom.4.2.binds with right-handed layout");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false),
        "in-place .binds edit detected on poll");
  Check(watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
        "in-place .binds edit restores right-handed routing");

  // 4b) Exclusively locked .binds file during a write preserves last valid routing and retries cleanly
  Check(WriteTextFile(user_dir + L"\\Custom.4.2.binds", kSouthpawOnFootBinds, 50000000ULL),
        "write southpaw Custom.4.2.binds before lock test");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
            watcher.Routing().swap_onfoot_primary,
        "southpaw Custom.4.2.binds active before exclusive lock");
  {
    const std::wstring locked_path = user_dir + L"\\Custom.4.2.binds";
    HANDLE lock_handle = CreateFileW(locked_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock_handle != INVALID_HANDLE_VALUE, "open Custom.4.2.binds exclusively");
    if (lock_handle != INVALID_HANDLE_VALUE) {
      DWORD written = 0;
      const std::string_view replacement(kRightHandedBinds);
      SetFilePointer(lock_handle, 0, nullptr, FILE_BEGIN);
      SetEndOfFile(lock_handle);
      WriteFile(lock_handle, replacement.data(), static_cast<DWORD>(replacement.size()), &written, nullptr);
      watcher.Refresh(edtrace::TriggerHandedness::Auto, false);
      Check(watcher.PendingRetry() && watcher.BindingsLoaded() && watcher.Routing().swap_onfoot_primary,
            "sharing violation retains previous valid southpaw routing and schedules retry");
      CloseHandle(lock_handle);
    }
    Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
              !watcher.PendingRetry() && watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
          "once unlocked, pending retry loads updated right-handed binds");
  }

  // 4c) Vanished preset file replaced by a new versioned filename recovers on routine poll
  //     without touching StartPreset.4.start, AND a newer sibling created alongside an older file
  //     is promoted automatically on routine poll via directory timestamp tracking!
  DeleteFileW((user_dir + L"\\Custom.binds").c_str());
  DeleteFileW((user_dir + L"\\Custom.4.1.binds").c_str());
  DeleteFileW((user_dir + L"\\Custom.4.2.binds").c_str());
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
            !watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
        "vanished Custom preset clears cleanly to default while arming recovery retries");
  Check(WriteTextFile(user_dir + L"\\Custom.4.3.binds", kSouthpawOnFootBinds),
        "create replacement Custom.4.3.binds without changing StartPreset");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
            watcher.BindingsLoaded() && watcher.Routing().swap_onfoot_primary,
        "routine poll discovers replacement Custom.4.3.binds automatically");
  Sleep(25);
  Check(WriteTextFile(user_dir + L"\\Custom.4.4.binds", kRightHandedBinds),
        "create newer sibling Custom.4.4.binds alongside still-present Custom.4.3.binds");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
            watcher.BindingsLoaded() && watcher.Routing().ToMask() == 0u,
        "routine poll promotes newer sibling Custom.4.4.binds via directory mtime change");
  DeleteFileW((user_dir + L"\\Custom.4.3.binds").c_str());
  DeleteFileW((user_dir + L"\\Custom.4.4.binds").c_str());

  // 5) Split 4-line StartPreset (ControlPad for Ship, SrvLeft for SRV, Custom for On-Foot)
  Check(WriteTextFile(user_dir + L"\\Custom.4.2.binds", kSouthpawOnFootBinds, 60000000ULL),
        "restore southpaw Custom.4.2.binds");
  Check(WriteTextFile(user_dir + L"\\SrvLeft.4.2.binds", kSouthpawSrvBinds), "write SrvLeft.4.2.binds");
  Check(WriteTextFile(user_dir + L"\\StartPreset.4.start",
                      "ControlPad\nControlPad\nSrvLeft\nCustom", 60000000ULL),
        "write split 4-line StartPreset");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, true), "split preset loads cleanly");
  const auto r5 = watcher.Routing();
  Check(watcher.BindingsLoaded() && r5.swap_onfoot_primary && r5.swap_srv_primary &&
            r5.swap_srv_secondary && !r5.swap_dss_probe,
        "split 4-line StartPreset combines Ship, SRV, and On-Foot independently");

  // 6) Renamed file <Root PresetName="..."> fallback
  Check(WriteTextFile(user_dir + L"\\DifferentFilename.4.2.binds", kRenamedAliasBinds),
        "write renamed preset file");
  Check(WriteTextFile(user_dir + L"\\StartPreset.4.start", "CustomAlias", 80000000ULL),
        "point StartPreset to CustomAlias");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, true), "renamed Root PresetName resolves");
  Check(watcher.BindingsLoaded() && watcher.Routing().swap_dss_probe &&
            !watcher.Routing().swap_onfoot_primary,
        "renamed file resolved via Root PresetName swaps Ship DSS probe");

  // 7) Live manual override Left -> Right -> Auto
  Check(watcher.Refresh(edtrace::TriggerHandedness::Left, false) &&
            watcher.Routing().ToMask() == 0xFFu && !watcher.BindingsLoaded(),
        "manual Left override swaps all 8 slots");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Right, false) &&
            watcher.Routing().ToMask() == 0u && !watcher.BindingsLoaded(),
        "manual Right override clears all swaps");
  Check(watcher.Refresh(edtrace::TriggerHandedness::Auto, false) &&
            watcher.BindingsLoaded() && watcher.Routing().swap_dss_probe,
        "returning to Auto re-reads .binds cleanly");

  if (g_failures) {
    std::fprintf(stderr, "FAILED %d check(s)\n", g_failures);
    return 1;
  }
  WriteTextFile(result_file, "PASS");
  std::puts("PASS bindings_triggers_win watcher, ControlSchemes fallback, versioning, split presets & live reload");
  return 0;
}
