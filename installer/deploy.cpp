#include "installer.hpp"
#include "edtrace/controller_choice.hpp"
#include "prior_releases.hpp"

#include <algorithm>
#include <exception>
#include <set>
#include <stdexcept>

namespace nhoe {
namespace {

constexpr std::string_view proxy_name = "dinput8.dll";
constexpr std::string_view foreign_backup = "dinput8.dll.edup-nhoe-backup";
constexpr std::string_view config_name = "nhoe.ini";
constexpr std::string_view legacy_config_name = "ed-onfoot-haptics.ini";
constexpr std::string_view launch_wrapper = "ed-vr-haptics/launch-with-vr.sh";
constexpr std::string_view launch_passthrough = "#!/bin/sh\nexec \"$@\"\n";

bool user_config(std::string_view name) {
    return name == config_name || name == legacy_config_name;
}
constexpr std::string_view config_backup = "nhoe.ini.edup-nhoe-backup";

const fs::path target_lock(const fs::path& game) {
    return contained(game, ".edup-nhoe.lock");
}

std::optional<std::string> current_hash(const fs::path& path) {
    if (!path_exists(path)) {
        return {};
    }
    if (!plain_file(path)) {
        throw std::runtime_error("Expected a regular file: " + utf8(path));
    }
    if (fs::file_size(path) > package_limit) {
        throw std::runtime_error("Cannot manage this oversized file: " + utf8(path));
    }
    return digest_file(path);
}

bool transaction_destination(std::string_view name) {
    return payload_destination(name) || name == receipt_name || name == foreign_backup || name == config_backup;
}

std::string hash_field(const Json& entry, const char* field) {
    const auto value = entry.at(field).get<std::string>();
    if (!value.empty() && !is_digest(value)) {
        throw std::runtime_error("Invalid installer checksum.");
    }
    return value;
}

struct Change {
    std::string name;
    std::optional<std::string> desired;
    std::string expected;
};

void plan_change(std::vector<Change>& changes, const fs::path& game, std::string_view name,
                 std::optional<std::string> desired) {
    const auto path = contained(game, name);
    const auto before = current_hash(path);
    if (!before && !desired) {
        return;
    }
    changes.push_back({std::string(name), std::move(desired), before.value_or("")});
}

fs::path stage_file(const fs::path& stage, std::size_t index, const char* phase) {
    return contained(stage, std::string(phase) + "-" + std::to_string(index));
}

void clean_stage(const fs::path& stage) {
    if (!path_exists(stage)) {
        return;
    }
    for (const auto& entry : fs::directory_iterator(stage)) {
        const auto name = utf8(entry.path().filename());
        const auto dash = name.find('-');
        if (name == "journal.json") {
            continue;
        }
        if (name.compare(0, 12, ".edup-write-") != 0 &&
            (dash == name.npos || (name.substr(0, dash) != "before" && name.substr(0, dash) != "after") ||
             dash + 1 == name.size() || name.find_first_not_of("0123456789", dash + 1) != name.npos)) {
            throw std::runtime_error("Unexpected file in the recovery folder: " + name);
        }
        remove_file(entry.path());
    }
    remove_file(contained(stage, "journal.json"));
    fs::remove(stage);
    sync_directory(stage.parent_path());
}

std::optional<unsigned> file_mode(const fs::path& file) {
#ifdef _WIN32
    (void)file;
    return {};
#else
    if (path_exists(file)) {
        return static_cast<unsigned>(fs::status(file).permissions()) & 0777;
    }
    return {};
#endif
}

void set_mode(const fs::path& file, const Json& entry) {
#ifndef _WIN32
    if (entry.contains("mode")) {
        const auto mode = entry.at("mode").get<unsigned>();
        if (mode > 0777) {
            throw std::runtime_error("Invalid saved file permissions.");
        }
        fs::permissions(file, static_cast<fs::perms>(mode));
    }
#else
    (void)file;
    (void)entry;
#endif
}

void recover_locked(const fs::path& game) {
    const auto stage = contained(game, journal_directory);
    if (!path_exists(stage)) {
        return;
    }
    const auto saved = read_if_exists(contained(stage, "journal.json"));
    if (!saved) {
        clean_stage(stage);
        return;
    }
    const auto journal = Json::parse(*saved);
    const auto& files = journal.at("files");
    if (journal.at("schema") != 1 || !files.is_array() || files.size() > 40) {
        throw std::runtime_error("The interrupted installer transaction needs manual recovery.");
    }
    if (!journal.at("committed").get<bool>()) {
        std::set<std::string> unique;
        for (std::size_t i = 0; i < files.size(); ++i) {
            const auto& item = files.at(i);
            const auto name = item.at("path").get<std::string>();
            if (!transaction_destination(name) || !unique.insert(name).second) {
                throw std::runtime_error("Invalid installer recovery file list.");
            }
            const auto before = hash_field(item, "before");
            const auto after = hash_field(item, "after");
            const auto target = contained(game, name);
            const auto actual = current_hash(target).value_or("");
            if (actual != before && actual != after) {
                throw std::runtime_error("A file changed since installation stopped: " + name);
            }
            if (!before.empty() && current_hash(stage_file(stage, i, "before")) != before) {
                throw std::runtime_error("A recovery copy fails its checksum: " + name);
            }
        }
        for (auto i = files.size(); i > 0; --i) {
            const auto& item = files.at(i - 1);
            const auto name = item.at("path").get<std::string>();
            const auto before = hash_field(item, "before");
            const auto target = contained(game, name);
            if (before.empty()) {
                remove_file(target);
            } else {
                if (current_hash(target) != before) {
                    atomic_write(target, read(stage_file(stage, i - 1, "before")), executable_destination(name),
                                 false, name == receipt_name);
                }
                set_mode(target, item);
            }
        }
        auto rolled_back = journal;
        rolled_back["committed"] = true;
        atomic_write(contained(stage, "journal.json"), rolled_back.dump());
    }
    clean_stage(stage);
}

void run_transaction(const fs::path& game, const std::vector<Change>& changes) {
    const auto stage = contained(game, journal_directory);
    if (!fs::create_directory(stage)) {
        throw std::runtime_error("Another installation transaction requires recovery.");
    }
    sync_directory(game);
    const auto journal_file = contained(stage, "journal.json");
    Json journal = {{"schema", 1}, {"committed", false}, {"files", Json::array()}};
    try {
        for (std::size_t i = 0; i < changes.size(); ++i) {
            const auto& change = changes.at(i);
            const auto target = contained(game, change.name);
            Json record = {{"path", change.name}, {"before", change.expected}, {"after", ""}};
            if (const auto mode = file_mode(target)) {
                record["mode"] = *mode;
            }
            const auto old = read_if_exists(target);
            if ((old ? digest(*old) : "") != change.expected) {
                throw std::runtime_error("A file changed during preparation: " + change.name);
            }
            if (old) {
                atomic_write(stage_file(stage, i, "before"), *old, false, false, true);
            }
            if (change.desired) {
                record["after"] = digest(*change.desired);
                atomic_write(stage_file(stage, i, "after"), *change.desired, false, false, true);
            }
            journal["files"].push_back(std::move(record));
        }
        atomic_write(journal_file, journal.dump());

        require_game_stopped();
        for (std::size_t i = 0; i < changes.size(); ++i) {
            const auto& change = changes.at(i);
            const auto target = contained(game, change.name);
            if (current_hash(target).value_or("") != change.expected) {
                throw std::runtime_error("A file changed during installation: " + change.name);
            }
            if (change.desired) {
                const auto staged = read(stage_file(stage, i, "after"));
                const auto after = journal["files"][i]["after"].get<std::string>();
                if (digest(staged) != after) {
                    throw std::runtime_error("An installation staging file fails its checksum: " + change.name);
                }
                if (fs::create_directories(target.parent_path())) {
                    sync_directory(target.parent_path().parent_path());
                }
                atomic_write(target, staged, executable_destination(change.name), change.name == config_name,
                             change.name == receipt_name);
            } else {
                remove_file(target);
            }
        }
        journal["committed"] = true;
        atomic_write(journal_file, journal.dump());
    } catch (...) {
        const auto reason = std::current_exception();
        try {
            recover_locked(game);
        } catch (const std::exception& failure) {
            throw std::runtime_error(std::string("Installation stopped. Recovery needs attention. ") + failure.what());
        }
        std::rethrow_exception(reason);
    }
    clean_stage(stage);
}

InstallStatus inspect_install(const fs::path& game, const Json& receipt) {
    InstallStatus result;
    result.legacy_config = path_exists(contained(game, "ed-onfoot-haptics.ini"));
    result.recovery_pending = path_exists(contained(game, journal_directory)) ||
                              receipt.contains("pending_steam") || receipt.contains("pending_openxr") ||
                              receipt.value("uninstall_pending", false);
    result.receipt = !receipt.empty();
    if (result.receipt) {
        result.version = receipt.at("version").get<std::string>();
        result.proxy = receipt.at("proxy").get<std::string>();
    }
    const auto proxy = contained(game, proxy_name);
    if (path_exists(proxy)) {
        if (!plain_file(proxy)) {
            throw std::runtime_error("dinput8.dll is not a regular file.");
        }
        const auto info = inspect_pe(proxy);
        const auto owned = receipt.contains("files") && receipt.at("files").contains(proxy_name) &&
                           current_hash(proxy) == receipt.at("files").at(proxy_name).at("hash").get<std::string>();
        result.damaged_proxy = result.receipt && !owned && !info.x64;
        result.foreign = !info.nhoe && !owned && !result.damaged_proxy;
        if (info.nhoe && !result.receipt) {
            result.proxy = info.chain ? "chain" : "standalone";
        }
        result.can_replace_foreign = result.foreign && !result.receipt && result.proxy != "chain" &&
                                     !path_exists(contained(game, foreign_backup));
    }
    return result;
}

void check_chain(const fs::path& game) {
    for (const auto* name : {"ed_rumble_dinput8_previous.dll", "elite_dinput8.dll"}) {
        const auto file = contained(game, name);
        if (!plain_file(file)) {
            throw std::runtime_error(std::string("The DirectInput chain is missing ") + name + ".");
        }
        const auto info = inspect_pe(file);
        if (!info.x64 || !info.dll) {
            throw std::runtime_error(std::string("The DirectInput chain has an invalid ") + name + ".");
        }
    }
}

bool valid_commit(std::string_view value) {
    return value.size() == 40 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

void complete_uninstall(const fs::path& game, Json& receipt) {
    remove_integrations(game, receipt);
    remove_file(contained(game, receipt_name));
    for (const auto* name : {"ed-vr-haptics/resources", "ed-vr-haptics"}) {
        const auto path = contained(game, name);
        std::error_code ignored;
        if (fs::is_directory(path, ignored) && fs::is_empty(path, ignored)) {
            fs::remove(path, ignored);
        }
    }
}

} // namespace

Json load_receipt(const fs::path& game) {
    const auto data = read_if_exists(contained(game, receipt_name), 1024 * 1024);
    if (!data) {
        return Json::object();
    }
    auto receipt = Json::parse(*data);
    const auto& files = receipt.at("files");
    const auto version = parse_version(receipt.at("version").get<std::string>());
    const auto commit = receipt.at("source_commit").get<std::string>();
    const bool recorded = valid_commit(commit) || (commit.empty() && version < parse_version("0.13.0-preview.1"));
    if (receipt.at("schema") != 1 || receipt.at("platform") != platform ||
        (receipt.at("proxy") != "chain" && receipt.at("proxy") != "standalone") ||
        !recorded ||
        !files.is_object() || !files.contains(proxy_name)) {
        throw std::runtime_error("The install receipt is invalid. Check the selected game folder.");
    }
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (!payload_destination(it.key()) || !is_digest(it.value().at("hash").get<std::string>()) ||
            !it.value().at("owned").is_boolean()) {
            throw std::runtime_error("The install receipt contains an invalid file entry.");
        }
    }
    for (const auto& field : {"foreign_backup_hash", "config_backup_hash"}) {
        if (receipt.contains(field) && !is_digest(receipt.at(field).get<std::string>())) {
            throw std::runtime_error("The install receipt contains an invalid backup entry.");
        }
    }
    return receipt;
}

void write_receipt(const fs::path& game, const Json& receipt) {
    atomic_write(contained(game, receipt_name), receipt.dump(2) + "\n", false, true, true);
}

std::optional<fs::path> managed_folder(const fs::path& selected) {
    if (selected.empty() || !fs::is_directory(selected)) {
        return {};
    }
    const auto game = fs::canonical(selected);
    if (path_exists(contained(game, journal_directory)) || !load_receipt(game).empty()) {
        return game;
    }
    return {};
}

InstallStatus install_status(const fs::path& game) {
    return inspect_install(game, load_receipt(game));
}

std::vector<std::string> verify_install(const fs::path& game) {
    const auto receipt = load_receipt(game);
    if (receipt.empty()) {
        throw std::runtime_error("This installation has no installer receipt.");
    }
    std::vector<std::string> problems;
    const auto& entries = receipt.at("files");
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        const auto target = contained(game, it.key());
        const auto actual = current_hash(target);
        if (!actual) {
            problems.push_back("Missing " + it.key());
        } else if (!user_config(it.key()) && it.value().at("hash") != actual.value()) {
            problems.push_back("Changed " + it.key());
        }
#ifndef _WIN32
        else if (executable_destination(it.key()) &&
                 (static_cast<unsigned>(fs::status(target).permissions()) & 0111) != 0111) {
            problems.push_back("Missing execute permission on " + it.key());
        }
#endif
    }
    return problems;
}

namespace {
std::string_view trim_config(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}

struct ControllerSetting {
    std::optional<std::string> id;
    std::vector<std::pair<std::size_t, std::size_t>> values;
    std::optional<std::size_t> section_end;
};

ControllerSetting find_controller_setting(std::string_view ini) {
    ControllerSetting result;
    bool controller = false;
    std::size_t offset = ini.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
    while (offset < ini.size()) {
        const auto newline = ini.find('\n', offset);
        const auto end = newline == std::string_view::npos ? ini.size() : newline;
        const auto line = ini.substr(offset, end - offset);
        const auto content = trim_config(line.substr(0, line.find_first_of(";#")));
        if (!content.empty() && content.front() == '[') {
            const auto close = content.find(']');
            if (close != std::string_view::npos)
                controller = lower(std::string(trim_config(content.substr(1, close - 1)))) == "controller";
        } else if (controller) {
            const auto equal = content.find('=');
            if (equal != std::string_view::npos &&
                lower(std::string(trim_config(content.substr(0, equal)))) == "deviceid") {
                const auto tail = content.substr(equal + 1);
                const auto value = trim_config(tail);
                result.id = std::string(value);
                const auto location = value.empty() ? tail.data() + tail.size() : value.data();
                result.values.emplace_back(static_cast<std::size_t>(location - ini.data()), value.size());
            }
        }
        offset = end < ini.size() ? end + 1 : end;
        if (controller) result.section_end = offset;
    }
    return result;
}

bool utf16_config(std::string_view ini) {
    return ini.substr(0, 2) == "\xff\xfe";
}

std::string config_ascii(std::string_view ini) {
    if (!utf16_config(ini)) return std::string(ini);
    std::string ascii;
    ascii.reserve((ini.size() - 2) / 2);
    for (std::size_t i = 2; i + 1 < ini.size(); i += 2) {
        const auto low = static_cast<unsigned char>(ini[i]);
        ascii += ini[i + 1] == 0 && low < 128 ? static_cast<char>(low) : ' ';
    }
    return ascii;
}

std::string update_controller_setting(std::string ini, std::string_view id) {
    if (!edtrace::IsControllerId(id)) throw std::runtime_error("Choose a valid controller.");
    const bool utf16 = utf16_config(ini);
    const auto ascii = config_ascii(ini);
    const auto setting = find_controller_setting(ascii);
    const auto replace = [&](std::size_t offset, std::size_t size, std::string_view value) {
        if (!utf16) {
            ini.replace(offset, size, value);
        } else {
            std::string wide;
            wide.reserve(value.size() * 2);
            for (const auto c : value) { wide += c; wide += '\0'; }
            ini.replace(2 + offset * 2, size * 2, wide);
        }
    };
    if (!setting.values.empty()) {
        for (auto item = setting.values.rbegin(); item != setting.values.rend(); ++item)
            replace(item->first, item->second, id);
    } else {
        const auto newline = ascii.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        const auto at = setting.section_end.value_or(ascii.size());
        std::string addition;
        if (at && ascii[at - 1] != '\n') addition += newline;
        if (!setting.section_end) addition += std::string("[Controller]") + newline;
        addition += "DeviceId=";
        addition += id;
        addition += newline;
        replace(at, 0, addition);
    }
    return ini;
}
}

std::optional<std::string> saved_controller(const fs::path& game) {
    const auto ini = read_if_exists(contained(game, config_name), 1024 * 1024);
    if (!ini) return std::nullopt;
    auto id = find_controller_setting(config_ascii(*ini)).id.value_or("auto");
    std::transform(id.begin(), id.end(), id.begin(), edtrace::ControllerLower);
    return id;
}

void save_controller(const fs::path& game, std::string_view id) {
    require_game_stopped();
    validate_game(game);
    const Lock lock(target_lock(game));
    recover_locked(game);
    const auto path = contained(game, config_name);
    const auto original = read(path, 1024 * 1024);
    const auto edited = update_controller_setting(original, id);
    if (edited == original) return;
    auto receipt = load_receipt(game);
    std::vector<Change> changes;
    changes.push_back({std::string(config_name), edited, digest(original)});
    if (!receipt.empty() && receipt.at("files").contains(config_name.data())) {
        auto& entry = receipt.at("files").at(config_name.data());
        if (entry.at("owned") == true && entry.at("hash") == digest(original)) {
            entry["hash"] = digest(edited);
            plan_change(changes, game, receipt_name, receipt.dump(2) + "\n");
        }
    }
    run_transaction(game, changes);
}

void install(const fs::path& game, const Payload& payload, InstallOptions options) {
    require_game_stopped();
    validate_game(game);
    const Lock lock(target_lock(game));
    recover_locked(game);
    auto existing = load_receipt(game);
    if (existing.value("uninstall_pending", false)) {
        throw std::runtime_error("Finish the interrupted uninstall before installing again.");
    }
    recover_integrations(game, existing);
    const auto current = inspect_install(game, existing);
    const auto repairing_version = current.receipt && payload.version == current.version &&
                                   existing.at("source_commit") == payload.source_commit;
    if (options.repair && !repairing_version) {
        throw std::runtime_error("Select the release ZIP for the installed version to repair it.");
    }
    if (current.receipt && parse_version(payload.version) < parse_version(current.version)) {
        throw std::runtime_error("Select the installed version or a newer release.");
    }

    auto receipt = existing;
    receipt["schema"] = 1;
    receipt["version"] = payload.version;
    receipt["platform"] = platform;
    receipt["source_commit"] = payload.source_commit;
    const bool chain = current.proxy == "chain";
    if (chain) {
        check_chain(game);
    }
    if (!chain && current.proxy.empty() && !current.foreign &&
        (path_exists(contained(game, "ed_rumble_dinput8_previous.dll")) ||
         path_exists(contained(game, "elite_dinput8.dll")))) {
        throw std::runtime_error("A DirectInput chain may be incomplete. Restore its proxy before upgrading.");
    }
    receipt["proxy"] = chain ? "chain" : "standalone";
    receipt["files"] = Json::object();

    std::vector<Change> changes;
    if (current.damaged_proxy && !options.repair) {
        throw std::runtime_error("The installed DirectInput proxy has changed. Repair it before updating.");
    }
    if (current.foreign) {
        if (!options.replace_foreign || chain || current.receipt || path_exists(contained(game, foreign_backup))) {
            throw std::runtime_error("Another dinput8.dll is present. Back it up before replacing it.");
        }
        const auto bytes = read(contained(game, proxy_name));
        receipt["foreign_backup_hash"] = digest(bytes);
        plan_change(changes, game, foreign_backup, bytes);
    }

    auto paths = payload_destinations();
    if (payload.files.count(legacy_config_name.data())) {
        if (options.reset_config || options.controller_device) {
            throw std::runtime_error("Use the current package to configure nhoe.ini.");
        }
        const auto legacy_config = std::find(paths.begin(), paths.end(), config_name);
        *legacy_config = legacy_config_name;
    }
    std::rotate(paths.begin(), paths.begin() + 1, paths.end());
    for (const auto& name : paths) {
        const auto& packaged = payload.files.at(chain && name == proxy_name ? "Existing-chain/dinput8.dll" : name);
        const auto target = contained(game, name);
        const auto current_hash_value = current_hash(target);
        const auto migrated = name == config_name && !current_hash_value && !options.reset_config ?
            read_if_exists(contained(game, legacy_config_name), 1024 * 1024) : std::nullopt;
        const auto& bytes = migrated ? *migrated : packaged;
        const auto expected = digest(bytes);
        const bool select_controller = name == config_name && options.controller_device.has_value();
        const bool previously_seen = current.receipt && existing.at("files").contains(name);
        const bool previously_owned = previously_seen && existing.at("files").at(name).at("owned").get<bool>();
        const bool config = user_config(name);
        if (config && current_hash_value && !options.reset_config) {
            receipt["files"][name] = {{"hash", previously_owned ?
                existing.at("files").at(name).at("hash").get<std::string>() : *current_hash_value},
                {"owned", previously_owned}};
            if (select_controller) {
                const auto original = read(target, 1024 * 1024);
                const auto edited = update_controller_setting(original, *options.controller_device);
                if (edited != original) {
                    if (previously_owned && receipt["files"][name]["hash"] == *current_hash_value)
                        receipt["files"][name]["hash"] = digest(edited);
                    plan_change(changes, game, name, edited);
                }
            }
            continue;
        }

        const bool manual_support = !current.receipt && !current.foreign && !current.proxy.empty() &&
                                    name.compare(0, 14, "ed-vr-haptics/") == 0;
        const bool known_support = manual_support && current_hash_value &&
            (*current_hash_value == expected ||
             std::any_of(std::begin(prior_release_support), std::end(prior_release_support), [&](const auto& known) {
                 return known.first == name && known.second == *current_hash_value;
             }));
        const bool prior_passthrough = name == launch_wrapper && current_hash_value == digest(launch_passthrough);
        bool owned = !migrated && (!current_hash_value || previously_owned || name == proxy_name ||
                                  known_support || prior_passthrough);
        if (config && current_hash_value) {
            if (path_exists(contained(game, config_backup))) {
                throw std::runtime_error("Move the existing nhoe.ini backup before resetting settings again.");
            }
            const auto original = read(target);
            receipt["config_backup_hash"] = digest(original);
            plan_change(changes, game, config_backup, original);
            owned = true;
        }
        if (current_hash_value && !owned && *current_hash_value != expected) {
            throw std::runtime_error("A file from another installation blocks this update: " + name);
        }
        if (current_hash_value && previously_seen && !config && name != proxy_name &&
            existing.at("files").at(name).at("hash") != *current_hash_value && !options.repair) {
            throw std::runtime_error("A managed file has changed. Verify and repair it before updating: " + name);
        }
        receipt["files"][name] = {{"hash", expected}, {"owned", owned}};
        if (select_controller) {
            const auto edited = update_controller_setting(bytes, *options.controller_device);
            const auto edited_hash = digest(edited);
            receipt["files"][name]["hash"] = edited_hash;
            if (current_hash_value != edited_hash) plan_change(changes, game, name, edited);
        } else if ((owned || migrated) && (current_hash_value != expected || executable_destination(name))) {
            plan_change(changes, game, name, bytes);
        }
    }
    plan_change(changes, game, receipt_name, receipt.dump(2) + "\n");
    run_transaction(game, changes);
}

std::vector<std::string> uninstall(const fs::path& game, bool remove_config, bool remove_vr_wrapper) {
    require_game_stopped();
    const Lock lock(target_lock(game));
    recover_locked(game);
    auto receipt = load_receipt(game);
    if (receipt.empty()) {
        throw std::runtime_error("This installation has no installer receipt.");
    }
    if (receipt.value("uninstall_pending", false)) {
        const auto preserved = receipt.at("uninstall_preserved").get<std::vector<std::string>>();
        complete_uninstall(game, receipt);
        return preserved;
    }
    recover_integrations(game, receipt);
    preflight_remove_integrations(game, receipt);
    std::vector<Change> changes;
    std::vector<std::string> preserved;
    const auto& entries = receipt.at("files");
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (!it.value().at("owned").get<bool>()) {
            continue;
        }
        const auto& name = it.key();
        const auto target = contained(game, name);
        const auto actual = current_hash(target);
        if (actual && it.value().at("hash") != *actual) {
            if (name == proxy_name) {
                throw std::runtime_error("dinput8.dll has changed. Repair it or move it aside before uninstalling.");
            }
            preserved.push_back("Kept modified " + name);
            continue;
        }
        if (name == proxy_name && receipt.contains("foreign_backup_hash")) {
            const auto backup = contained(game, foreign_backup);
            if (!plain_file(backup) || receipt.at("foreign_backup_hash") != digest_file(backup)) {
                throw std::runtime_error("The DirectInput backup is missing or changed. Restore it before uninstalling.");
            }
            plan_change(changes, game, name, read(backup));
            plan_change(changes, game, foreign_backup, {});
        } else if (name == config_name && receipt.contains("config_backup_hash")) {
            const auto backup = contained(game, config_backup);
            if (!plain_file(backup) || receipt.at("config_backup_hash") != digest_file(backup)) {
                throw std::runtime_error("The settings backup is missing or changed. Check it before uninstalling.");
            }
            plan_change(changes, game, name, read(backup));
            plan_change(changes, game, config_backup, {});
        } else if (name == launch_wrapper && !remove_vr_wrapper) {
            plan_change(changes, game, name, std::string(launch_passthrough));
            preserved.push_back("Kept a launch script so manual SteamVR options can still start Elite.");
        } else if (!user_config(name) || remove_config) {
            plan_change(changes, game, name, {});
        }
    }
    receipt["uninstall_pending"] = true;
    receipt["uninstall_preserved"] = preserved;
    plan_change(changes, game, receipt_name, receipt.dump(2) + "\n");
    run_transaction(game, changes);
    complete_uninstall(game, receipt);
    return preserved;
}

void recover(const fs::path& game) {
    require_game_stopped();
    const Lock lock(target_lock(game));
    recover_locked(game);
    auto receipt = load_receipt(game);
    if (receipt.value("uninstall_pending", false)) {
        complete_uninstall(game, receipt);
    } else {
        recover_integrations(game, receipt);
    }
}

} // namespace nhoe
