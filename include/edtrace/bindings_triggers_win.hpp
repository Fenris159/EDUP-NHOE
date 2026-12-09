#pragma once
#include "edtrace/bindings_triggers.hpp"

#include <windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace edtrace {

// Read-only watcher for Elite Dangerous's StartPreset.4.start and active .binds
// XML files. Never modifies bindings and never reads live controller inputs.
class BindingsTriggerWatcher {
 public:
  void Configure(const std::wstring& game_directory,
                 const std::wstring& user_bindings_override = {}) noexcept;

  // Refreshes trigger routing for `mode`. When `force_resolve` is true (e.g.
  // on startup or immediately after exiting Options/Pause menu), re-checks
  // preset resolution while skipping XML re-parses if resolved file stamps
  // have not changed. Returns true if routing, mode, or loaded state changed.
  bool Refresh(TriggerHandedness mode, bool force_resolve = false) noexcept;

  TriggerRouting Routing() const noexcept { return routing_; }
  TriggerHandedness Mode() const noexcept { return last_mode_; }
  bool BindingsLoaded() const noexcept { return bindings_loaded_; }
  bool PendingRetry() const noexcept { return pending_retry_; }

 private:
  struct FileStamp {
    bool exists = false;
    DWORD size_low = 0;
    DWORD size_high = 0;
    FILETIME write_time{};
  };

  struct TrackedBindsFile {
    std::wstring path;
    std::uint8_t category_mask = 0;
    FileStamp stamp{};
  };

  bool ResolvePresetPath(std::string_view preset_name, std::wstring& out_path) const noexcept;
  void RebuildTrackedFiles() noexcept;

  std::wstring user_bindings_dir_;
  std::wstring control_schemes_dir_;
  FileStamp user_dir_stamp_{};
  FileStamp start_preset_stamp_{};
  StartPresetNames preset_names_{};
  std::array<TrackedBindsFile, 3> tracked_files_{};
  std::size_t tracked_file_count_ = 0;
  ParsedBindingSides parsed_sides_{};
  TriggerRouting routing_{};
  TriggerHandedness last_mode_ = TriggerHandedness::Auto;
  bool mode_applied_ = false;
  bool initialized_ = false;
  bool bindings_loaded_ = false;
  bool pending_retry_ = false;
  unsigned vanished_retry_polls_ = 0;
};

}  // namespace edtrace
