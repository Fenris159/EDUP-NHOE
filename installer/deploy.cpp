#include "installer.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/proxy_chain.hpp"
#include "edtrace/seat.hpp"
#include "prior_releases.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <set>
#include <stdexcept>
#include <system_error>

namespace nhoe {
namespace {

constexpr std::string_view proxy_name = "dinput8.dll";
constexpr std::string_view foreign_backup = "dinput8.dll.edup-nhoe-backup";
constexpr std::string_view early_chain_target = edtrace::kEarlyChainTargetName;
constexpr std::string_view legacy_chain_target = edtrace::kLegacyEarlyChainTargetName;
constexpr std::string_view inputchain_dir = edtrace::kInputChainSubdir;
constexpr std::string_view config_name = "nhoe.ini";
constexpr std::string_view legacy_config_name = "ed-onfoot-haptics.ini";
constexpr std::string_view launch_wrapper = "ed-vr-haptics/launch-with-vr.sh";
constexpr std::string_view launch_passthrough = "#!/bin/sh\nexec \"$@\"\n";

bool user_config(std::string_view name) {
    return name == config_name || name == legacy_config_name;
}
bool is_early_chain_target(std::string_view name) {
    return name == early_chain_target || name == legacy_chain_target;
}
// Releases through 0.21.1 kept one backup here. Accept it when recovering their transactions.
constexpr std::string_view early_config_backup = "nhoe.ini.edup-nhoe-backup";
constexpr std::string_view config_backups = "nhoe-backups/";
constexpr std::string_view release_mark = "; Release: ";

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
    return payload_destination(name) || name == receipt_name || name == foreign_backup || name == early_config_backup ||
           is_early_chain_target(name) ||
           (name.substr(0, config_backups.size()) == config_backups &&
            name.find('/', config_backups.size()) == name.npos);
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

void run_transaction(const fs::path& game, const std::vector<Change>& changes, bool tuning=false) {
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

        if (!tuning) require_game_stopped();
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

std::string_view trim_config(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
}

struct IniSetting {
    std::optional<std::string> value;
    std::vector<std::pair<std::size_t, std::size_t>> values;
    std::optional<std::size_t> section_end;
};

bool same_name(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char left, char right) {
        return edtrace::ControllerLower(left) == edtrace::ControllerLower(right);
    });
}

struct IniLine {
    std::string_view section;
    std::string_view key; // Empty for lines without a setting.
    std::string_view value;
    std::size_t end = 0;
};

template <class Visit>
void scan_ini(std::string_view ini, Visit visit) {
    IniLine entry;
    std::size_t offset = ini.substr(0, 3) == "\xef\xbb\xbf" ? 3 : 0;
    while (offset < ini.size()) {
        const auto newline = ini.find('\n', offset);
        const auto end = newline == std::string_view::npos ? ini.size() : newline;
        const auto line = ini.substr(offset, end - offset);
        const auto content = trim_config(line.substr(0, line.find_first_of(";#")));
        entry.key = entry.value = {};
        if (!content.empty() && content.front() == '[') {
            const auto close = content.find(']');
            if (close != std::string_view::npos) entry.section = trim_config(content.substr(1, close - 1));
        } else if (const auto equal = content.find('='); equal != std::string_view::npos) {
            const auto tail = content.substr(equal + 1);
            entry.key = trim_config(content.substr(0, equal));
            entry.value = trim_config(tail);
            if (entry.value.empty()) entry.value = tail.substr(tail.size());
        }
        offset = end < ini.size() ? end + 1 : end;
        entry.end = offset;
        visit(entry);
    }
}

IniSetting find_ini_setting(std::string_view ini, std::string_view section, std::string_view key) {
    IniSetting result;
    scan_ini(ini, [&](const IniLine& line) {
        if (!same_name(line.section, section)) return;
        result.section_end = line.end;
        if (line.key.empty() || !same_name(line.key, key)) return;
        result.value = std::string(line.value);
        result.values.emplace_back(static_cast<std::size_t>(line.value.data() - ini.data()), line.value.size());
    });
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

std::string update_ini_setting(std::string ini, std::string_view section, std::string_view key,
                               std::string_view value) {
    const bool utf16 = utf16_config(ini);
    const auto ascii = config_ascii(ini);
    const auto setting = find_ini_setting(ascii, section, key);
    const auto replace = [&](std::size_t offset, std::size_t size, std::string_view text) {
        if (!utf16) {
            ini.replace(offset, size, text);
        } else {
            std::string wide;
            wide.reserve(text.size() * 2);
            for (const auto c : text) { wide += c; wide += '\0'; }
            ini.replace(2 + offset * 2, size * 2, wide);
        }
    };
    if (!setting.values.empty()) {
        for (auto item = setting.values.rbegin(); item != setting.values.rend(); ++item)
            replace(item->first, item->second, value);
    } else {
        const auto newline = ascii.find("\r\n") == std::string::npos ? "\n" : "\r\n";
        const auto at = setting.section_end.value_or(ascii.size());
        std::string addition;
        if (at && ascii[at - 1] != '\n') addition += newline;
        if (!setting.section_end) {
            addition += '[';
            addition += section;
            addition += ']';
            addition += newline;
        }
        addition += key;
        addition += '=';
        addition += value;
        addition += newline;
        replace(at, 0, addition);
    }
    return ini;
}

std::string update_controller_setting(std::string ini, std::string_view id) {
    if (!edtrace::IsControllerId(id) && !edtrace::FeedbackRoutes{}.Parse(id)) throw std::runtime_error("Choose a valid controller.");
    return update_ini_setting(std::move(ini), "Controller", "DeviceId", id);
}

std::string update_proxy_chain_setting(std::string ini, std::string_view value) {
    if (value != "none" && !edtrace::IsValidProxyChainDllPath(value)) {
        throw std::runtime_error("Choose a valid DirectInput chain DLL path or none.");
    }
    return update_ini_setting(std::move(ini), "Proxy", "ChainDll", value);
}

void validate_chain_dll_file(const fs::path& game, std::string_view relative, std::string_view label) {
    const auto file = contained(game, relative);
    if (!plain_file(file)) {
        throw std::runtime_error(std::string(label) + " is missing " + std::string(relative) + ".");
    }
    const auto info = inspect_pe(file);
    if (!info.x64 || !info.dll || !info.dinput8) {
        throw std::runtime_error(std::string(label) + " requires a 64-bit DirectInput 8 DLL (" +
                                 std::string(relative) + ").");
    }
    if (info.nhoe) {
        throw std::runtime_error(std::string(label) + " cannot chain to another EDUP-NHOE proxy (" +
                                 std::string(relative) + ").");
    }
}

std::string normalize_chain_dll_option(const fs::path& game, std::string_view raw) {
    const auto trimmed = trim_config(raw);
    if (trimmed.empty() || edtrace::ProxyEqualsIgnoreCase(trimmed, "none")) {
        return "none";
    }
    std::array<char, edtrace::kProxyChainPathCapacity> normalized{};
    if (!edtrace::NormalizeProxyChainDllPath(trimmed, normalized)) {
        throw std::runtime_error("Choose a valid relative DirectInput DLL path inside the game folder, or none.");
    }
    const std::string value(normalized.data());
    validate_chain_dll_file(game, value, "The configured [Proxy] ChainDll");
    return value;
}

std::vector<std::string> scan_chain_candidates(const fs::path& game) {
    std::vector<std::string> result;
    const auto scan_dir = [&](const fs::path& dir, std::string_view prefix) {
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(dir, ec)) || ec) {
            return;
        }
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            try {
                const auto entry_path = it->path();
                if (!plain_file(entry_path)) {
                    continue;
                }
                const auto filename = utf8(entry_path.filename());
                const auto lowered = lower(filename);
                if (lowered.size() <= 12 || lowered.compare(0, 8, "dinput8_") != 0 ||
                    lowered.compare(lowered.size() - 4, 4, ".dll") != 0) {
                    continue;
                }
                if (is_early_chain_target(lowered)) {
                    continue;
                }
                const auto relative = prefix.empty() ? filename : (std::string(prefix) + "/" + filename);
                if (!edtrace::IsValidProxyChainDllPath(relative)) {
                    continue;
                }
                const auto info = inspect_pe(entry_path);
                if (info.third_party_dinput8()) {
                    result.push_back(relative);
                }
            } catch (const std::exception&) {
                // Skip unreadable or racing entries while scanning candidates.
            }
        }
    };
    scan_dir(game, {});
    try {
        const auto subdir = contained(game, inputchain_dir);
        std::error_code ec;
        const auto status = fs::symlink_status(subdir, ec);
        if (!ec && fs::is_directory(status) && !fs::is_symlink(status)) {
            scan_dir(subdir, inputchain_dir);
        }
    } catch (const std::exception&) {
        // Ignore symlinked or inaccessible inputchain folders during discovery.
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::string payload_chain_target(const Payload& payload) {
    const auto it = payload.files.find("Existing-chain/dinput8.dll");
    if (it != payload.files.end()) {
        const auto info = inspect_pe_bytes(it->second);
        if (info.chain && !info.chain_target.empty()) {
            return info.chain_target;
        }
    }
    return std::string(early_chain_target);
}

std::string config_release(std::string_view ini) {
    const auto text = config_ascii(ini.substr(0, 4096));
    const auto mark = text.find(release_mark);
    if (mark == text.npos || text.find("\n[") < mark) return {};
    const auto start = mark + release_mark.size();
    const std::string release(trim_config(std::string_view(text).substr(start, text.find('\n', start) - start)));
    try {
        parse_version(release);
        return release;
    } catch (const std::exception&) {
        return {};
    }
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
        result.shaker_response = receipt.value("shaker_response", false);
        // Settings files name their release from the first version after 0.21.1.
        const auto ini = read_if_exists(contained(game, config_name), 1024 * 1024);
        const auto release = config_release(ini.value_or(""));
        const auto installed = parse_version(result.version);
        result.config_outdated = ini && parse_version("0.21.1") < installed &&
                                 (release.empty() || parse_version(release) < installed);
        result.proxy = receipt.at("proxy").get<std::string>();
    }
    const bool has_new_chain = path_exists(contained(game, early_chain_target));
    const bool has_legacy_chain = path_exists(contained(game, legacy_chain_target));
    const bool has_any_early_chain = has_new_chain || has_legacy_chain;
    const auto proxy = contained(game, proxy_name);
    PeInfo proxy_info{};
    bool has_proxy = false;
    if (path_exists(proxy)) {
        if (!plain_file(proxy)) {
            throw std::runtime_error("dinput8.dll is not a regular file.");
        }
        proxy_info = inspect_pe(proxy);
        has_proxy = true;
        const auto owned = receipt.contains("files") && receipt.at("files").contains(proxy_name) &&
                           current_hash(proxy) == receipt.at("files").at(proxy_name).at("hash").get<std::string>();
        result.damaged_proxy = result.receipt && !owned && !proxy_info.x64;
        result.foreign = !proxy_info.nhoe && !owned && !result.damaged_proxy;
        if (proxy_info.nhoe && !result.receipt) {
            result.proxy = proxy_info.chain ? "chain" : "standalone";
        }
        result.can_replace_foreign = result.foreign && !result.receipt && result.proxy != "chain" &&
                                     !has_any_early_chain &&
                                     !path_exists(contained(game, foreign_backup));
        result.can_chain_foreign = result.foreign && !result.receipt && result.proxy != "chain" &&
                                   proxy_info.third_party_dinput8() &&
                                   !has_any_early_chain;
    }
    if (has_proxy && proxy_info.nhoe && proxy_info.chain && !proxy_info.chain_target.empty()) {
        result.chain_target = proxy_info.chain_target;
    } else if (result.receipt && receipt.contains("chain_target")) {
        result.chain_target = receipt.at("chain_target").get<std::string>();
    } else if (has_new_chain) {
        result.chain_target = std::string(early_chain_target);
    } else if (has_legacy_chain) {
        result.chain_target = std::string(legacy_chain_target);
    } else if (result.proxy == "chain") {
        result.chain_target = std::string(legacy_chain_target);
    }
    if (const auto saved = saved_chain_dll(game)) {
        result.saved_chain_dll = *saved;
    }
    result.detected_chain_dlls = scan_chain_candidates(game);
    return result;
}

bool config_outdated(std::string_view ini, std::string_view packaged) {
    const auto current = config_release(ini);
    const auto next = config_release(packaged);
    return !next.empty() && (current.empty() || parse_version(current) < parse_version(next));
}

std::string save_config_backup(std::vector<Change>& changes, const fs::path& game, const std::string& original) {
    const auto release = config_release(original);
    const auto base = std::string(config_backups) + "nhoe-" + (release.empty() ? "unversioned" : release);
    for (unsigned copy = 1;; ++copy) {
        const auto name = base + (copy == 1 ? "" : "-" + std::to_string(copy)) + ".ini";
        const auto saved = current_hash(contained(game, name));
        if (!saved) plan_change(changes, game, name, original);
        if (!saved || *saved == digest(original)) return name;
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

std::string upgrade_config(std::string packaged, std::string_view current, std::string_view defaults) {
    const auto saved = config_ascii(current);
    const auto value = [&](std::string_view section, std::string_view key) {
        return find_ini_setting(saved, section, key).value;
    };
    const auto carry = [&](std::string_view section, std::string_view key, std::string_view text) {
        packaged = update_ini_setting(std::move(packaged), section, key, text);
    };
    // NHOE keeps these off when an older file lacks them, unlike the packaged defaults.
    for (const auto& [section, key] : {std::pair{"OnFoot", "Enabled"}, {"ShipCombat", "Enabled"},
                                      {"ShipCombat.Weapons", "TriggerStrength"}}) {
        if (!value(section, key)) carry(section, key, "0");
    }
    for (const auto* section : {"Space", "SRV"}) {
        for (const auto* key : {"Enabled", "Strength"}) {
            if (value(section, key)) continue;
            if (const auto inherited = value("OnFoot", key)) carry(section, key, *inherited);
            else if (std::string_view(key) == "Enabled") carry(section, key, "0");
        }
    }
    // An untouched default follows the new release when the old defaults are known.
    const auto release = config_release(current);
    const bool compare = !release.empty() && release == config_release(defaults);
    scan_ini(saved, [&](const IniLine& line) {
        if (line.section.empty() || line.key.empty()) return;
        const auto setting = value(line.section, line.key);
        if (compare && find_ini_setting(defaults, line.section, line.key).value == setting) return;
        carry(line.section, line.key, *setting);
    });
    return packaged;
}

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
    for (const auto& field : {"foreign_backup_hash", "chained_foreign_hash"}) {
        if (receipt.contains(field) && !is_digest(receipt.at(field).get<std::string>())) {
            throw std::runtime_error("The install receipt contains an invalid backup entry.");
        }
    }
    if (receipt.contains("config_defaults") && !receipt.at("config_defaults").is_string()) {
        throw std::runtime_error("The install receipt contains invalid default settings.");
    }
    if (receipt.contains("chain_target")) {
        const auto target = receipt.at("chain_target").get<std::string>();
        if (!is_early_chain_target(target)) {
            throw std::runtime_error("The install receipt contains an invalid chain target.");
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
    if (receipt.at("proxy") == "chain") {
        std::string target = receipt.value("chain_target", std::string(legacy_chain_target));
        const auto proxy_path = contained(game, proxy_name);
        if (plain_file(proxy_path)) {
            const auto proxy_info = inspect_pe(proxy_path);
            if (proxy_info.nhoe && proxy_info.chain && !proxy_info.chain_target.empty()) {
                target = proxy_info.chain_target;
            }
        }
        const auto target_path = contained(game, target);
        if (!plain_file(target_path)) {
            problems.push_back("Missing " + target);
        } else if (!inspect_pe(target_path).third_party_dinput8()) {
            problems.push_back("Invalid DirectInput chain target " + target);
        }
    } else {
        for (const auto candidate : {early_chain_target, legacy_chain_target}) {
            if (path_exists(contained(game, candidate))) {
                problems.push_back("Standalone proxy is installed alongside " + std::string(candidate) +
                                   "; reinstall or repair to restore early-chain mode.");
            }
        }
        if (const auto configured = saved_chain_dll(game)) {
            if (*configured == "invalid") {
                problems.push_back("Invalid [Proxy] ChainDll setting in nhoe.ini");
            } else if (*configured != "none") {
                try {
                    const auto target_path = contained(game, *configured);
                    if (!plain_file(target_path)) {
                        problems.push_back("Missing [Proxy] ChainDll " + *configured);
                    } else if (!inspect_pe(target_path).third_party_dinput8()) {
                        problems.push_back("Invalid [Proxy] ChainDll " + *configured);
                    }
                } catch (const std::exception&) {
                    problems.push_back("Invalid [Proxy] ChainDll " + *configured);
                }
            }
        }
    }
    return problems;
}

std::optional<std::string> saved_controller(const fs::path& game) {
    const auto ini = read_if_exists(contained(game, config_name), 1024 * 1024);
    if (!ini) return std::nullopt;
    auto id = find_ini_setting(config_ascii(*ini), "controller", "deviceid").value.value_or("auto");
    std::transform(id.begin(), id.end(), id.begin(), edtrace::ControllerLower);
    return id;
}

void commit_config_edit(const fs::path& game, Json receipt, const std::string& original,
                        const std::string& edited, bool tuning=false) {
    if (edited == original) return;
    std::vector<Change> changes;
    changes.push_back({std::string(config_name), edited, digest(original)});
    if (!receipt.empty() && receipt.at("files").contains(config_name.data())) {
        auto& entry = receipt.at("files").at(config_name.data());
        if (entry.at("owned") == true && entry.at("hash") == digest(original)) {
            entry["hash"] = digest(edited);
            plan_change(changes, game, receipt_name, receipt.dump(2) + "\n");
        }
    }
    run_transaction(game, changes, tuning);
}

void read_tuning(const fs::path& game, std::vector<TuningSetting>& settings) {
    const auto ini = config_ascii(read(contained(game, config_name), 1024 * 1024));
    for (auto& field : settings) {
        auto setting = find_ini_setting(ini, field.section, field.key);
        if (!setting.value && (field.section == "Space" || field.section == "SRV") &&
            (field.key == "Strength" || field.key == "Enabled"))
            setting = find_ini_setting(ini, "OnFoot", field.key);
        if (setting.value) field.value = lower(*setting.value);
    }
}

void save_tuning(const fs::path& game, const std::vector<TuningSetting>& settings) {
    validate_game(game);
    const Lock lock(target_lock(game));
    if (path_exists(contained(game,journal_directory))) {
        require_game_stopped();
        recover_locked(game);
    }
    const auto original = read(contained(game, config_name), 1024 * 1024);
    auto edited = original;
    bool tuning=true;
    for (const auto& field : settings) {
        if (field.section=="Seat") {
            const auto before=edtrace::seat::ParseOutputs(find_ini_setting(config_ascii(original),"seat","profile").value.value_or(""));
            const auto after=edtrace::seat::ParseOutputs(field.value);
            if (!std::equal(before.begin(),before.end(),after.begin(),after.end(),
                [](const auto& a,const auto& b){return a.SameRouting(b);})) tuning=false;
        }
        if (field.section=="Controller") {
            const auto previous=find_ini_setting(config_ascii(original),"controller","deviceid").value.value_or("auto");
            edtrace::FeedbackRoutes before,after;
            if (previous!=field.value && (!before.Parse(previous) || !after.Parse(field.value) ||
                before.count!=after.count || !std::equal(before.rows,before.rows+before.count,after.rows,
                [](const auto& a,const auto& b){return std::string_view(a.id)==b.id;}))) tuning=false;
            edited=update_controller_setting(std::move(edited),field.value);
        } else edited = update_ini_setting(std::move(edited), field.section, field.key, field.value);
    }
    if (!tuning) require_game_stopped();
    commit_config_edit(game, load_receipt(game), original, edited, tuning);
}

std::string saved_seat(const fs::path& game) {
    const auto ini = read_if_exists(contained(game, config_name), 1024 * 1024);
    return ini ? find_ini_setting(config_ascii(*ini), "seat", "profile").value.value_or("") : "";
}

std::string seat_minimum_version(std::string_view profile, bool shaker_response) {
    if (profile.size()>16384) return {};
    const auto outputs = edtrace::seat::ParseOutputs(std::string(profile));
    if (outputs.empty()) return {};
    if (std::any_of(outputs.begin(),outputs.end(),[](const auto& p) { return p.response.adjusted() || p.split(); }))
        return shaker_response ? "0.21.0" : "0.21.1";
    if (std::any_of(outputs.begin(),outputs.end(),[](const auto& p) { return p.detailed() || p.effects.active(); }))
        return "0.21.0";
    if (std::any_of(outputs.begin(), outputs.end(),
            [](const auto& p) { return p.model == edtrace::seat::JetPad; })) return "0.19.5";
    if (outputs.size() > 1 || std::any_of(outputs.begin(), outputs.end(),
            [](const auto& p) { return p.NeedsV2(); })) return "0.19.3";
    if (std::any_of(outputs.begin(), outputs.end(),
            [](const auto& p) { return p.motors.activity != edtrace::MotorLevels{}.activity; })) return "0.19.1";
    return "0.19.0";
}

void save_seat(const fs::path& game, std::string_view profile) {
    save_tuning(game,{{"Seat","Profile",std::string(profile)}});
}

void save_controller(const fs::path& game, std::string_view id) {
    save_tuning(game,{{"Controller","DeviceId",std::string(id)}});
}

std::optional<std::string> saved_chain_dll(const fs::path& game) {
    const auto ini = read_if_exists(contained(game, config_name), 1024 * 1024);
    if (!ini) return std::nullopt;
    const auto setting = find_ini_setting(config_ascii(*ini), "proxy", "chaindll");
    if (!setting.value) return std::nullopt;
    const auto trimmed = trim_config(*setting.value);
    if (trimmed.empty() || edtrace::ProxyEqualsIgnoreCase(trimmed, "none")) {
        return std::string("none");
    }
    std::array<char, edtrace::kProxyChainPathCapacity> normalized{};
    if (!edtrace::NormalizeProxyChainDllPath(trimmed, normalized)) {
        return std::string("invalid");
    }
    return std::string(normalized.data());
}

void save_chain_dll(const fs::path& game, std::string_view value) {
    require_game_stopped();
    validate_game(game);
    const Lock lock(target_lock(game));
    recover_locked(game);
    const auto normalized = normalize_chain_dll_option(game, value);
    auto receipt = load_receipt(game);
    if (!receipt.empty() && receipt.at("proxy") == "chain" && normalized != "none") {
        throw std::runtime_error("Cannot set [Proxy] ChainDll while early-chain mode is active.");
    }
    const auto path = contained(game, config_name);
    const auto original = read(path, 1024 * 1024);
    const auto edited = update_proxy_chain_setting(original, normalized);
    commit_config_edit(game, std::move(receipt), original, edited);
}

std::string install(const fs::path& game, const Payload& payload, InstallOptions options) {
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
    if (options.chain_foreign && options.replace_foreign) {
        throw std::runtime_error("Choose either --chain-foreign or --replace-foreign, not both.");
    }
    if (options.chain_foreign && !current.foreign) {
        throw std::runtime_error("No other dinput8.dll is present to chain.");
    }

    if (options.controller_device) {
        edtrace::FeedbackRoutes routes;
        const auto& id = *options.controller_device;
        if (edtrace::SteamMotorMask(id) || edtrace::FlightStickForId(id) || routes.Parse(id)) {
            const bool viper = options.viper_group || edtrace::ControllerEqualsIgnoreCase(id, edtrace::kViperThrottleId) ||
                               routes.Find(edtrace::kViperThrottleId) >= 0;
            const bool native_hid = routes.count ? routes.NeedsNativeHid() : edtrace::FeedbackRoutes::NeedsNativeHid(id);
            const bool expanded = routes.count ? routes.NeedsExpandedProfiles() : edtrace::FeedbackRoutes::NeedsExpandedProfiles(id);
            const std::string minimum = expanded ? "0.21.0" : native_hid ? "0.19.2" : edtrace::IsLinuxControllerId(routes.count ? routes.rows[0].id : id)
                ? "0.19.1" : viper ? "0.18.1" : "0.18.0";
            if (parse_version(payload.version) < parse_version(minimum))
                throw std::runtime_error("Select version " + minimum + " or newer to install this controller configuration.");
        }
    }
    if (options.seat_profile) {
        const auto& seat_text = *options.seat_profile;
        if (seat_text != "off") {
            const auto minimum = seat_minimum_version(seat_text,payload.shaker_response);
            if (minimum.empty()) {
                throw std::runtime_error("The seat or audio shaker configuration is invalid.");
            }
            if (parse_version(payload.version) < parse_version(minimum)) {
                throw std::runtime_error("Select version " + minimum +
                                         " or newer to install this seat or audio shaker configuration.");
            }
        }
    }
    const bool legacy_package = payload.files.count(legacy_config_name.data()) != 0;
    if (legacy_package && (options.reset_config || options.controller_device || options.seat_profile || options.chain_dll)) {
        throw std::runtime_error("Use the current package to configure nhoe.ini.");
    }

    const bool has_new_chain = path_exists(contained(game, early_chain_target));
    const bool has_legacy_chain = path_exists(contained(game, legacy_chain_target));
    const bool has_any_early_chain = has_new_chain || has_legacy_chain;
    const bool chain = options.chain_foreign || current.proxy == "chain" ||
                       (!current.foreign && has_any_early_chain);
    const std::string target_chain_name = chain ? payload_chain_target(payload) : std::string{};
    std::optional<std::string> explicit_chain_dll;
    if (options.chain_dll) {
        explicit_chain_dll = normalize_chain_dll_option(game, *options.chain_dll);
        if (chain && *explicit_chain_dll != "none") {
            throw std::runtime_error("Cannot set --chain-dll while installing in early-chain mode.");
        }
    }

    auto receipt = existing;
    receipt["schema"] = 1;
    receipt["version"] = payload.version;
    receipt["shaker_response"] = payload.shaker_response;
    receipt["platform"] = platform;
    receipt["source_commit"] = payload.source_commit;
    receipt["proxy"] = chain ? "chain" : "standalone";
    if (chain) {
        receipt["chain_target"] = target_chain_name;
    } else {
        receipt.erase("chain_target");
        receipt.erase("chained_foreign_hash");
    }
    receipt["files"] = Json::object();
    receipt.erase("config_backup_hash"); // Written through 0.21.1. Backups now stay in place.

    std::string backup;
    std::vector<Change> changes;
    std::optional<std::string> retire_legacy_chain;
    if (current.damaged_proxy && !options.repair) {
        throw std::runtime_error("The installed DirectInput proxy has changed. Repair it before updating.");
    }
    if (current.foreign) {
        if (options.chain_foreign) {
            if (!current.can_chain_foreign || path_exists(contained(game, target_chain_name))) {
                throw std::runtime_error(
                    "This dinput8.dll cannot be chained automatically. Move it aside or use --replace-foreign.");
            }
            const auto bytes = read(contained(game, proxy_name));
            if (!inspect_pe_bytes(bytes).third_party_dinput8()) {
                throw std::runtime_error(
                    "Only a 64-bit DirectInput 8 DLL exporting DirectInput8Create can be chained.");
            }
            receipt["chained_foreign_hash"] = digest(bytes);
            plan_change(changes, game, target_chain_name, bytes);
        } else if (options.replace_foreign) {
            if (chain || current.receipt || has_any_early_chain || path_exists(contained(game, foreign_backup))) {
                throw std::runtime_error(
                    has_any_early_chain
                        ? "Another dinput8.dll is present alongside an existing chain target. Move or resolve those files first."
                        : "Another dinput8.dll is present. Back it up before replacing it.");
            }
            const auto bytes = read(contained(game, proxy_name));
            receipt["foreign_backup_hash"] = digest(bytes);
            plan_change(changes, game, foreign_backup, bytes);
        } else {
            throw std::runtime_error(
                current.can_chain_foreign
                    ? "Another dinput8.dll is present. Pass --chain-foreign to load it alongside EDUP-NHOE, or --replace-foreign to back it up and replace it."
                    : "Another dinput8.dll is present. Back it up before replacing it.");
        }
    } else if (chain) {
        std::string source_chain_name;
        if (has_new_chain && has_legacy_chain) {
            const auto new_hash = current_hash(contained(game, early_chain_target));
            const auto legacy_hash = current_hash(contained(game, legacy_chain_target));
            if (new_hash != legacy_hash) {
                throw std::runtime_error(
                    "Both dinput8_previous.dll and ed_rumble_dinput8_previous.dll are present with different contents. "
                    "Keep only the DirectInput mod you want chained.");
            }
            source_chain_name = target_chain_name;
            retire_legacy_chain = (target_chain_name == early_chain_target)
                                      ? std::string(legacy_chain_target)
                                      : std::string(early_chain_target);
        } else if (has_new_chain) {
            source_chain_name = std::string(early_chain_target);
        } else if (has_legacy_chain) {
            source_chain_name = std::string(legacy_chain_target);
        } else {
            source_chain_name = current.chain_target.empty() ? target_chain_name : current.chain_target;
        }
        validate_chain_dll_file(game, source_chain_name, "The DirectInput chain");
        if (source_chain_name != target_chain_name) {
            const auto bytes = read(contained(game, source_chain_name));
            plan_change(changes, game, target_chain_name, bytes);
            retire_legacy_chain = source_chain_name;
        }
    }

    auto paths = payload_destinations();
    if (legacy_package) {
        const auto legacy_config = std::find(paths.begin(), paths.end(), config_name);
        *legacy_config = legacy_config_name;
    }
    std::optional<std::string> auto_chain_dll;
    if (!chain && !explicit_chain_dll && !legacy_package && current.detected_chain_dlls.size() == 1) {
        auto_chain_dll = current.detected_chain_dlls.front();
    }
    const auto default_config = legacy_package ? std::string{} : payload.files.at(std::string(config_name));
    const auto known_defaults = existing.value("config_defaults", std::string{});
    const auto prepare_config = [&](std::string working, bool user_file) {
        const bool chain_saved = user_file && find_ini_setting(config_ascii(working), "Proxy", "ChainDll").value.has_value();
        if (config_outdated(working, default_config)) {
            working = upgrade_config(default_config, working, known_defaults);
        }
        const auto release = config_release(default_config);
        if (!release.empty() && config_release(working) == release) receipt["config_defaults"] = default_config;
        if (options.controller_device) {
            working = update_controller_setting(std::move(working), *options.controller_device);
        }
        if (options.seat_profile) {
            working = update_ini_setting(std::move(working), "Seat", "Profile", *options.seat_profile);
        }
        if (explicit_chain_dll) {
            working = update_proxy_chain_setting(std::move(working), *explicit_chain_dll);
        } else if (auto_chain_dll && !chain_saved) {
            working = update_proxy_chain_setting(std::move(working), *auto_chain_dll);
        }
        return working;
    };
    std::rotate(paths.begin(), paths.begin() + 1, paths.end());
    for (const auto& name : paths) {
        const auto& packaged = payload.files.at(chain && name == proxy_name ? "Existing-chain/dinput8.dll" : name);
        const auto target = contained(game, name);
        const auto current_hash_value = current_hash(target);
        const auto migrated = name == config_name && !current_hash_value && !options.reset_config ?
            read_if_exists(contained(game, legacy_config_name), 1024 * 1024) : std::nullopt;
        const auto& bytes = migrated ? *migrated : packaged;
        const auto expected = digest(bytes);
        const bool previously_seen = current.receipt && existing.at("files").contains(name);
        const bool previously_owned = previously_seen && existing.at("files").at(name).at("owned").get<bool>();
        const bool config = user_config(name);
        if (config && current_hash_value && !options.reset_config) {
            receipt["files"][name] = {{"hash", previously_owned ?
                existing.at("files").at(name).at("hash").get<std::string>() : *current_hash_value},
                {"owned", previously_owned}};
            if (name == config_name) {
                const auto original = read(target, 1024 * 1024);
                const auto edited = prepare_config(original, true);
                if (edited != original) {
                    if (config_release(edited) != config_release(original))
                        backup = save_config_backup(changes, game, original);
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
        if (config && current_hash_value) owned = true;
        if (current_hash_value && !owned && *current_hash_value != expected) {
            throw std::runtime_error("A file from another installation blocks this update: " + name);
        }
        if (current_hash_value && previously_seen && !config && name != proxy_name &&
            existing.at("files").at(name).at("hash") != *current_hash_value && !options.repair) {
            throw std::runtime_error("A managed file has changed. Verify and repair it before updating: " + name);
        }
        std::optional<std::string> edited_config;
        if (name == config_name) {
            auto working = prepare_config(bytes, migrated.has_value());
            if (working != bytes) {
                edited_config = std::move(working);
            }
        }
        const auto& final_bytes = edited_config ? *edited_config : bytes;
        const auto final_hash = edited_config ? digest(*edited_config) : expected;
        receipt["files"][name] = {{"hash", final_hash}, {"owned", owned}};
        if (config && current_hash_value && current_hash_value != final_hash) {
            backup = save_config_backup(changes, game, read(target));
        }
        if ((owned || migrated || edited_config) &&
            (current_hash_value != final_hash || executable_destination(name))) {
            plan_change(changes, game, name, final_bytes);
        }
    }
    if (retire_legacy_chain) {
        plan_change(changes, game, *retire_legacy_chain, {});
    }
    plan_change(changes, game, receipt_name, receipt.dump(2) + "\n");
    run_transaction(game, changes);
    return backup;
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
        } else if (name == proxy_name && receipt.at("proxy") == "chain") {
            const auto target_name = receipt.value("chain_target", std::string(legacy_chain_target));
            const auto chained = contained(game, target_name);
            if (receipt.contains("chained_foreign_hash") &&
                plain_file(chained) && receipt.at("chained_foreign_hash") == digest_file(chained)) {
                plan_change(changes, game, name, read(chained));
                plan_change(changes, game, target_name, {});
            } else {
                plan_change(changes, game, name, {});
                if (plain_file(chained)) {
                    const std::string prefix = receipt.contains("chained_foreign_hash") ? "Kept modified " : "Kept ";
                    preserved.push_back(prefix + target_name +
                                        ". Rename it back to dinput8.dll if your other mod needs to load directly.");
                } else if (path_exists(chained)) {
                    throw std::runtime_error("The chained DirectInput DLL (" + target_name +
                                             ") is not a regular file. Move it aside before uninstalling.");
                } else if (receipt.contains("chained_foreign_hash")) {
                    preserved.push_back("Removed dinput8.dll; previously chained " + target_name +
                                        " was already absent.");
                }
            }
        } else if (name == launch_wrapper && !remove_vr_wrapper) {
            plan_change(changes, game, name, std::string(launch_passthrough));
            preserved.push_back("Kept a launch script so manual SteamVR options can still start Elite.");
        } else if (!user_config(name) || remove_config) {
            plan_change(changes, game, name, {});
        }
    }
    for (const auto& name : {std::string(early_config_backup), std::string(config_backups, 0, config_backups.size() - 1)}) {
        if (path_exists(contained(game, name))) preserved.push_back("Kept your earlier settings in " + name + ".");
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
