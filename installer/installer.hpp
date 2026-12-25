#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nhoe {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr std::size_t package_limit = 64 * 1024 * 1024;
constexpr std::string_view version_reference_hash =
    "acfbf3b2e497bb93390756dbb8c8e763982a22b14e790574a0f249bb1cbb18fd";
constexpr std::string_view steam_app = "359320";
constexpr std::string_view repository = "Fenris159/EDUP-NHOE";
#ifdef _WIN32
constexpr std::string_view platform = "windows-x64";
#else
constexpr std::string_view platform = "linux-proton-x64";
#endif

std::string utf8(const fs::path& path);
std::string lower(std::string value);
fs::path home();
fs::path environment(const char* name);
fs::path config_directory();
fs::path cache_directory();
enum class SystemPackage { Unmanaged, Debian, Arch };
SystemPackage system_package();
#ifndef _WIN32
fs::path running_appimage();
#endif
std::string read(const fs::path& path, std::size_t limit = package_limit);
std::optional<std::string> read_if_exists(const fs::path& path, std::size_t limit = package_limit);
std::string digest(std::string_view bytes);
std::array<unsigned char, 32> digest_bytes(std::string_view bytes);
std::string digest_file(const fs::path& path);
bool is_digest(std::string_view hash);
bool plain_file(const fs::path& path);
bool path_exists(const fs::path& path);
fs::path contained(const fs::path& root, std::string_view relative);
void atomic_write(const fs::path& path, std::string_view bytes, bool executable = false,
                  bool preserve_mode = false, bool owner_only = false);
void remove_file(const fs::path& path);
void sync_directory(const fs::path& path);
enum class GameCheck { FileChange, TestPulse };
std::string running_game(GameCheck check = GameCheck::FileChange);
bool steam_running(const fs::path& root);
void require_game_stopped(GameCheck check = GameCheck::FileChange);

class Lock {
public:
    explicit Lock(const fs::path& path);
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

private:
#ifdef _WIN32
    void* handle_ = nullptr;
#else
    int handle_ = -1;
#endif
};

struct Version {
    unsigned major, minor, patch;
    std::optional<unsigned> preview;
    bool operator<(const Version& other) const;
};
Version parse_version(std::string_view value);

struct Payload {
    std::string version;
    std::string source_commit;
    std::string archive_hash;
    std::map<std::string, std::string> files;
    bool shaker_response = false;
};
Payload verify_payload(std::string_view bytes);
Payload load_payload(const fs::path& path = {}, std::string_view expected_hash = {});
std::vector<std::string> payload_destinations();
bool payload_destination(std::string_view path);
bool executable_destination(std::string_view path);

struct PeInfo {
    bool x64 = false;
    bool dll = false;
    bool nhoe = false;
    bool dinput8 = false;
    bool chain = false;
    std::string chain_target;
    bool elite = false;
    std::optional<unsigned> major;

    bool third_party_dinput8() const noexcept {
        return x64 && dll && dinput8 && !nhoe;
    }
};
PeInfo inspect_pe(const fs::path& path);
PeInfo inspect_pe_bytes(std::string_view bytes);

struct Candidate {
    fs::path game;
    std::string source;
    fs::path steam_root;
    fs::path prefix;
};
std::vector<Candidate> normalize(const fs::path& selected, Candidate context = {});
std::vector<Candidate> detect();
std::string validate_game(const fs::path& game);
std::optional<std::string> hid_notice();
bool xbox_access_blocked();
std::string steam_virtual_slots(const fs::path& logs, const fs::path& game);

struct VdfEntry {
    std::string key;
    std::string value;
    std::vector<VdfEntry> children;
    std::size_t begin = 0, end = 0, value_begin = 0, value_end = 0, close = 0;
    bool block = false;
    bool quoted = false;
};
std::vector<VdfEntry> parse_vdf(std::string_view text);
const VdfEntry* vdf_child(const std::vector<VdfEntry>& entries, std::string_view key);

struct LaunchEdit {
    std::string before, after, baseline;
    bool added_value = false;
    bool vr = false;
    std::string before_document, after_document;
};
std::string launch_options(std::string_view current, const fs::path& game, bool vr);
LaunchEdit steam_edit(std::string_view document, const fs::path& game, bool vr,
                     const std::optional<Json>& prior = {});
std::string steam_undo(std::string_view document, const Json& receipt);
std::optional<std::string> steam_option_value(std::string_view document);
struct SteamAccount {
    fs::path configuration;
    std::string label;
};
std::vector<SteamAccount> steam_accounts(const fs::path& steam_root);

struct Release {
    std::string version;
    std::string asset;
    std::string url;
    std::string checksum_url;
    std::string sha256;
};
std::optional<Release> select_release(std::string_view response, std::string_view baseline, bool previews,
                                      bool installer = false);
std::optional<Release> check_updates(std::string_view baseline, bool previews,
                                     std::optional<Release>* installer = nullptr);
std::string download_installer(const Release& release);
struct VerifiedPackage {
    fs::path path;
    std::string archive_hash;
};
VerifiedPackage download_release(const Release& release);

struct InstallOptions {
    bool replace_foreign = false;
    bool chain_foreign = false;
    bool reset_config = false;
    bool repair = false;
    std::optional<std::string> controller_device;
    bool viper_group = false;
    std::optional<std::string> seat_profile;
    std::optional<std::string> chain_dll;
};
struct InstallStatus {
    std::string version;
    std::string proxy;
    bool foreign = false;
    bool can_replace_foreign = false;
    bool can_chain_foreign = false;
    bool damaged_proxy = false;
    bool legacy_config = false;
    bool config_outdated = false;
    bool receipt = false;
    bool shaker_response = false;
    bool recovery_pending = false;
    std::string chain_target;
    std::string saved_chain_dll;
    std::vector<std::string> detected_chain_dlls;
};
struct TuningSetting {
    std::string section, key, value;
};
void read_tuning(const fs::path& game, std::vector<TuningSetting>& settings);
void save_tuning(const fs::path& game, const std::vector<TuningSetting>& settings);
std::optional<std::string> saved_controller(const fs::path& game);
std::string saved_seat(const fs::path& game);
std::string seat_minimum_version(std::string_view profile, bool shaker_response = false);
void save_seat(const fs::path& game, std::string_view profile);
void save_controller(const fs::path& game, std::string_view id);
std::optional<std::string> saved_chain_dll(const fs::path& game);
void save_chain_dll(const fs::path& game, std::string_view value);
InstallStatus install_status(const fs::path& game);
std::optional<fs::path> managed_folder(const fs::path& selected);
std::vector<std::string> verify_install(const fs::path& game);
// Returns the backup path, relative to the game folder, when nhoe.ini was upgraded or reset.
std::string install(const fs::path& game, const Payload& payload, InstallOptions options);
// Moves saved settings into a newer packaged nhoe.ini. Defaults are the ones shipped with the current file, if known.
std::string upgrade_config(std::string packaged, std::string_view current, std::string_view defaults = {});
std::vector<std::string> uninstall(const fs::path& game, bool remove_config = false,
                                   bool remove_vr_wrapper = false);
void recover(const fs::path& game);

LaunchEdit preview_steam(const fs::path& game, const fs::path& steam_root,
                        const fs::path& configuration, bool vr);
void apply_steam(const fs::path& game, const fs::path& steam_root, const fs::path& configuration,
                 const LaunchEdit& preview);
void set_openxr(const fs::path& game, bool enabled);
bool openxr_registered(const fs::path& game);

// Caller must hold the game lock when writing receipt or integration state.
constexpr std::string_view journal_directory = ".edup-nhoe-transaction";
constexpr std::string_view receipt_name = "ed-vr-haptics/.edup-nhoe-receipt.json";
Json load_receipt(const fs::path& game);
void write_receipt(const fs::path& game, const Json& receipt);
void recover_integrations(const fs::path& game, Json& receipt);
void preflight_remove_integrations(const fs::path& game, const Json& receipt);
void remove_integrations(const fs::path& game, Json& receipt);

fs::path executable_path();
std::string bundled_zip();

} // namespace nhoe
