#include "ui.hpp"

#include <algorithm>
#include <iostream>
#include <set>
#include <stdexcept>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>
#endif

namespace nhoe {
namespace {

constexpr auto help = R"(EDUP-NHOE Installer

Run without arguments to open the desktop installer.

  detect
  inspect --game FOLDER
  status --game FOLDER
  install --game FOLDER [--from-zip ZIP | --latest] [--stable-only]
                       [--chain-foreign | --replace-foreign] [--chain-dll PATH|none]
                       [--reset-config]
  verify --game FOLDER
  repair --game FOLDER [--from-zip ZIP]
  uninstall --game FOLDER [--remove-config] [--remove-vr-wrapper]
  recover --game FOLDER
  check-updates [--game FOLDER] [--stable-only]
  download-update [--game FOLDER] [--stable-only]
  openxr --game FOLDER [--disable]
  launch-options --game FOLDER [--vr]
  steam-accounts --steam-root FOLDER
  steam-preview --game FOLDER --steam-root FOLDER --account ID [--vr]
  steam-apply --game FOLDER --steam-root FOLDER --account ID [--vr] --expect HASH

A game, launcher, or Products folder can be used with --game. When a folder
contains multiple Live products, specify the exact folder for the game.
Steam apply uses the confirmation hash displayed by steam-preview.
)";

struct Arguments {
    std::string command;
    std::map<std::string, std::string> values;
    std::set<std::string> flags;

    explicit Arguments(const std::vector<std::string>& arguments) : command(arguments.front()) {
        const std::set<std::string> options = {
            "--game", "--from-zip", "--steam-root", "--account", "--expect", "--chain-dll"
        };
        const std::set<std::string> switches = {
            "--latest", "--stable-only", "--replace-foreign", "--chain-foreign", "--reset-config",
            "--remove-config", "--remove-vr-wrapper", "--disable", "--vr"
        };
        for (std::size_t i = 1; i < arguments.size(); ++i) {
            const auto& arg = arguments[i];
            if (options.count(arg)) {
                if (++i == arguments.size() || !values.emplace(arg, arguments[i]).second) {
                    throw std::runtime_error("Expected one value for " + arg + ".");
                }
            } else if (!switches.count(arg) || !flags.insert(arg).second) {
                throw std::runtime_error("Unknown or repeated option " + arg + ".");
            }
        }
    }

    std::string option(const char* key) const {
        const auto it = values.find(key);
        return it == values.end() ? std::string{} : it->second;
    }

    bool flag(const char* key) const { return flags.count(key) != 0; }
};

fs::path game_folder(std::string_view option, bool allow_managed = false) {
    if (option.empty()) {
        throw std::runtime_error("Specify --game with the Elite Dangerous folder.");
    }
    if (allow_managed) {
        if (const auto managed = managed_folder(fs::u8path(option))) {
            return *managed;
        }
    }
    auto games = normalize(fs::u8path(option));
    if (games.size() > 1) {
        games.erase(std::remove_if(games.begin(), games.end(), [](const Candidate& game) {
            return lower(utf8(game.game.filename())) == "elite-dangerous-64";
        }), games.end());
    }
    if (games.size() != 1) {
        throw std::runtime_error("Specify the exact Live folder containing EliteDangerous64.exe.");
    }
    return games.front().game;
}

std::string baseline(const fs::path& game) {
    std::string version = "0.0.0";
    try {
        version = load_payload().version;
    } catch (const std::exception&) {
        // Development builds can query releases before an offline payload is bundled.
    }
    if (!game.empty()) {
        const auto installed = load_receipt(game);
        if (!installed.empty()) {
            const auto value = installed.at("version").get<std::string>();
            if (parse_version(version) < parse_version(value)) {
                version = value;
            }
        }
    }
    return version;
}

void emit(const Json& value) {
    std::cout << value.dump(2, ' ', false, Json::error_handler_t::replace) << '\n';
}

int cli(const Arguments& args) {
    const auto& command = args.command;
    if (command == "--help" || command == "help") {
        std::cout << help;
        return 0;
    }
    if (command == "detect") {
        auto result = Json::array();
        for (const auto& entry : detect()) {
            result.push_back({{"game", utf8(entry.game)}, {"launcher", entry.source},
                              {"steam_root", utf8(entry.steam_root)}, {"prefix", utf8(entry.prefix)}});
        }
        emit(result);
        return 0;
    }
    if (command == "steam-accounts") {
        auto result = Json::array();
        for (const auto& account : steam_accounts(fs::u8path(args.option("--steam-root")))) {
            result.push_back({{"account", utf8(account.configuration.parent_path().parent_path().filename())},
                              {"name", account.label}, {"configuration", utf8(account.configuration)}});
        }
        emit(result);
        return 0;
    }
    if (command == "check-updates" || command == "download-update") {
        const auto target = args.option("--game");
        const auto game = target.empty() ? fs::path{} : game_folder(target);
        const auto latest = check_updates(baseline(game), !args.flag("--stable-only"));
        if (!latest) {
            emit({{"update", nullptr}});
        } else if (command == "download-update") {
            emit({{"version", latest->version}, {"package", utf8(download_release(*latest).path)}});
        } else {
            emit({{"version", latest->version}, {"asset", latest->asset}});
        }
        return 0;
    }

    const bool allow_managed = command == "status" || command == "verify" ||
                               command == "uninstall" || command == "recover" ||
                               (command == "openxr" && args.flag("--disable"));
    const auto game = game_folder(args.option("--game"), allow_managed);
    if (command == "inspect") {
        emit({{"game", utf8(game)}, {"build", validate_game(game)}});
    } else if (command == "status") {
        const auto current = install_status(game);
        emit({{"game", utf8(game)}, {"receipt", current.receipt}, {"version", current.version},
              {"proxy", current.proxy}, {"foreign_proxy", current.foreign},
              {"can_chain_foreign", current.can_chain_foreign},
              {"can_replace_foreign", current.can_replace_foreign},
              {"chain_target", current.chain_target},
              {"saved_chain_dll", current.saved_chain_dll}, {"detected_chain_dlls", current.detected_chain_dlls},
              {"legacy_settings", current.legacy_config}, {"settings_outdated", current.config_outdated},
              {"recovery_pending", current.recovery_pending}});
    } else if (command == "install" || command == "repair") {
        VerifiedPackage source{fs::u8path(args.option("--from-zip")), {}};
        if (args.flag("--latest")) {
            if (command == "repair" || !source.path.empty()) {
                throw std::runtime_error("Use --latest with install and without --from-zip.");
            }
            if (const auto latest = check_updates(baseline(game), !args.flag("--stable-only"))) {
                source = download_release(*latest);
            }
        }
        const auto package = load_payload(source.path, source.archive_hash);
        if (args.flag("--latest") && source.path.empty()) {
            const auto installed = load_receipt(game);
            if (!installed.empty()) {
                const auto version = installed.at("version").get<std::string>();
                if (!(parse_version(version) < parse_version(package.version))) {
                    emit({{"update", nullptr}, {"installed", version}});
                    return 0;
                }
            }
        }
        if (args.flag("--stable-only") && parse_version(package.version).preview) {
            throw std::runtime_error("No eligible stable package is available.");
        }
        InstallOptions options{};
        options.replace_foreign = args.flag("--replace-foreign");
        options.chain_foreign = args.flag("--chain-foreign");
        options.reset_config = args.flag("--reset-config");
        options.repair = command == "repair";
        if (args.values.count("--chain-dll")) {
            options.chain_dll = args.option("--chain-dll");
        }
        const auto backup = install(game, package, options);
        Json result = {{"installed", package.version}};
        if (!backup.empty()) result["config_backup"] = backup;
        emit(result);
    } else if (command == "verify") {
        const auto problems = verify_install(game);
        emit({{"verified", problems.empty()}, {"problems", problems}});
        return problems.empty() ? 0 : 2;
    } else if (command == "uninstall") {
        emit({{"uninstalled", true}, {"preserved", uninstall(game, args.flag("--remove-config"), args.flag("--remove-vr-wrapper"))}});
    } else if (command == "recover") {
        recover(game);
        emit({{"recovered", true}});
    } else if (command == "launch-options") {
        std::cout << launch_options({}, game, args.flag("--vr")) << '\n';
    } else if (command == "openxr") {
        set_openxr(game, !args.flag("--disable"));
        emit({{"registered", openxr_registered(game)}});
    } else if (command == "steam-preview" || command == "steam-apply") {
        const auto account = args.option("--account");
        if (account.empty() || account.find_first_not_of("0123456789") != account.npos) {
            throw std::runtime_error("Select a numeric Steam account ID from steam-accounts.");
        }
        const auto root = fs::canonical(fs::u8path(args.option("--steam-root")));
        const auto file = contained(root, "userdata/" + account + "/config/localconfig.vdf");
        const auto preview = preview_steam(game, root, file, args.flag("--vr"));
        const auto confirmation = digest(digest(preview.before_document) + digest(preview.after_document));
        if (command == "steam-preview") {
            emit({{"before", preview.before}, {"after", preview.after}, {"confirm", confirmation}});
        } else {
            if (args.option("--expect") != confirmation) {
                throw std::runtime_error("Preview the change and pass its confirmation hash to --expect.");
            }
            apply_steam(game, root, file, preview);
            emit({{"applied", true}});
        }
    } else {
        throw std::runtime_error("Unknown command. Run the installer with --help.");
    }
    return 0;
}

int start(const std::vector<std::string>& args) {
    try {
        return args.empty() ? run_gui() : cli(Arguments(args));
    } catch (const std::exception& error) {
#ifdef _WIN32
        if (args.empty()) {
            const auto message = fs::u8path(error.what()).wstring();
            MessageBoxW(nullptr, message.c_str(), L"EDUP-NHOE Installer", MB_OK | MB_ICONERROR);
        }
#endif
        std::cerr << error.what() << '\n';
        return 1;
    }
}

} // namespace
} // namespace nhoe

#ifdef _WIN32
namespace {
void attach_output(DWORD kind, FILE* stream) {
    auto handle = GetStdHandle(kind);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        return;
    }
    HANDLE copy = nullptr;
    const auto process = GetCurrentProcess();
    if (!DuplicateHandle(process, handle, process, &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        return;
    }
    const auto output = _open_osfhandle(reinterpret_cast<intptr_t>(copy), _O_TEXT);
    if (output == -1) {
        CloseHandle(copy);
        return;
    }
    if (_fileno(stream) < 0) {
        std::freopen("NUL", "w", stream);
    }
    if (_fileno(stream) >= 0) {
        _dup2(output, _fileno(stream));
    }
    _close(output);
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count = 0;
    auto* argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) {
        return 1;
    }
    std::vector<std::string> args;
    for (int index = 1; index < count; ++index) {
        args.push_back(nhoe::fs::path(argv[index]).u8string());
    }
    LocalFree(argv);
    if (!args.empty()) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        attach_output(STD_OUTPUT_HANDLE, stdout);
        attach_output(STD_ERROR_HANDLE, stderr);
    }
    return nhoe::start(args);
}
#else
int main(int argc, char** argv) {
    return nhoe::start(std::vector<std::string>(argv + 1, argv + argc));
}
#endif
