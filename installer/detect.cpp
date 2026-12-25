#include "installer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
#include "edtrace/gameinput_compat_policy.hpp"
#include "edtrace/linux_ursa.hpp"
#include <sqlite3.h>
#include <unistd.h>
#endif

namespace nhoe {
namespace {

constexpr auto game_exe = "EliteDangerous64.exe";
constexpr auto live_product = "elite-dangerous-odyssey-64";
constexpr auto legacy_product = "elite-dangerous-64";
constexpr auto library_file = "steamapps/libraryfolders.vdf";

bool game_title(std::string title) {
    title = lower(std::move(title));
    return title == "elite" || title == "elitedangerous" ||
           title.find("elite dangerous") != title.npos || title.find("elite-dangerous") != title.npos;
}

bool directory(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::is_directory(path, error);
}

std::vector<fs::path> children(const fs::path& path, std::string_view extension = {}) {
    std::vector<fs::path> result;
    std::error_code error;
    fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, error), end;
    while (!error && it != end && result.size() < 4096) {
        if (extension.empty() || lower(utf8(it->path().extension())) == extension) {
            result.push_back(it->path());
        }
        it.increment(error);
    }
    std::sort(result.begin(), result.end());
    return result;
}

bool elite_executable(const fs::path& file, const PeInfo& info) {
    if (!info.x64 || info.dll) {
        return false;
    }
    if (info.elite && info.major && *info.major >= 3 && *info.major <= 99) {
        return true;
    }
    constexpr std::uintmax_t verification_limit = 512 * 1024 * 1024;
    return fs::file_size(file) <= verification_limit && digest_file(file) == version_reference_hash;
}

void merge_candidates(std::vector<Candidate>& result, std::vector<Candidate> candidates) {
    for (auto& item : candidates) {
        const auto same = [&item](const Candidate& candidate) {
#ifdef _WIN32
            return CompareStringOrdinal(candidate.game.c_str(), -1, item.game.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
            return candidate.game == item.game;
#endif
        };
        if (std::none_of(result.begin(), result.end(), same)) {
            result.push_back(std::move(item));
        }
    }
}

void add(std::vector<Candidate>& result, const fs::path& path, std::string source,
         const fs::path& steam = {}, const fs::path& prefix = {}) {
    try {
        merge_candidates(result, normalize(path, {{}, std::move(source), steam, prefix}));
    } catch (const fs::filesystem_error&) {
        // A disconnected or inaccessible launcher library must not hide other detections.
    }
}

std::vector<VdfEntry> optional_vdf(const fs::path& file) {
    try {
        const auto contents = read_if_exists(file);
        return contents ? parse_vdf(*contents) : std::vector<VdfEntry>{};
    } catch (const std::exception&) {
        return {};
    }
}

const VdfEntry* search_child(const std::vector<VdfEntry>& entries, const char* key) {
    try {
        return vdf_child(entries, key);
    } catch (const std::exception&) {
        return nullptr;
    }
}

std::string value(const std::vector<VdfEntry>& entries, const char* key) {
    const auto* entry = search_child(entries, key);
    return entry && !entry->block ? entry->value : std::string{};
}

void steam_detect(std::vector<Candidate>& result, const fs::path& root, const std::string& label) {
    if (!directory(root)) {
        return;
    }
    std::error_code root_ec;
    const auto canonical = fs::canonical(root, root_ec);
    if (root_ec) {
        return;
    }
    std::set<fs::path> libraries{canonical};
    const auto parsed = optional_vdf(canonical / library_file);
    if (const auto* list = search_child(parsed, "libraryfolders")) {
        for (const auto& entry : list->children) {
            if (entry.key.empty() || entry.key.find_first_not_of("0123456789") != entry.key.npos) {
                continue;
            }
            const auto path = fs::u8path(entry.block ? value(entry.children, "path") : entry.value);
            if (path.is_absolute() && directory(path)) {
                std::error_code lib_ec;
                const auto resolved = fs::canonical(path, lib_ec);
                if (!lib_ec) {
                    libraries.insert(resolved);
                }
            }
        }
    }
    for (const auto& library : libraries) {
        const auto metadata = optional_vdf(library / "steamapps/appmanifest_359320.acf");
        const auto* app = search_child(metadata, "AppState");
        if (!app || value(app->children, "appid") != steam_app) {
            continue;
        }
        const auto local = value(app->children, "installdir");
        if (local.empty() || local == "." || local == ".." || local.find_first_of("/\\:") != local.npos) {
            continue;
        }
        const auto prefix = library / "steamapps/compatdata/359320/pfx";
        add(result, library / "steamapps/common" / fs::u8path(local), label, canonical,
            directory(prefix) ? prefix : fs::path{});
    }
}

#ifdef _WIN32
fs::path registry_path(HKEY parent, const std::wstring& key, const wchar_t* name) {
    DWORD size = 0;
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    if (RegGetValueW(parent, key.c_str(), name, flags, nullptr, nullptr, &size) != ERROR_SUCCESS ||
        size < sizeof(wchar_t) || size > 64 * 1024) {
        return {};
    }
    std::wstring buffer(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(parent, key.c_str(), name, flags, nullptr, buffer.data(), &size) != ERROR_SUCCESS) {
        return {};
    }
    buffer.resize(wcsnlen(buffer.c_str(), buffer.size()));
    return fs::path(buffer);
}

void epic_detect(std::vector<Candidate>& result, const fs::path& manifests) {
    for (const auto& manifest : children(manifests, ".item")) {
        try {
            const auto entry = Json::parse(read(manifest, 2 * 1024 * 1024));
            if (game_title(entry.value("DisplayName", ""))) {
                add(result, fs::u8path(entry.value("InstallLocation", "")), "Epic Games");
            }
        } catch (const std::exception&) {
            // Ignore invalid manifests from unrelated games.
        }
    }
}

void frontier_registry(std::vector<Candidate>& result, HKEY root, const std::wstring& path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return;
    }
    const std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)> guard(key, RegCloseKey);
    for (DWORD index = 0; index < 4096; ++index) {
        wchar_t subkey[256];
        DWORD size = 256;
        if (RegEnumKeyExW(key, index, subkey, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }
        const auto title = lower(utf8(registry_path(key, subkey, L"DisplayName")));
        if (game_title(title) || title.find("frontier launcher") != title.npos) {
            add(result, registry_path(key, subkey, L"InstallLocation"), "Frontier");
            auto icon = utf8(registry_path(key, subkey, L"DisplayIcon"));
            const auto exe = lower(icon).find(".exe");
            if (exe != icon.npos) {
                icon.resize(exe + 4);
                if (!icon.empty() && icon.front() == '"') {
                    icon.erase(0, 1);
                }
                add(result, fs::u8path(icon).parent_path(), "Frontier");
            }
        }
    }
}
#else
fs::path xdg(const char* env, const fs::path& fallback) {
    const auto value = environment(env);
    return value.is_absolute() ? value : home() / fallback;
}

fs::path explicit_path(const std::string& value) {
    if (value.compare(0, 2, "~/") == 0) {
        return home() / fs::u8path(value.substr(2));
    }
    const auto path = fs::u8path(value);
    return path.is_absolute() ? path : fs::path{};
}

void wine_prefix(std::vector<Candidate>& result, const fs::path& prefix, const std::string& label) {
    if (prefix.empty()) {
        return;
    }
    auto drive = prefix / "drive_c";
    if (!directory(drive)) {
        drive = prefix / "pfx/drive_c";
    }
    const auto actual_prefix = drive.parent_path();
    for (const auto& programs : {"Program Files", "Program Files (x86)"}) {
        add(result, drive / programs / "Frontier/EDLaunch", label, {}, actual_prefix);
        add(result, drive / programs / "Frontier Developments/Elite Dangerous", label, {}, actual_prefix);
        steam_detect(result, drive / programs / "Steam", label + " / Steam");
    }
    for (const auto& user : children(drive / "users")) {
        add(result, user / "AppData/Local/Frontier_Developments", label, {}, actual_prefix);
    }
}

std::string string_field(const Json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

void heroic_entries(std::vector<Candidate>& result, const Json& node, bool identified = false, int depth = 0) {
    if (depth > 12) {
        return;
    }
    if (node.is_array()) {
        for (const auto& value : node) {
            heroic_entries(result, value, identified, depth + 1);
        }
    } else if (node.is_object()) {
        identified = identified || game_title(string_field(node, "title")) ||
                     game_title(string_field(node, "app_name")) || game_title(string_field(node, "name"));
        if (identified) {
            fs::path prefix;
            for (const auto* key : {"winePrefix", "wine_prefix", "prefix"}) {
                if (const auto path = explicit_path(string_field(node, key)); !path.empty()) {
                    prefix = path;
                    break;
                }
            }
            for (const auto* key : {"install_path", "installPath", "installDir", "gameDirectory", "executable"}) {
                auto game = explicit_path(string_field(node, key));
                if (lower(utf8(game.extension())) == ".exe") {
                    game = game.parent_path();
                }
                add(result, game, "Heroic", {}, prefix);
            }
        }
        for (auto it = node.begin(); it != node.end(); ++it) {
            heroic_entries(result, it.value(), identified || game_title(it.key()), depth + 1);
        }
    }
}

void lutris_database(std::vector<Candidate>& result, const fs::path& path) {
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error))) {
        return;
    }
    sqlite3* database = nullptr;
    const auto opened = sqlite3_open_v2(path.c_str(), &database, SQLITE_OPEN_READONLY, nullptr);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> close(database, sqlite3_close);
    if (opened != SQLITE_OK) {
        return;
    }
    sqlite3_stmt* query = nullptr;
    constexpr char sql[] =
        "SELECT directory, executable FROM games WHERE lower(slug) LIKE '%elite-dangerous%' "
        "OR lower(name) LIKE '%elite dangerous%' LIMIT 64";
    if (sqlite3_prepare_v2(database, sql, -1, &query, nullptr) != SQLITE_OK) {
        return;
    }
    const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> finish(query, sqlite3_finalize);
    while (sqlite3_step(query) == SQLITE_ROW) {
        const auto* directory = reinterpret_cast<const char*>(sqlite3_column_text(query, 0));
        const auto* exe = reinterpret_cast<const char*>(sqlite3_column_text(query, 1));
        if (directory) {
            add(result, explicit_path(directory), "Lutris");
        }
        if (exe) {
            add(result, explicit_path(exe).parent_path(), "Lutris");
        }
    }
}

void lutris_configs(std::vector<Candidate>& result, const fs::path& root) {
    for (const auto& file : children(root / "games", ".yml")) {
        if (!game_title(utf8(file.stem()))) {
            continue;
        }
        std::ifstream input(file);
        std::string line;
        fs::path exe, prefix, location;
        for (int count = 0; count < 4096 && std::getline(input, line); ++count) {
            const auto begin = line.find_first_not_of(" \t");
            if (begin == line.npos) {
                continue;
            }
            const auto colon = line.find(':', begin);
            if (colon == line.npos) {
                continue;
            }
            const auto key = line.substr(begin, colon - begin);
            const auto start = line.find_first_not_of(" \t", colon + 1);
            if (start == line.npos) {
                continue;
            }
            auto value = line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
            if (value.size() > 1 && (value.front() == '\'' || value.front() == '"') && value.back() == value.front()) {
                value = value.substr(1, value.size() - 2);
            }
            if (key == "exe") {
                exe = explicit_path(value);
            } else if (key == "prefix") {
                prefix = explicit_path(value);
            } else if (key == "working_dir" || key == "dir") {
                location = explicit_path(value);
            }
        }
        add(result, exe.parent_path(), "Lutris", {}, prefix);
        add(result, location, "Lutris", {}, prefix);
        wine_prefix(result, prefix, "Lutris");
    }
}
#endif

} // namespace

std::vector<Candidate> normalize(const fs::path& selected, Candidate context) {
    std::vector<Candidate> result;
    if (!directory(selected)) {
        return result;
    }
    auto append = [&](const fs::path& folder) {
        const auto exe = folder / game_exe;
        if (plain_file(exe)) {
            const auto info = inspect_pe(exe);
            if (!elite_executable(exe, info) ||
                (info.major == 3 && lower(utf8(folder.filename())) != legacy_product)) {
                return;
            }
            auto candidate = context;
            candidate.game = fs::canonical(folder);
            merge_candidates(result, {std::move(candidate)});
        }
    };
    append(selected);
    if (result.empty()) {
        const auto products = directory(selected / "Products") ? selected / "Products" : selected;
        append(products / live_product);
        for (const auto& folder : children(products)) {
            if (folder.filename() != live_product && directory(folder)) {
                append(folder);
            }
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const Candidate& first, const Candidate& second) {
        return (lower(utf8(first.game.filename())) == legacy_product) <
               (lower(utf8(second.game.filename())) == legacy_product);
    });
    return result;
}

std::vector<Candidate> detect() {
    std::vector<Candidate> result;
#ifdef _WIN32
    steam_detect(result, registry_path(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"), "Steam");
    steam_detect(result, registry_path(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"),
                 "Steam");
    const auto programs = environment("ProgramFiles");
    const auto programs_x86 = environment("ProgramFiles(x86)");
    for (const auto& directory : {programs, programs_x86}) {
        if (!directory.empty()) {
            steam_detect(result, directory / "Steam", "Steam");
            add(result, directory / "Frontier/EDLaunch", "Frontier");
            add(result, directory / "Epic Games/EliteDangerous", "Epic Games");
        }
    }
    const auto epic = registry_path(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\WOW6432Node\\Epic Games\\EpicGamesLauncher", L"AppDataPath");
    const auto program_data = environment("ProgramData");
    if (!epic.empty()) {
        epic_detect(result, epic);
        epic_detect(result, epic / "Manifests");
    }
    if (!program_data.empty()) {
        epic_detect(result, program_data / "Epic/EpicGamesLauncher/Data/Manifests");
    }
    const auto app_data = environment("LOCALAPPDATA");
    if (!app_data.empty()) {
        add(result, app_data / "Frontier_Developments", "Frontier");
    }
    const auto* uninstall = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    frontier_registry(result, HKEY_CURRENT_USER, uninstall);
    frontier_registry(result, HKEY_LOCAL_MACHINE, uninstall);
    frontier_registry(result, HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
#else
    const auto user = home();
    const auto data = xdg("XDG_DATA_HOME", ".local/share");
    const auto config = xdg("XDG_CONFIG_HOME", ".config");
    for (const auto& root : {data / "Steam", user / ".local/share/Steam",
                            user / ".steam/steam", user / ".steam/debian-installation"}) {
        steam_detect(result, root, "Steam");
    }
    steam_detect(result, user / ".var/app/com.valvesoftware.Steam/.local/share/Steam", "Steam / Flatpak");
    steam_detect(result, user / "snap/steam/common/.local/share/Steam", "Steam / Snap");

    for (const auto& root : {config / "heroic", user / ".var/app/com.heroicgameslauncher.hgl/config/heroic"}) {
        for (const auto* relative : {"legendaryConfig/legendary/installed.json", "sideload_apps/library.json"}) {
            try {
                if (const auto data_file = read_if_exists(root / relative, 8 * 1024 * 1024)) {
                    heroic_entries(result, Json::parse(*data_file));
                }
            } catch (const std::exception&) {
                // One stale launcher file must not block the manual picker.
            }
        }
    }
    add(result, user / "Games/Heroic/EliteDangerous", "Heroic");

    lutris_database(result, data / "lutris/pga.db");
    lutris_configs(result, config / "lutris");
    lutris_database(result, user / ".var/app/net.lutris.Lutris/data/lutris/pga.db");
    lutris_configs(result, user / ".var/app/net.lutris.Lutris/config/lutris");
    for (const auto& root : {data / "bottles/bottles", user / ".var/app/com.usebottles.bottles/data/bottles/bottles"}) {
        for (const auto& bottle : children(root)) {
            if (plain_file(bottle / "bottle.yml")) {
                wine_prefix(result, bottle, "Bottles");
            }
        }
    }
#endif
    return result;
}

std::string validate_game(const fs::path& game) {
    if (!game.is_absolute() || lower(utf8(game.filename())) == legacy_product) {
        throw std::runtime_error("Select the Live Elite Dangerous folder. Legacy 3.8 is unsupported.");
    }
    const auto exe = contained(game, game_exe);
    if (!plain_file(exe)) {
        throw std::runtime_error("Select the folder containing EliteDangerous64.exe.");
    }
    const auto info = inspect_pe(exe);
    if (!elite_executable(exe, info) || info.major == 3) {
        throw std::runtime_error("This executable could not be identified as Live Elite Dangerous.");
    }
    if (digest_file(exe) == version_reference_hash) {
        return "Verified Live build";
    }
    return "Live build. The mod checks compatibility at launch.";
}

// Steam Input may expose its virtual pads only inside Elite. Never turn a log entry into a device ID.
std::string steam_virtual_slots(const fs::path& logs, const fs::path& game) {
    if (logs.empty()) return {};
#ifndef _WIN32
    if (game.empty() || running_game(GameCheck::TestPulse).empty()) return {};
#endif
    const auto sessions = children(logs);
    for (auto it = sessions.rbegin(); it != sessions.rend(); ++it) try {
        const auto& session = *it;
        const auto name = utf8(session.filename());
        if (name.size() < 24 || name.compare(19,4,"_pid") || !fs::is_directory(fs::symlink_status(session))) continue;
        const auto status = session / "restoration-status.json";
        if (!plain_file(status)) continue;
        const auto age = fs::file_time_type::clock::now() - fs::last_write_time(status);
        if (age < -std::chrono::seconds(2) || age > std::chrono::seconds(20)) continue;
#ifdef _WIN32
        const auto pid = std::stoul(name.substr(23));
        std::unique_ptr<void,decltype(&CloseHandle)> process(
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,FALSE,pid), CloseHandle);
        FILETIME created{}, exited{}, kernel{}, user{};
        wchar_t exe[32768];
        DWORD length = 32768;
        if (!process || WaitForSingleObject(process.get(),0) != WAIT_TIMEOUT ||
            !GetProcessTimes(process.get(),&created,&exited,&kernel,&user) ||
            !QueryFullProcessImageNameW(process.get(),0,exe,&length) ||
            lower(utf8(fs::path(exe).filename())) != "elitedangerous64.exe" ||
            (!game.empty() && !fs::equivalent(fs::path(exe).parent_path(),game))) continue;
        auto stamp = std::to_wstring((ULONGLONG(created.dwHighDateTime)<<32) | created.dwLowDateTime);
        stamp.insert(0,20-stamp.size(),L'0');
        if (read_if_exists(session / "process-instance.txt",40) !=
            std::string(reinterpret_cast<const char*>(stamp.data()),40)) continue;
#endif
        const auto state = Json::parse(read(status,65536));
        if (state.value("startup_stage","") != "running" || state.value("stopped",1)) continue;
        const auto log = read_if_exists(session / "controller-routing.log",256*1024);
        if (!log || log->empty() || log->back() != '\n') continue;
        const auto last = log->substr(log->rfind('\n',log->size()-2)+1);
        if (last.find(" stage=running ") == last.npos) continue;
        std::string slots;
        for (int slot = 0; slot < 4; ++slot) {
            const auto key = " vid:pid=28de:11ff slot=" + std::to_string(slot) + " motor_mask=";
            const auto pos = last.find(key);
            if (pos == last.npos) continue;
            const auto end = last.find('}',pos);
            if (end == last.npos) continue;
            if (!slots.empty()) slots += ", ";
            slots += std::to_string(slot);
            if (last.find(" selected=1}",pos) < end) slots += " (selected)";
        }
        return slots;
    } catch (const std::exception&) {
        // A snapshot can change or disappear during a refresh.
    }
    return {};
}

bool xbox_access_blocked() {
#ifndef _WIN32
    for (const auto& node : children("/sys/class/hidraw")) {
        std::ifstream metadata(node / "device/uevent");
        const std::string text(std::istreambuf_iterator<char>(metadata), {});
        if (!edtrace::XpadneoXboxUevent(text) ||
            ::access((fs::path("/dev") / node.filename()).c_str(), W_OK) == 0) continue;
        // Access only helps when the mod recognizes the controller's report layout.
        std::ifstream report(node / "device/report_descriptor", std::ios::binary);
        const std::string layout(std::istreambuf_iterator<char>(report), {});
        if (edtrace::XboxBluetoothDescriptorProduct(layout.size(), digest_bytes(layout))) return true;
    }
#endif
    return false;
}

std::optional<std::string> hid_notice() {
#ifndef _WIN32
    if (xbox_access_blocked())
        return "Xbox controller detected. Linux is blocking its trigger motors, so only the grips vibrate.";
    for (const auto& node : children("/sys/class/hidraw")) {
        std::ifstream metadata(node / "device/uevent");
        std::string line;
        while (std::getline(metadata, line)) {
            if (const auto* stick = edtrace::LinuxUrsaModel(line.c_str());
                stick && ::access((fs::path("/dev") / node.filename()).c_str(), W_OK) != 0 &&
                edtrace::LinuxUrsaMotorInterface(node, *stick))
                return std::string(stick->name) + " detected. Allow your account to write to /dev/" +
                       node.filename().string() + " for grip vibration, then refresh.";
        }
    }
#endif
    return {};
}

} // namespace nhoe
