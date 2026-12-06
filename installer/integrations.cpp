#include "installer.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#endif

namespace nhoe {
namespace {

std::uint64_t account_id(std::string_view digits) {
    std::uint64_t number = 0;
    const auto result = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    return result.ec == std::errc{} && result.ptr == digits.data() + digits.size() ? number : 0;
}

std::string field(const VdfEntry& entry, const char* key) {
    const auto* child = vdf_child(entry.children, key);
    return child && !child->block ? child->value : std::string{};
}

fs::path account_file(const fs::path& root, const fs::path& configuration, bool allow_missing = false) {
    if (!root.is_absolute() || !configuration.is_absolute()) {
        throw std::runtime_error("Select an absolute Steam library and account path.");
    }
    const auto actual_root = fs::weakly_canonical(root);
    const auto account = utf8(configuration.parent_path().parent_path().filename());
    const auto number = account_id(account);
    if (number > 0 && number <= UINT32_MAX) {
        const auto file = contained(actual_root, "userdata/" + account + "/config/localconfig.vdf");
        if (file == configuration.lexically_normal() && (allow_missing || plain_file(file))) {
            return file;
        }
    }
    throw std::runtime_error("Select a Steam account belonging to this Steam installation.");
}

void require_steam_stopped(const fs::path& root) {
    if (steam_running(root)) {
        throw std::runtime_error("Exit Steam completely before applying or removing Launch Options.");
    }
}

std::optional<Json> steam_record(const Json& receipt, const fs::path& file) {
    if (!receipt.contains("steam")) {
        return {};
    }
    const auto& entries = receipt.at("steam");
    if (!entries.is_object()) {
        throw std::runtime_error("The Steam install receipt is invalid.");
    }
    const auto it = entries.find(utf8(file));
    return it == entries.end() ? std::optional<Json>{} : std::optional<Json>(*it);
}

fs::path owner_path(const fs::path& file) {
    return contained(file.parent_path(), ".edup-nhoe-359320-owner");
}

fs::path account_lock_path(const fs::path& file) {
    return contained(file.parent_path(), ".edup-nhoe-359320.lock");
}

bool owned_by_other(const fs::path& game, const fs::path& file) {
    const auto owner = read_if_exists(owner_path(file), 32768);
    return owner && *owner != utf8(game);
}

void require_steam_owner(const fs::path& game, const fs::path& file) {
    if (owned_by_other(game, file)) {
        throw std::runtime_error("Another game folder manages this Steam account's Elite Launch Options. Remove its integration first.");
    }
}

void clear_steam_owner(const fs::path& game, const fs::path& file) {
    const auto owner_file = owner_path(file);
    if (read_if_exists(owner_file, 32768) == utf8(game)) {
        remove_file(owner_file);
    }
}

void require_completed_deployment(const fs::path& game, const Json& receipt) {
    if (path_exists(contained(game, journal_directory)) || receipt.value("uninstall_pending", false)) {
        throw std::runtime_error("Recover the interrupted installation or uninstall before changing launch setup.");
    }
}

std::string stamp() {
    return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

#ifdef _WIN32
constexpr wchar_t registry_key[] = L"Software\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit";

std::wstring registration_name(const fs::path& game) {
    return contained(game, "ed-vr-haptics/ed-vr-openxr.json").wstring();
}

Json registration_state(const fs::path& game) {
    const auto name = registration_name(game);
    const auto flags = RRF_RT_ANY | RRF_NOEXPAND;
    DWORD type = 0;
    DWORD size = 0;
    const auto first = RegGetValueW(HKEY_CURRENT_USER, registry_key, name.c_str(), flags, &type, nullptr, &size);
    if (first == ERROR_FILE_NOT_FOUND || first == ERROR_PATH_NOT_FOUND) {
        return nullptr;
    }
    if (first != ERROR_SUCCESS || size > 64 * 1024) {
        throw std::runtime_error("Cannot read this OpenXR registration.");
    }
    std::vector<unsigned char> bytes(size);
    if (RegGetValueW(HKEY_CURRENT_USER, registry_key, name.c_str(), flags, &type, bytes.data(), &size) != ERROR_SUCCESS) {
        throw std::runtime_error("Cannot read this OpenXR registration.");
    }
    bytes.resize(size);
    return Json{{"type", type}, {"bytes", bytes}};
}

void write_registration(const fs::path& game, const Json& state) {
    const auto name = registration_name(game);
    HKEY key = nullptr;
    if (state.is_null()) {
        auto code = RegOpenKeyExW(HKEY_CURRENT_USER, registry_key, 0, KEY_SET_VALUE, &key);
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            return;
        }
        if (code == ERROR_SUCCESS) {
            code = RegDeleteValueW(key, name.c_str());
            RegCloseKey(key);
        }
        if (code != ERROR_SUCCESS && code != ERROR_FILE_NOT_FOUND) {
            throw std::runtime_error("Cannot remove this OpenXR registration.");
        }
        return;
    }

    const auto type = state.at("type").get<DWORD>();
    const auto bytes = state.at("bytes").get<std::vector<unsigned char>>();
    if (bytes.size() > 64 * 1024 ||
        RegCreateKeyExW(HKEY_CURRENT_USER, registry_key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)
            != ERROR_SUCCESS) {
        throw std::runtime_error("Cannot open the per-user OpenXR registration.");
    }
    const auto result = RegSetValueExW(key, name.c_str(), 0, type, bytes.data(), static_cast<DWORD>(bytes.size()));
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        throw std::runtime_error("Cannot write this OpenXR registration.");
    }
}

Json desired_registration(const fs::path& game) {
    if (!plain_file(contained(game, "ed-vr-haptics/ed-vr-openxr.json"))) {
        throw std::runtime_error("Install the mod before registering OpenXR.");
    }
    return Json{{"type", REG_DWORD}, {"bytes", Json::array({0, 0, 0, 0})}};
}
#else
fs::path openxr_path() {
    const auto configured = environment("XDG_DATA_HOME");
    const auto data = configured.is_absolute() ? configured : home() / ".local/share";
    return data / "openxr/1/api_layers/implicit.d/ed-vr-haptics.json";
}

Json registration_state(const fs::path&) {
    const auto file = read_if_exists(openxr_path(), 64 * 1024);
    return file ? Json(*file) : Json(nullptr);
}

void write_registration(const fs::path&, const Json& state) {
    const auto path = openxr_path();
    if (state.is_null()) {
        remove_file(path);
    } else {
        fs::create_directories(path.parent_path());
        atomic_write(path, state.get<std::string>(), false, true);
    }
}

Json desired_registration(const fs::path& game) {
    const auto library = contained(game, "ed-vr-haptics/libed-vr-openxr.so");
    if (!plain_file(library)) {
        throw std::runtime_error("Install the mod before registering OpenXR.");
    }
    auto manifest = Json::parse(read(contained(game, "ed-vr-haptics/ed-vr-openxr.json"), 64 * 1024));
    manifest.at("api_layer").at("library_path") = utf8(library);
    return manifest.dump(2) + "\n";
}

bool equivalent_registration(const Json& current, const Json& desired) {
    try {
        const auto wanted = Json::parse(desired.get<std::string>());
        const auto present = Json::parse(current.get<std::string>());
        return wanted.at("api_layer").at("name") == present.at("api_layer").at("name") &&
               wanted.at("api_layer").at("library_path") == present.at("api_layer").at("library_path");
    } catch (const Json::exception&) {
        return false;
    }
}
#endif

std::string openxr_scope() {
#ifdef _WIN32
    return utf8(home());
#else
    return utf8(openxr_path().lexically_normal());
#endif
}

fs::path openxr_lock_path() {
    const auto config = config_directory();
    fs::create_directories(config);
    return contained(config, "openxr.lock");
}

void require_openxr_scope(const Json& record) {
    if (record.at("scope") != openxr_scope()) {
        throw std::runtime_error("Use the original user account and data directory to change this OpenXR registration.");
    }
}

void reconcile_steam(const fs::path& game, Json& receipt, bool account_locked = false) {
    if (!receipt.contains("pending_steam")) {
        return;
    }
    const auto pending = receipt.at("pending_steam");
    const auto next = pending.at("record");
    const auto root = fs::u8path(next.at("root").get<std::string>());
    const auto file = account_file(root, fs::u8path(pending.at("file").get<std::string>()), true);
    std::optional<Lock> lock;
    if (!account_locked && fs::is_directory(file.parent_path())) {
        lock.emplace(account_lock_path(file));
    }
    require_steam_stopped(root);
    const auto profile_reset = [&] {
        if (fs::is_directory(file.parent_path())) {
            clear_steam_owner(game, file);
        }
        if (receipt.contains("steam")) {
            receipt["steam"].erase(utf8(file));
        }
        receipt.erase("pending_steam");
        write_receipt(game, receipt);
    };
    if (!path_exists(file)) {
        profile_reset();
        return;
    }
    if (owned_by_other(game, file) && !steam_record(receipt, file)) {
        receipt.erase("pending_steam");
        write_receipt(game, receipt);
        return;
    }
    require_steam_owner(game, file);
    const auto bytes = read(file);
    const auto actual = digest(bytes);
    const auto options = steam_option_value(bytes);
    if (!options || options->find_first_not_of(" \t\r\n") == options->npos) {
        profile_reset();
        return;
    }
    if (pending.at("after_hash") == actual || next.at("after") == *options) {
        atomic_write(owner_path(file), utf8(game), false, true, true);
        receipt["steam"][utf8(file)] = next;
    } else if (pending.at("before_hash") == actual || pending.at("attempt_before") == *options) {
        if (!steam_record(receipt, file)) {
            clear_steam_owner(game, file);
        }
    } else {
        throw std::runtime_error("Steam settings changed during an interrupted write. Inspect Launch Options before retrying.");
    }
    receipt.erase("pending_steam");
    write_receipt(game, receipt);
}

void reconcile_openxr(const fs::path& game, Json& receipt) {
    if (!receipt.contains("pending_openxr")) {
        return;
    }
    const auto pending = receipt.at("pending_openxr");
    require_openxr_scope(pending.at("record"));
    const auto current = registration_state(game);
    if (pending.at("desired") == current) {
        if (pending.at("remove").get<bool>()) {
            receipt.erase("openxr");
        } else {
            receipt["openxr"] = pending.at("record");
        }
    } else if (pending.at("expected") != current) {
        throw std::runtime_error("OpenXR registration changed during an interrupted write. Inspect this layer before retrying.");
    }
    receipt.erase("pending_openxr");
    write_receipt(game, receipt);
}

void change_registration(const fs::path& game, Json& receipt, const Json& expected,
                         const Json& desired, const Json& record, bool remove) {
    receipt["pending_openxr"] = {{"expected", expected}, {"desired", desired}, {"record", record}, {"remove", remove}};
    write_receipt(game, receipt);
    if (registration_state(game) != expected) {
        throw std::runtime_error("OpenXR registration changed. Review the layer before retrying.");
    }
    write_registration(game, desired);
    reconcile_openxr(game, receipt);
}

void unregister_openxr(const fs::path& game, Json& receipt) {
    if (!receipt.contains("openxr")) {
        return;
    }
    const auto record = receipt.at("openxr");
    require_openxr_scope(record);
    const auto current = registration_state(game);
    if (current == record.at("installed")) {
        change_registration(game, receipt, current, record.at("previous"), record, true);
    } else {
#ifndef _WIN32
        if (!current.is_null() && equivalent_registration(current, record.at("installed"))) {
            throw std::runtime_error("The OpenXR manifest was edited and still uses this installation. Remove the manifest before reinstalling or uninstalling.");
        }
#endif
        receipt.erase("openxr");
        write_receipt(game, receipt);
    }
}

} // namespace

std::vector<SteamAccount> steam_accounts(const fs::path& root) {
    std::vector<SteamAccount> result;
    if (!root.is_absolute() || !fs::is_directory(root)) {
        return result;
    }
    const auto actual_root = fs::canonical(root);
    std::map<std::uint64_t, std::string> names;
    try {
        const auto login = read_if_exists(actual_root / "config/loginusers.vdf", 4 * 1024 * 1024);
        if (login) {
            const auto entries = parse_vdf(*login);
            if (const auto* users = vdf_child(entries, "users")) {
                constexpr std::uint64_t steam_base = 76561197960265728ULL;
                for (const auto& user : users->children) {
                    const auto number = account_id(user.key);
                    if (number <= steam_base || number - steam_base > UINT32_MAX || !user.block) {
                        continue;
                    }
                    auto name = field(user, "PersonaName");
                    if (name.empty()) {
                        name = field(user, "AccountName");
                    }
                    names[number - steam_base] = std::move(name);
                }
            }
        }
    } catch (const std::exception&) {
        // The userdata directory still identifies accounts when no display names are available.
    }

    const auto userdata = contained(actual_root, "userdata");
    if (!fs::is_directory(userdata)) {
        return result;
    }
    for (const auto& entry : fs::directory_iterator(userdata, fs::directory_options::skip_permission_denied)) {
        const auto id = utf8(entry.path().filename());
        const auto number = account_id(id);
        if (number == 0 || number > UINT32_MAX) {
            continue;
        }
        try {
            const auto file = contained(actual_root, "userdata/" + id + "/config/localconfig.vdf");
            if (!plain_file(file)) {
                continue;
            }
            const auto name = names.find(number);
            result.push_back({file, name == names.end() || name->second.empty() ?
                "Steam account " + id : name->second + " (" + id + ")"});
        } catch (const fs::filesystem_error&) {
            // Skip stale account data.
        }
    }
    std::sort(result.begin(), result.end(), [](const SteamAccount& first, const SteamAccount& second) {
        return first.configuration < second.configuration;
    });
    return result;
}

LaunchEdit preview_steam(const fs::path& game, const fs::path& steam_root,
                         const fs::path& configuration, bool vr) {
    const auto file = account_file(steam_root, configuration);
    const auto receipt = load_receipt(game);
    if (receipt.empty()) {
        throw std::runtime_error("Install the mod before applying Steam Launch Options.");
    }
    require_completed_deployment(game, receipt);
    if (receipt.contains("pending_steam")) {
        throw std::runtime_error("A Steam write was interrupted. Use installer recovery before previewing another change.");
    }
    require_steam_stopped(steam_root);
    require_steam_owner(game, file);
    return steam_edit(read(file), game, vr, steam_record(receipt, file));
}

void apply_steam(const fs::path& game, const fs::path& steam_root, const fs::path& configuration,
                 const LaunchEdit& preview) {
    const Lock lock(contained(game, ".edup-nhoe.lock"));
    const auto file = account_file(steam_root, configuration);
    auto receipt = load_receipt(game);
    if (receipt.empty() || receipt.contains("pending_steam")) {
        throw std::runtime_error("Install or recover the mod before applying Steam Launch Options.");
    }
    require_completed_deployment(game, receipt);
    const Lock account_lock(account_lock_path(file));
    require_steam_stopped(steam_root);
    require_steam_owner(game, file);
    const auto previous = steam_record(receipt, file);
    const auto current = steam_edit(read(file), game, preview.vr, previous);
    if (current.before_document != preview.before_document || current.after_document != preview.after_document) {
        throw std::runtime_error("Steam settings changed. Preview the update again.");
    }
    if (current.before_document == current.after_document) {
        return;
    }
    const auto backup = file.parent_path() / ("localconfig.vdf.edup-nhoe.bak." + stamp());
    // Steam user data can contain private information outside the patched field.
    fs::copy_file(file, backup);
    if (read(backup) != preview.before_document) {
        throw std::runtime_error("Steam settings changed while making the recovery copy. Preview them again.");
    }
    const auto record = Json{
        {"root", utf8(fs::canonical(steam_root))}, {"before", current.baseline}, {"after", current.after},
        {"added_value", current.added_value || (previous && previous->at("added_value").get<bool>() &&
            previous->at("after") == current.before)},
        {"wrapper", utf8(game / "ed-vr-haptics/launch-with-vr.sh")}
    };
    receipt["pending_steam"] = {{"record", record}, {"file", utf8(file)},
        {"attempt_before", current.added_value ? Json(nullptr) : Json(current.before)},
        {"before_hash", digest(preview.before_document)}, {"after_hash", digest(preview.after_document)}};
    write_receipt(game, receipt);
    require_steam_stopped(steam_root);
    if (read(file) != preview.before_document) {
        throw std::runtime_error("Steam settings changed. Use recovery and preview them again.");
    }
    atomic_write(owner_path(file), utf8(game), false, true, true);
    atomic_write(file, current.after_document, false, true);
    reconcile_steam(game, receipt, true);
}

bool openxr_registered(const fs::path& game) {
    const auto receipt = load_receipt(game);
    return receipt.contains("openxr") && receipt.at("openxr").at("scope") == openxr_scope() &&
           registration_state(game) == receipt.at("openxr").at("installed");
}

void set_openxr(const fs::path& game, bool enabled) {
    require_game_stopped();
    if (enabled) {
        validate_game(game);
    }
    const Lock lock(contained(game, ".edup-nhoe.lock"));
    auto receipt = load_receipt(game);
    if (receipt.empty()) {
        throw std::runtime_error("Install the mod before changing OpenXR registration.");
    }
    require_completed_deployment(game, receipt);
    const Lock user_lock(openxr_lock_path());
    if (receipt.contains("openxr")) {
        require_openxr_scope(receipt.at("openxr"));
    }
    reconcile_openxr(game, receipt);
    if (!enabled) {
        unregister_openxr(game, receipt);
        return;
    }

    const auto expected = registration_state(game);
    const auto desired = desired_registration(game);
    if (expected == desired) {
        if (!receipt.contains("openxr") || receipt.at("openxr").at("scope") != openxr_scope() ||
            receipt.at("openxr").at("installed") != desired) {
            receipt["openxr"] = Json{{"scope", openxr_scope()}, {"previous", expected}, {"installed", desired}};
            write_receipt(game, receipt);
        }
        return;
    }
#ifndef _WIN32
    if (!expected.is_null() && !equivalent_registration(expected, desired)) {
        throw std::runtime_error("This OpenXR manifest belongs to another installation. Choose that game folder or manage the manifest manually.");
    }
#endif
    const auto previous = receipt.contains("openxr") && receipt.at("openxr").at("installed") == expected ?
                          receipt.at("openxr").at("previous") : expected;
    change_registration(game, receipt, expected, desired,
                        Json{{"scope", openxr_scope()}, {"previous", previous}, {"installed", desired}}, false);
}

void preflight_remove_integrations(const fs::path& game, const Json& receipt) {
    if (receipt.contains("steam")) {
        const auto& accounts = receipt.at("steam");
        for (auto it = accounts.begin(); it != accounts.end(); ++it) {
            const auto root = fs::u8path(it.value().at("root").get<std::string>());
            const auto recorded_file = fs::u8path(it.key());
            if (!path_exists(recorded_file)) {
                continue;
            }
            const auto file = account_file(root, recorded_file);
            require_steam_stopped(root);
            if (!owned_by_other(game, file)) {
                steam_undo(read(file), it.value());
            }
        }
    }
    if (receipt.contains("openxr")) {
        require_openxr_scope(receipt.at("openxr"));
#ifndef _WIN32
        const auto current = registration_state(game);
        const auto installed = receipt.at("openxr").at("installed");
        if (!current.is_null() && current != installed && equivalent_registration(current, installed)) {
            throw std::runtime_error("The OpenXR manifest was edited and still uses this installation. Remove the manifest before uninstalling.");
        }
#endif
    }
}

void remove_integrations(const fs::path& game, Json& receipt) {
    recover_integrations(game, receipt);
    if (receipt.contains("steam")) {
        const auto accounts = receipt.at("steam");
        for (auto it = accounts.begin(); it != accounts.end(); ++it) {
            const auto root = fs::u8path(it.value().at("root").get<std::string>());
            const auto recorded_file = fs::u8path(it.key());
            const auto file = account_file(root, recorded_file, true);
            if (!path_exists(file)) {
                if (fs::is_directory(file.parent_path())) {
                    const Lock lock(account_lock_path(file));
                    if (path_exists(file)) {
                        throw std::runtime_error("Steam recreated its configuration. Exit Steam and retry.");
                    }
                    clear_steam_owner(game, file);
                }
                receipt["steam"].erase(it.key());
                write_receipt(game, receipt);
                continue;
            }
            const Lock lock(account_lock_path(file));
            require_steam_stopped(root);
            if (owned_by_other(game, file)) {
                receipt["steam"].erase(it.key());
                write_receipt(game, receipt);
                continue;
            }
            const auto before = read(file);
            const auto after = steam_undo(before, it.value());
            if (before != after) {
                require_steam_stopped(root);
                if (read(file) != before) {
                    throw std::runtime_error("Steam settings changed during uninstall. Close Steam and try again.");
                }
                atomic_write(file, after, false, true);
            }
            clear_steam_owner(game, file);
            receipt["steam"].erase(it.key());
            write_receipt(game, receipt);
        }
    }
    if (receipt.contains("openxr")) {
        const Lock lock(openxr_lock_path());
        unregister_openxr(game, receipt);
    }
}

void recover_integrations(const fs::path& game, Json& receipt) {
    reconcile_steam(game, receipt);
    if (receipt.contains("pending_openxr")) {
        const Lock lock(openxr_lock_path());
        reconcile_openxr(game, receipt);
    }
}

} // namespace nhoe
