#include "ui.hpp"
#include "controller.hpp"
#include "edtrace/proxy_chain.hpp"
#include "installer_fonts.hpp"
#ifndef _WIN32
#include "elite_controller_guide.hpp"
#endif

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <future>
#include <stdexcept>

namespace nhoe {
namespace {

constexpr ImVec4 background{0.063f, 0.102f, 0.145f, 1.0f}; // #101a25
constexpr ImVec4 surface{0.098f, 0.149f, 0.200f, 1.0f};    // #192633
constexpr ImVec4 line{0.227f, 0.306f, 0.373f, 1.0f};       // #3a4e5f
constexpr ImVec4 ink{0.910f, 0.949f, 0.973f, 1.0f};        // #e8f2f8
constexpr ImVec4 blue{0.604f, 0.847f, 0.957f, 1.0f};       // #9ad8f4
constexpr ImVec4 amber{0.973f, 0.753f, 0.451f, 1.0f};      // #f8c073

enum class ForeignAction { None = 0, Chain = 1, Replace = 2 };

struct App;
using Finish = std::function<void(App&)>;

struct GameDetails {
    std::string build;
    InstallStatus status;
    bool live = false;
    bool has_config = false;
    fs::path diagnostics;
    std::vector<SteamAccount> accounts;
    std::string steam_error;
    bool openxr = false;
    std::optional<std::string> controller;
};

fs::path find_diagnostics(const Candidate& candidate) {
    std::error_code ec;
#ifdef _WIN32
    const auto temp = environment("TEMP");
    if (!temp.empty()) {
        const auto dir = temp / "EDRumbleRestoration";
        if (fs::is_directory(dir, ec)) return dir;
    }
    (void)candidate;
#else
    if (!candidate.prefix.empty()) {
        const auto users = candidate.prefix / "drive_c/users";
        const auto probe_user = [&](const fs::path& user_dir) -> fs::path {
            for (const auto* temp : {"Temp", "AppData/Local/Temp"}) {
                const auto dir = user_dir / temp / "EDRumbleRestoration";
                std::error_code check_ec;
                if (fs::is_directory(dir, check_ec)) return dir;
            }
            return {};
        };
        for (const auto* known : {"steamuser", "crossover"}) {
            if (const auto found = probe_user(users / known); !found.empty()) return found;
        }
        fs::directory_iterator it(users, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec)) continue;
            const auto name = lower(utf8(it->path().filename()));
            if (name == "steamuser" || name == "crossover" || name == "public") continue;
            if (const auto found = probe_user(it->path()); !found.empty()) return found;
        }
    }
#endif
    return {};
}

GameDetails game_details(const Candidate& candidate) {
    GameDetails details;
    if (candidate.game.empty()) {
        return details;
    }
    details.status = install_status(candidate.game);
    try {
        details.build = validate_game(candidate.game);
        details.live = true;
    } catch (const std::exception&) {
        if (!details.status.receipt && !details.status.recovery_pending) {
            throw;
        }
        details.build = "The Live executable is unavailable. You can verify, recover or uninstall.";
    }
#ifndef _WIN32
    if (!candidate.steam_root.empty()) {
        try {
            details.accounts = steam_accounts(candidate.steam_root);
        } catch (const std::exception& error) {
            details.steam_error = error.what();
        }
    }
#endif
    std::error_code ec;
    const auto config_status = fs::symlink_status(candidate.game / "nhoe.ini", ec);
    details.has_config = !ec && fs::is_regular_file(config_status);
    details.diagnostics = find_diagnostics(candidate);
    details.openxr = openxr_registered(candidate.game);
    details.controller = saved_controller(candidate.game);
    return details;
}

struct App {
    float scale = 1.0f;
    ImFont* title = nullptr;
    ImFont* body = nullptr;
    std::future<Finish> job;
    std::vector<Candidate> candidates;
    Candidate target;
    GameDetails details;
    std::string path;
    std::string status_line;
    bool warning = false;
    fs::path package;
    std::string package_version, package_hash;
    std::string bundled_version, bundled_hash;
    std::optional<Release> release;
    bool previews = true;
    bool vr = false;
    ForeignAction foreign_action = ForeignAction::None;
    bool reset = false;
    bool openxr = false;
    bool remove_config = false;
    bool remove_vr_wrapper = false;
    bool startup = false;
    int account = -1;
    std::string chain_dll = "none";
    bool chain_dll_dirty = false;
    LaunchEdit preview;
    bool show_preview = false;
    bool show_uninstall = false;
#ifndef _WIN32
    bool show_controller_guide = false;
#endif
    std::optional<std::string> hid;
    std::vector<edtrace::ControllerChoice> controllers;
    std::optional<std::string> pending_controller;
    std::string controller_id = "auto";
    bool controllers_scanned = false;

    template<class Work>
    void run(std::string message, Work work) {
        warning = false;
        status_line = std::move(message);
        job = std::async(std::launch::async, std::move(work));
    }

    void poll() {
        if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        try {
            auto finish = job.get();
            finish(*this);
        } catch (const std::exception& error) {
            warning = true;
            status_line = error.what();
        }
    }

    void finish_selection(Candidate selection, GameDetails readback) {
        target = std::move(selection);
        details = std::move(readback);
        pending_controller.reset();
        controller_id = details.controller.value_or("auto");
        path = utf8(target.game);
        openxr = details.openxr;
        account = details.accounts.size() == 1 ? 0 : -1;
        foreign_action = (details.status.foreign && details.status.can_chain_foreign)
                             ? ForeignAction::Chain
                             : ForeignAction::None;
        if (!details.status.saved_chain_dll.empty()) {
            chain_dll = details.status.saved_chain_dll;
        } else if (details.status.detected_chain_dlls.size() == 1) {
            chain_dll = details.status.detected_chain_dlls.front();
        } else {
            chain_dll = "none";
        }
        chain_dll_dirty = false;
        reset = false;
        release.reset();
    }

    void select(Candidate selection) {
        details = {};
        target = {};
        run("Checking the game folder…", [selection = std::move(selection)]() mutable -> Finish {
            auto readback = game_details(selection);
            bool saved = true;
            if (!selection.game.empty()) {
                try {
                    const auto settings = config_directory();
                    fs::create_directories(settings);
                    atomic_write(settings / "game-folder", utf8(selection.game), false, true, true);
                } catch (const std::exception&) {
                    saved = false;
                }
            }
            return [selection = std::move(selection), readback = std::move(readback), saved](App& app) mutable {
                app.finish_selection(std::move(selection), std::move(readback));
                app.status_line = saved ? "Game folder selected." : "Game folder selected for this session.";
            };
        });
    }

    void choose_game(const fs::path& chosen) {
        try {
            auto found = normalize(chosen, {{}, "Manual selection", {}, {}});
            if (found.empty()) {
                if (const auto managed = managed_folder(chosen)) {
                    found.push_back({*managed, "Managed installation", {}, {}});
                } else {
                    throw std::runtime_error("Choose the Elite Dangerous or Products folder, or the folder with EliteDangerous64.exe.");
                }
            }
            for (const auto& item : candidates) {
                for (auto& matched : found) {
                    if (matched.game == item.game) {
                        matched = item;
                    }
                }
            }
            for (const auto& item : found) {
                if (std::none_of(candidates.begin(), candidates.end(), [&](const Candidate& entry) {
                    return entry.game == item.game;
                })) {
                    candidates.push_back(item);
                }
            }
            std::vector<Candidate> live;
            std::copy_if(found.begin(), found.end(), std::back_inserter(live), [](const Candidate& item) {
                return lower(utf8(item.game.filename())) != "elite-dangerous-64";
            });
            if (live.size() == 1) {
                select(live.front());
            } else if (live.empty()) {
                throw std::runtime_error("Only a Legacy installation was found. Choose a Live installation.");
            } else {
                warning = false;
                status_line = "Several Live installations were found. Choose one from the list.";
            }
        } catch (const std::exception& error) {
            warning = true;
            status_line = error.what();
        }
    }

    void scan(bool first) {
        run("Looking for Elite Dangerous…", [first]() -> Finish {
            std::vector<Candidate> installed;
            std::string bundled, bundled_hash, discovery_error;
            std::string saved;
            try {
                const auto content = load_payload();
                bundled = content.version;
                bundled_hash = content.archive_hash;
            } catch (const std::exception&) {
                // Local builds can open a ZIP even without an embedded package.
            }
            try {
                installed = detect();
            } catch (const std::exception& error) {
                discovery_error = error.what();
            }
            if (first) {
                try {
                    saved = read_if_exists(config_directory() / "game-folder", 32768).value_or("");
                } catch (const std::exception&) {
                    // A stale preference still leaves the picker available.
                }
            }
            const auto notice = hid_notice();
            return [installed = std::move(installed), bundled = std::move(bundled),
                    bundled_hash = std::move(bundled_hash), discovery_error = std::move(discovery_error),
                    saved = std::move(saved), notice, first](App& app) mutable {
                app.candidates = std::move(installed);
                app.bundled_version = std::move(bundled);
                app.bundled_hash = std::move(bundled_hash);
                if (app.package.empty()) {
                    app.package_version = app.bundled_version;
                    app.package_hash = app.bundled_hash;
                }
                app.hid = notice;
                const auto live = std::find_if(app.candidates.begin(), app.candidates.end(), [](const Candidate& game) {
                    return lower(utf8(game.game.filename())) != "elite-dangerous-64";
                });
                app.warning = false;
                app.status_line = app.candidates.empty() ? "Browse to the folder where Elite Dangerous is installed." :
                    "Choose a Live installation.";
                if (!discovery_error.empty()) {
                    app.status_line = "Automatic detection stopped. Choose the game folder manually.";
                    app.warning = true;
                }
                std::error_code saved_ec;
                if (!saved.empty() && fs::is_directory(fs::u8path(saved), saved_ec)) {
                    app.choose_game(fs::u8path(saved));
                } else if (first && live != app.candidates.end() && std::none_of(live + 1, app.candidates.end(),
                               [](const Candidate& game) { return lower(utf8(game.game.filename())) != "elite-dangerous-64"; })) {
                    app.select(*live);
                }
            };
        });
    }
};

App& instance() {
    static App app;
    return app;
}

void heading(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, blue);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void wrapped(std::string_view text) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

void muted_wrapped(std::string_view text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    wrapped(text);
    ImGui::PopStyleColor();
}

bool primary(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Button, blue);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.72f, 0.91f, 0.98f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.54f, 0.78f, 0.88f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, background);
    const auto clicked = ImGui::Button(label);
    ImGui::PopStyleColor(4);
    return clicked;
}

void path_action(App& app, const fs::path& path) {
    try {
        open_path(path);
    } catch (const std::exception& error) {
        app.warning = true;
        app.status_line = error.what();
    }
}

void guide_link(App& app, const char* label, const char* file) {
    if (ImGui::TextLink(label)) {
        const auto url = std::string("https://github.com/Fenris159/EDUP-NHOE/blob/main/docs/") + file;
        try {
            open_url(url.c_str());
        } catch (const std::exception& error) {
            app.warning = true;
            app.status_line = error.what();
        }
    }
}

#ifndef _WIN32
void controller_guide_link(App& app) {
    if (ImGui::TextLink("Xbox Elite Series 2 and Steam Input")) {
        app.show_controller_guide = true;
    }
}
#endif

void guides_section(App& app) {
#ifndef _WIN32
    heading("Linux controller setup");
    controller_guide_link(app);
    wrapped("Set up Bluetooth HID access and map the four rear paddles in Steam.");
    ImGui::Spacing();
#endif
    heading("Installation guides");
    guide_link(app, "Linux and Proton", "INSTALL-LINUX.txt");
    guide_link(app, "Windows", "INSTALL-WINDOWS.txt");
    guide_link(app, "macOS and CrossOver", "INSTALL-MAC.txt");
    ImGui::Spacing();
    heading("Setup and troubleshooting");
    guide_link(app, "OpenXR registration", "OPENXR.txt");
    guide_link(app, "Testing and diagnostics", "TESTING.md");
    guide_link(app, "Four-motor controller support", "FOUR-MOTOR-RESTORATION.md");
}

void game_section(App& app) {
    heading("Game installation");
    auto label = app.target.game.empty() ? "Choose a detected installation" : app.target.source;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##detected", label.c_str())) {
        for (std::size_t i = 0; i < app.candidates.size(); ++i) {
            const auto& candidate = app.candidates[i];
            const bool legacy = lower(utf8(candidate.game.filename())) == "elite-dangerous-64";
            const auto description = candidate.source + " | " + (legacy ? "Legacy (unsupported) | " : "") +
                                     utf8(candidate.game);
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(legacy);
            if (ImGui::Selectable(description.c_str(), candidate.game == app.target.game)) {
                app.select(candidate);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (app.candidates.empty()) {
            ImGui::TextDisabled("No installations found");
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##folder", "Enter the Elite Dangerous folder", &app.path,
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.choose_game(fs::u8path(app.path));
    }
    if (ImGui::Button("Browse…")) {
#ifdef _WIN32
        try {
            const auto folder = choose_path(true, fs::u8path(app.path));
            if (!folder.empty()) {
                app.path = utf8(folder);
                app.choose_game(folder);
            }
        } catch (const std::exception& error) {
            app.warning = true;
            app.status_line = error.what();
        }
#else
        const auto start = fs::u8path(app.path);
        app.run("Waiting for folder selection…", [start]() -> Finish {
            const auto folder = choose_path(true, start);
            return [folder](App& a) {
                if (!folder.empty()) {
                    a.path = utf8(folder);
                    a.choose_game(folder);
                } else {
                    a.warning = false;
                    a.status_line = "Folder selection cancelled.";
                }
            };
        });
#endif
    }
    ImGui::SameLine();
    if (ImGui::Button("Use folder")) {
        app.choose_game(fs::u8path(app.path));
    }
    ImGui::SameLine();
    if (ImGui::Button("Rescan")) {
        app.scan(false);
    }
    if (!app.target.game.empty() && app.path != utf8(app.target.game)) {
        ImGui::TextDisabled("Choose Use folder to check this path.");
    } else if (!app.details.build.empty()) {
        wrapped(app.details.build);
        if (app.details.status.receipt) {
            ImGui::Text("Installed version %s", app.details.status.version.c_str());
        }
    }
}

void package_section(App& app) {
    heading("Mod package");
    if (!app.package_version.empty()) {
        const auto label = (app.package.empty() ? "Bundled version " : "Selected version ") + app.package_version;
        wrapped(label);
    } else {
        ImGui::TextDisabled("Choose a release ZIP to install offline.");
    }
    if (ImGui::Button("Select ZIP…")) {
#ifdef _WIN32
        fs::path zip;
        try {
            zip = choose_path(false, app.package.parent_path());
        } catch (const std::exception& error) {
            app.warning = true;
            app.status_line = error.what();
        }
        if (!zip.empty()) {
            app.run("Verifying the selected ZIP…", [zip]() -> Finish {
                const auto content = load_payload(zip);
                return [zip, version = content.version, hash = content.archive_hash](App& a) {
                    a.package = zip;
                    a.package_version = version;
                    a.package_hash = hash;
                    a.status_line = "Release ZIP verified.";
                };
            });
        }
#else
        const auto start = app.package.parent_path();
        app.run("Waiting for release ZIP selection…", [start]() -> Finish {
            const auto zip = choose_path(false, start);
            if (zip.empty()) {
                return [](App& a) {
                    a.warning = false;
                    a.status_line = "ZIP selection cancelled.";
                };
            }
            const auto content = load_payload(zip);
            return [zip, version = content.version, hash = content.archive_hash](App& a) {
                a.package = zip;
                a.package_version = version;
                a.package_hash = hash;
                a.status_line = "Release ZIP verified.";
            };
        });
#endif
    }
    if (!app.package.empty() && !app.bundled_version.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Use bundled")) {
            app.package.clear();
            app.package_version = app.bundled_version;
            app.package_hash = app.bundled_hash;
        }
    }
    ImGui::Checkbox("Include preview releases", &app.previews);
    if (ImGui::Button("Check GitHub for updates")) {
        std::string version = app.bundled_version.empty() ? "0.0.0" : app.bundled_version;
        for (const auto& value : {app.package_version, app.details.status.version}) {
            if (!value.empty() && parse_version(version) < parse_version(value)) {
                version = value;
            }
        }
        app.release.reset();
        app.run("Checking GitHub Releases…", [version, previews = app.previews]() -> Finish {
            const auto release = check_updates(version, previews);
            return [release](App& a) {
                a.release = release;
                a.status_line = release ? "Version " + release->version + " is available." :
                                         "No newer package is available on the selected release channel.";
            };
        });
    }
    if (app.release && primary(("Download " + app.release->version).c_str())) {
        app.run("Downloading and verifying the release…", [release = *app.release]() -> Finish {
            const auto zip = download_release(release);
            return [release, zip](App& a) {
                a.package = zip.path;
                a.package_version = release.version;
                a.package_hash = zip.archive_hash;
                a.release.reset();
                a.status_line = "Release verified and selected for installation.";
            };
        });
    }
}

void controller_section(App& app) {
    heading("Controller output");
    auto refresh = [&] {
        app.controllers_scanned = true;
        app.run("Detecting connected game controllers…", [file = app.package, hash = app.package_hash]() -> Finish {
            auto found = controllers(file, hash);
            return [found = std::move(found)](App& a) mutable {
                a.controllers = std::move(found);
                if (a.controllers.empty()) {
                    a.status_line = "No selectable vibration controllers found.";
                } else {
#ifdef _WIN32
                    a.status_line = "Test vibration directly in Automatic mode, or select a specific controller below.";
#else
                    a.status_line = a.controllers.size() == 1
                        ? "Test vibration directly in Automatic mode, or select a specific controller below."
                        : "Multiple controllers found. Select a specific controller below to test vibration.";
#endif
                }
            };
        });
    };
    if (!app.job.valid() && !app.controllers_scanned) refresh();

    const auto label = [](const edtrace::ControllerChoice& choice) {
        if (choice.motors & edtrace::kControllerMotorFfb) {
            if (edtrace::IsDirectInputFfbId(choice.id)) return choice.name + " (DirectInput FFB)";
            if (edtrace::IsGameInputFfbId(choice.id)) return choice.name + " (GameInput FFB)";
            return choice.name + " (Force Feedback)";
        }
        if (!choice.motors) return choice.name;
        unsigned count = 0;
        for (unsigned motor : {1u, 2u, 4u, 8u}) count += (choice.motors & motor) != 0;
        return choice.name + " (" + std::to_string(count) + " motors)";
    };
    const auto find_choice = [&] {
        return std::find_if(app.controllers.begin(), app.controllers.end(), [&](const auto& choice) {
            return choice.id == app.controller_id;
        });
    };
    const auto selected = find_choice();
    constexpr char automatic[] = "Automatic (primary gamepad)";
    const auto current = app.controller_id == "auto" ? automatic :
        (selected != app.controllers.end() ? label(*selected) : "Saved controller (unavailable)");

    ImGui::BeginDisabled(app.job.valid());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##controller", current.c_str())) {
        if (ImGui::Selectable(automatic, app.controller_id == "auto")) app.controller_id = "auto";
        for (const auto& choice : app.controllers) {
            ImGui::PushID(choice.id.c_str());
            if (ImGui::Selectable(label(choice).c_str(), app.controller_id == choice.id)) app.controller_id = choice.id;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const bool available = find_choice() != app.controllers.end();
#ifdef _WIN32
    const bool has_rumble = std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) {
        return (c.motors & 3u) != 0;
    });
    const bool can_test = available || (app.controller_id == "auto" && has_rumble);
#else
    const bool can_test = available || (app.controller_id == "auto" && app.controllers.size() == 1);
#endif
    if (ImGui::Button("Refresh")) refresh();
    ImGui::SameLine();
    ImGui::BeginDisabled(!can_test);
    if (ImGui::Button("Test vibration")) {
        app.run("Sending a short vibration pulse…",
                [file = app.package, hash = app.package_hash, id = app.controller_id]() -> Finish {
            auto result = test_controller(file, hash, id);
            return [result = std::move(result)](App& a) {
                for (auto& choice : a.controllers) {
                    if (choice.id == result.id) choice.motors = result.motors;
                }
                a.status_line = "Test pulse sent. Check which controller vibrated.";
            };
        });
    }
    ImGui::EndDisabled();
    const bool fits = ImGui::GetContentRegionAvail().x >= ImGui::CalcTextSize("Refresh  Test vibration  Save selection").x +
                      6 * ImGui::GetStyle().FramePadding.x + 2 * ImGui::GetStyle().ItemSpacing.x;
    if (fits) ImGui::SameLine();
    ImGui::BeginDisabled(!app.details.live || app.path != utf8(app.target.game) ||
                         (app.controller_id != "auto" && !available));
    if (primary("Save selection")) {
        if (!app.details.controller) {
            app.pending_controller = app.controller_id;
            app.warning = false;
            app.status_line = "Selection will be written to nhoe.ini when you install.";
        } else {
            app.run("Saving controller selection…", [target = app.target, id = app.controller_id]() -> Finish {
                save_controller(target.game, id);
                return [id](App& a) {
                    a.details.controller = id;
                    a.pending_controller.reset();
                    a.status_line = "Selection saved to nhoe.ini. It takes effect the next time you launch Elite.";
                };
            });
        }
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (!app.details.live) wrapped("Select your game folder in Installation to save a controller.");
    else if (!app.details.controller) wrapped("Save your selection here, then install from the Installation tab.");
    else wrapped("Save updates nhoe.ini for the selected game folder.");
    ImGui::Spacing();
#ifdef _WIN32
    muted_wrapped("Leave Automatic selected for single-gamepad setups and Steam Input. Save a specific "
                  "controller when multiple devices are connected, or to route haptics to a rumble flight "
                  "stick, racing wheel, or Force Feedback controller. Force Feedback output starts capped "
                  "at 30% strength and can be tuned or mirrored alongside a gamepad under [ForceFeedback] "
                  "in nhoe.ini.");
#else
    muted_wrapped("Automatic follows XInput slot 0. Save a physical controller to drive it directly through "
                  "SDL2 alongside Steam Input.");
    ImGui::Spacing();
    controller_guide_link(app);
#endif
}

void run_install(App& app, bool repair) {
    InstallOptions options{};
    options.chain_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Chain;
    options.replace_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Replace;
    options.reset_config = app.reset;
    options.repair = repair;
    options.controller_device = app.pending_controller;
    if (!repair && !options.chain_foreign && app.details.status.proxy != "chain" &&
        app.details.status.chain_target.empty() &&
        (app.chain_dll_dirty || (app.reset && !app.chain_dll.empty() && app.chain_dll != "invalid"))) {
        options.chain_dll = app.chain_dll;
    }
    app.run(repair ? "Repairing files from the verified package…" : "Verifying and installing the package…",
            [target = app.target, file = app.package, hash = app.package_hash, options = std::move(options),
             openxr = app.openxr]() -> Finish {
        const auto package = load_payload(file, hash);
        install(target.game, package, options);
        std::string message = "Version " + package.version + (options.repair ? " repaired." : " installed.");
        bool integration_warning = false;
        if (openxr) {
            try {
                set_openxr(target.game, true);
            } catch (const std::exception& error) {
                message += " " + std::string(error.what());
                integration_warning = true;
            }
        }
        auto readback = game_details(target);
        return [target, readback = std::move(readback), message, integration_warning](App& a) mutable {
            a.finish_selection(target, std::move(readback));
            a.status_line = message;
            a.warning = integration_warning;
        };
    });
}

void launch_section(App& app) {
#ifndef _WIN32
    heading("Steam launch options");
    ImGui::Checkbox("SteamVR companion", &app.vr);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    muted_wrapped("Check only for SteamVR VR controller haptics.");
    muted_wrapped("Starts the native Linux SteamVR bridge alongside Proton so VR controllers vibrate. "
                  "Leave unchecked for gamepad play (including saved controllers from the Controller tab) "
                  "or OpenXR-only VR (WiVRn, Monado, OpenComposite).");
    if (app.target.game.empty()) {
        ImGui::TextDisabled("Select a game folder to see launch options.");
    } else {
        try {
            auto options = launch_options({}, app.target.game, app.vr);
            ImGui::InputTextMultiline("##launch", &options, ImVec2(-1, 74 * app.scale), ImGuiInputTextFlags_ReadOnly);
            if (ImGui::Button("Copy launch options")) {
                ImGui::SetClipboardText(options.c_str());
                app.warning = false;
                app.status_line = "Launch options copied. Merge them into your existing launcher options.";
            }
        } catch (const std::exception& error) {
            wrapped(error.what());
        }
        if (app.details.accounts.size() > 1) {
            ImGui::SetNextItemWidth(-1);
            const auto& accounts = app.details.accounts;
            const auto* selected = app.account < 0 ? "Choose a Steam account" : accounts.at(app.account).label.c_str();
            if (ImGui::BeginCombo("##account", selected)) {
                for (std::size_t i = 0; i < accounts.size(); ++i) {
                    if (ImGui::Selectable(accounts[i].label.c_str(), app.account == static_cast<int>(i))) {
                        app.account = static_cast<int>(i);
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (!app.details.steam_error.empty()) {
            wrapped(app.details.steam_error);
        }
        ImGui::BeginDisabled(app.account < 0 || !app.details.status.receipt || !app.details.live);
        if (ImGui::Button("Preview Steam changes")) {
            const auto account = app.details.accounts.at(app.account).configuration;
            app.run("Reading the selected Steam account…", [target = app.target, account, vr = app.vr]() -> Finish {
                auto expected = preview_steam(target.game, target.steam_root, account, vr);
                return [expected = std::move(expected)](App& a) mutable {
                    a.preview = std::move(expected);
                    a.show_preview = true;
                    a.status_line = "Review the Launch Options before applying.";
                };
            });
        }
        ImGui::EndDisabled();
        wrapped("Exit Steam before applying changes. If you copy instead, keep your existing launcher options.");
    }
#else
    heading("SteamVR");
    wrapped("SteamVR starts its companion when you launch Elite with a headset.");
#endif
    ImGui::Spacing();
    heading("OpenXR");
    const auto registered = app.details.openxr;
    ImGui::Checkbox("Register OpenXR haptics", &app.openxr);
#ifndef _WIN32
    muted_wrapped("Check only if you play Elite in VR through a native Linux OpenXR runtime "
                  "(such as WiVRn or Monado via OpenComposite/xrizer) and want VR controller haptics. "
                  "Adds a per-user OpenXR API layer without changing your runtime or bindings. "
                  "Leave unchecked for gamepad play or SteamVR.");
#else
    muted_wrapped("Check only if you play Elite in VR through an OpenXR frontend "
                  "(such as OpenComposite) and want VR controller haptics. "
                  "Adds a per-user OpenXR API layer without changing your runtime or bindings. "
                  "Leave unchecked for gamepad play, SteamVR, or native Meta/Oculus VR.");
#endif
    if (app.details.status.receipt && app.details.live && app.openxr != registered &&
        ImGui::Button(app.openxr ? "Register OpenXR" : "Remove OpenXR registration")) {
        app.run("Updating OpenXR registration…", [target = app.target, enabled = app.openxr]() -> Finish {
            set_openxr(target.game, enabled);
            auto readback = game_details(target);
            return [target, readback = std::move(readback), enabled](App& a) mutable {
                a.finish_selection(target, std::move(readback));
                a.status_line = enabled ? "OpenXR registration checked." : "OpenXR registration updated.";
            };
        });
    }
}

void actions(App& app) {
    const auto& status = app.details.status;
    if (status.foreign) {
        ImGui::PushStyleColor(ImGuiCol_Text, amber);
        wrapped((status.can_chain_foreign || status.can_replace_foreign)
                    ? "Another DirectInput proxy (dinput8.dll) is installed."
                    : "Another DirectInput proxy is installed and cannot be replaced automatically. Move or restore it first.");
        ImGui::PopStyleColor();
        if (status.can_chain_foreign && status.can_replace_foreign) {
            if (ImGui::RadioButton("Chain alongside EDUP-NHOE (recommended)",
                                   app.foreign_action == ForeignAction::Chain)) {
                app.foreign_action = ForeignAction::Chain;
            }
            muted_wrapped("Renames the existing dinput8.dll to dinput8_previous.dll so both mods load.");
            if (ImGui::RadioButton("Back up and replace dinput8.dll",
                                   app.foreign_action == ForeignAction::Replace)) {
                app.foreign_action = ForeignAction::Replace;
            }
            muted_wrapped("Disables the other mod and keeps a backup for uninstall.");
        } else if (status.can_chain_foreign) {
            bool chain_checked = app.foreign_action == ForeignAction::Chain;
            if (ImGui::Checkbox("Chain existing dinput8.dll as dinput8_previous.dll", &chain_checked)) {
                app.foreign_action = chain_checked ? ForeignAction::Chain : ForeignAction::None;
            }
        } else if (status.can_replace_foreign) {
            bool replace_checked = app.foreign_action == ForeignAction::Replace;
            if (ImGui::Checkbox("Back up and replace dinput8.dll", &replace_checked)) {
                app.foreign_action = replace_checked ? ForeignAction::Replace : ForeignAction::None;
            }
        }
    } else if (!app.target.game.empty()) {
        if (!status.chain_target.empty()) {
            if (status.proxy == "chain") {
                if (status.chain_target == edtrace::kLegacyEarlyChainTargetName) {
                    muted_wrapped("Legacy early DirectInput chain active (ed_rumble_dinput8_previous.dll). "
                                  "Updating migrates it to dinput8_previous.dll.");
                } else {
                    muted_wrapped("Early DirectInput chain active (" + status.chain_target + ").");
                }
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text, amber);
                wrapped("Early DirectInput chain target detected (" + status.chain_target +
                        "), but early-chain mode is not active. " +
                        (status.receipt ? "Reinstall or repair to restore early-chain mode."
                                        : "Install will enable early-chain mode automatically."));
                ImGui::PopStyleColor();
            }
        } else if (!status.detected_chain_dlls.empty() ||
                   (!status.saved_chain_dll.empty() && status.saved_chain_dll != "none")) {
            ImGui::TextUnformatted("DirectInput chain (nhoe.ini)");
            const bool is_none = app.chain_dll.empty() || app.chain_dll == "none";
            const bool is_invalid = app.chain_dll == "invalid";
            const std::string combo_label = is_none ? "None (system DirectInput)"
                                                    : (is_invalid ? "Invalid setting in nhoe.ini" : app.chain_dll);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##chain_dll", combo_label.c_str())) {
                if (ImGui::Selectable("None (system DirectInput)", is_none)) {
                    app.chain_dll = "none";
                    app.chain_dll_dirty = true;
                }
                for (const auto& candidate : status.detected_chain_dlls) {
                    if (ImGui::Selectable(candidate.c_str(), app.chain_dll == candidate)) {
                        app.chain_dll = candidate;
                        app.chain_dll_dirty = true;
                    }
                }
                ImGui::EndCombo();
            }
            if (is_invalid) {
                ImGui::PushStyleColor(ImGuiCol_Text, amber);
                wrapped("The [Proxy] ChainDll value in nhoe.ini is invalid. Choose a detected DLL or None and save.");
                ImGui::PopStyleColor();
            }
            const std::string saved_effective = status.saved_chain_dll.empty() ? "none" : status.saved_chain_dll;
            const bool unsaved = !is_invalid &&
                (app.chain_dll_dirty ? (app.chain_dll != status.saved_chain_dll)
                                     : (app.chain_dll != saved_effective));
            if (status.receipt && app.details.has_config && unsaved) {
                if (!app.chain_dll_dirty && status.saved_chain_dll.empty() && !is_none) {
                    muted_wrapped("Detected candidate is not saved to nhoe.ini yet.");
                }
                if (ImGui::Button("Save chain setting")) {
                    app.run("Saving DirectInput chain setting…",
                            [target = app.target, value = app.chain_dll]() -> Finish {
                        save_chain_dll(target.game, value);
                        auto readback = game_details(target);
                        return [target, readback = std::move(readback)](App& a) mutable {
                            a.finish_selection(target, std::move(readback));
                            a.status_line = "DirectInput chain setting saved to nhoe.ini.";
                        };
                    });
                }
            }
        }
    }
    if (!app.target.game.empty()) {
        if (status.legacy_config) {
            wrapped("When nhoe.ini is absent, install copies your existing settings from ed-onfoot-haptics.ini.");
        }
        if (app.details.has_config) {
            ImGui::Checkbox("Reset nhoe.ini and keep a backup", &app.reset);
        }
    }
    const char* install_label = "Install mod";
    if (status.receipt) {
        bool newer = false;
        bool older = false;
        try {
            if (!app.package_version.empty() && !status.version.empty()) {
                const auto pkg = parse_version(app.package_version);
                const auto cur = parse_version(status.version);
                newer = cur < pkg;
                older = pkg < cur;
            }
        } catch (const std::exception&) {
            newer = app.package_version != status.version;
        }
        install_label = newer ? "Update mod" : older ? "Install selected package" : "Reinstall mod";
    }
    const bool foreign_ready = !status.foreign ||
        (app.foreign_action == ForeignAction::Chain && status.can_chain_foreign) ||
        (app.foreign_action == ForeignAction::Replace && status.can_replace_foreign);
    ImGui::BeginDisabled(!app.details.live || app.package_version.empty() || !foreign_ready);
    if (primary(install_label)) {
        run_install(app, false);
    }
    ImGui::EndDisabled();
    if (status.receipt) {
        ImGui::SameLine();
        if (ImGui::Button("Verify files")) {
            app.run("Checking installed files…", [game = app.target.game]() -> Finish {
                const auto problems = verify_install(game);
                return [problems](App& a) {
                    a.warning = !problems.empty();
                    a.status_line = problems.empty() ? "Installed files verified." : "";
                    for (const auto& problem : problems) {
                        a.status_line += problem + "\n";
                    }
                };
            });
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!app.details.live || app.package_version != status.version || status.foreign);
        if (ImGui::Button("Repair")) {
            run_install(app, true);
        }
        ImGui::EndDisabled();
        if (ImGui::Button("Uninstall…")) {
            app.remove_config = false;
            app.remove_vr_wrapper = false;
            app.show_uninstall = true;
        }
    }
    if (status.recovery_pending) {
        if (ImGui::Button("Recover interrupted install")) {
            app.run("Recovering the installation…", [target = app.target]() -> Finish {
                recover(target.game);
                auto readback = game_details(target);
                return [target, readback = std::move(readback)](App& a) mutable {
                    a.finish_selection(target, std::move(readback));
                    a.status_line = "Installation recovery complete.";
                };
            });
        }
    }
    if (!app.target.game.empty()) {
        if (ImGui::SmallButton("Game folder")) {
            path_action(app, app.target.game);
        }
        if (app.details.has_config) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Open nhoe.ini")) {
                path_action(app, app.target.game / "nhoe.ini");
            }
        }
        if (!app.details.diagnostics.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Diagnostics")) {
                path_action(app, app.details.diagnostics);
            }
        }
    }
}

void installation_section(App& app) {
    const bool columns = ImGui::GetContentRegionAvail().x >= 800 * app.scale &&
        ImGui::BeginTable("Installation layout", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV);
    if (columns) {
        ImGui::TableSetupColumn("Game and package", ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("Mod actions", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextColumn();
    }
    ImGui::BeginDisabled(app.job.valid());
    game_section(app);
    ImGui::Spacing();
    ImGui::Separator();
    package_section(app);
    ImGui::EndDisabled();
    if (columns) {
        ImGui::TableNextColumn();
    } else {
        ImGui::Spacing();
        ImGui::Separator();
    }
    heading("Mod actions");
    ImGui::BeginDisabled(app.job.valid() || (!app.target.game.empty() && app.path != utf8(app.target.game)));
    actions(app);
    ImGui::EndDisabled();
#ifndef _WIN32
    ImGui::Spacing();
    ImGui::Separator();
    heading("Controller help");
    controller_guide_link(app);
    if (app.hid) {
        ImGui::PushStyleColor(ImGuiCol_Text, amber);
        wrapped(*app.hid);
        ImGui::PopStyleColor();
    }
#endif
    if (columns) {
        ImGui::EndTable();
    }
}

#ifndef _WIN32
std::string reflow_guide_prose(std::string_view instructions) {
    std::string display;
    bool previous_prose = false;
    while (!instructions.empty()) {
        const auto newline = instructions.find('\n');
        auto line = instructions.substr(0, newline);
        const auto first = line.find_first_not_of(' ');
        const auto content = first == line.npos ? std::string_view{} : line.substr(first);
        const bool list_item = content.size() > 2 && content.substr(1, 2) == ". ";
        const bool url = content.substr(0, 8) == "https://";
        const bool continuation = previous_prose && !content.empty() && !list_item && !url;
        if (continuation) {
            display.back() = ' ';
            line = content;
        }
        display.append(line);
        display += '\n';
        // The plain-text guide starts command blocks after a blank line and indents them.
        previous_prose = !url && (continuation || first < 5);
        instructions.remove_prefix(newline == instructions.npos ? instructions.size() : newline + 1);
    }
    return display;
}

void controller_guide_tab(const char* label, std::string_view instructions, ImGuiTabItemFlags flags = 0) {
    if (ImGui::BeginTabItem(label, nullptr, flags)) {
        if (ImGui::BeginChild(label, ImVec2(0, -ImGui::GetFrameHeightWithSpacing()))) {
            wrapped(instructions);
        }
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
}
#endif

void dialogs(App& app) {
    const auto* screen = ImGui::GetMainViewport();
#ifndef _WIN32
    const bool open_controller_guide = app.show_controller_guide;
    if (open_controller_guide) {
        app.show_controller_guide = false;
        ImGui::OpenPopup("Xbox Elite Series 2 setup");
    }
    ImGui::SetNextWindowSize(ImVec2(std::min(770 * app.scale, screen->WorkSize.x - 24),
                                    std::min(640 * app.scale, screen->WorkSize.y - 24)));
    ImGui::SetNextWindowPos(screen->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Xbox Elite Series 2 setup", nullptr, ImGuiWindowFlags_NoResize)) {
        constexpr std::string_view guide(elite_controller_guide);
        constexpr auto introduction = guide.find('\n') + 1;
        constexpr auto steam_part = guide.find("\nPart 2. ");
        static_assert(steam_part != std::string_view::npos);
        static const auto hid_instructions = reflow_guide_prose(guide.substr(introduction, steam_part - introduction));
        static const auto steam_instructions = reflow_guide_prose(guide.substr(steam_part + 1));
        if (ImGui::BeginTabBar("Elite Series 2 guide sections", ImGuiTabBarFlags_DrawSelectedOverline)) {
            controller_guide_tab("Linux HID access", hid_instructions);
            controller_guide_tab("Steam Input paddles", steam_instructions,
                                 open_controller_guide ? ImGuiTabItemFlags_SetSelected : 0);
            ImGui::EndTabBar();
        }
        if (ImGui::Button("Copy instructions")) {
            ImGui::SetClipboardText(elite_controller_guide);
        }
        ImGui::SameLine();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
#endif
    if (app.show_preview) {
        app.show_preview = false;
        ImGui::OpenPopup("Review Steam changes");
    }
    ImGui::SetNextWindowSize(ImVec2(std::min(650 * app.scale, screen->WorkSize.x - 24), 0));
    if (ImGui::BeginPopupModal("Review Steam changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        heading("Before");
        ImGui::InputTextMultiline("##before", &app.preview.before, ImVec2(-1, 74 * app.scale), ImGuiInputTextFlags_ReadOnly);
        heading("After");
        ImGui::InputTextMultiline("##after", &app.preview.after, ImVec2(-1, 90 * app.scale), ImGuiInputTextFlags_ReadOnly);
        wrapped("Only Elite Dangerous Launch Options will be patched in the selected Steam account.");
        if (primary("Apply to Steam")) {
            const auto file = app.details.accounts.at(app.account).configuration;
            app.run("Applying the reviewed Steam changes…", [target = app.target, file, preview = app.preview]() -> Finish {
                apply_steam(target.game, target.steam_root, file, preview);
                return [](App& a) { a.status_line = "Steam Launch Options updated."; };
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (app.show_uninstall) {
        app.show_uninstall = false;
        ImGui::OpenPopup("Uninstall EDUP-NHOE");
    }
    ImGui::SetNextWindowSize(ImVec2(std::min(540 * app.scale, screen->WorkSize.x - 24), 0));
    if (ImGui::BeginPopupModal("Uninstall EDUP-NHOE", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        wrapped("Remove the mod and reverse its launcher and OpenXR setup.");
        ImGui::Checkbox("Remove installer-created nhoe.ini if unchanged", &app.remove_config);
#ifndef _WIN32
        ImGui::Checkbox("Remove the SteamVR launch script", &app.remove_vr_wrapper);
        wrapped("Clear any manual launch options before removing the script.");
#endif
        if (primary("Uninstall mod")) {
            app.run("Removing installer-managed files…", [target = app.target, remove = app.remove_config,
                    remove_wrapper = app.remove_vr_wrapper]() -> Finish {
                const auto preserved = uninstall(target.game, remove, remove_wrapper);
                auto readback = game_details(target);
                return [target, readback = std::move(readback), preserved](App& a) mutable {
                    a.finish_selection(target, std::move(readback));
                    a.status_line = "Mod uninstalled.";
                    for (const auto& file : preserved) {
                        a.status_line += "\n" + file;
                    }
                };
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

ImFont* installer_font(float pixels, const unsigned char* data, std::size_t size) {
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;
    static const ImWchar ranges[] = {0x20, 0x24f, 0x370, 0x52f, 0x2000, 0x206f, 0};
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
        const_cast<unsigned char*>(data), static_cast<int>(size), pixels, &config, ranges);
}

void apply_style_and_fonts(App& app, float scale) {
    scale = std::clamp(scale, 0.75f, 3.0f);
    app.scale = scale;
    auto& io = ImGui::GetIO();
    io.Fonts->Clear();
    app.body = installer_font(17 * scale, font_data::regular, sizeof(font_data::regular));
    app.title = installer_font(32 * scale, font_data::bold, sizeof(font_data::bold));
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = ImVec2(20, 16);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(8, 8);
    style.CellPadding = ImVec2(12, 6);
    style.WindowRounding = 0;
    style.ChildRounding = 5;
    style.FrameRounding = 4;
    style.PopupRounding = 5;
    style.FrameBorderSize = 1;
    style.Colors[ImGuiCol_Text] = ink;
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.61f, 0.69f, 0.75f, 1);
    style.Colors[ImGuiCol_WindowBg] = background;
    style.Colors[ImGuiCol_ChildBg] = surface;
    style.Colors[ImGuiCol_PopupBg] = surface;
    style.Colors[ImGuiCol_Border] = line;
    style.Colors[ImGuiCol_Separator] = line;
    style.Colors[ImGuiCol_FrameBg] = background;
    style.Colors[ImGuiCol_FrameBgHovered] = surface;
    style.Colors[ImGuiCol_FrameBgActive] = line;
    style.Colors[ImGuiCol_Button] = surface;
    style.Colors[ImGuiCol_ButtonHovered] = line;
    style.Colors[ImGuiCol_ButtonActive] = line;
    style.Colors[ImGuiCol_Header] = surface;
    style.Colors[ImGuiCol_HeaderHovered] = line;
    style.Colors[ImGuiCol_HeaderActive] = line;
    style.Colors[ImGuiCol_CheckMark] = blue;
    style.Colors[ImGuiCol_TextLink] = blue;
    style.Colors[ImGuiCol_Tab] = background;
    style.Colors[ImGuiCol_TabHovered] = line;
    style.Colors[ImGuiCol_TabSelected] = surface;
    style.Colors[ImGuiCol_TabSelectedOverline] = blue;
    style.Colors[ImGuiCol_TabDimmed] = background;
    style.Colors[ImGuiCol_TabDimmedSelected] = surface;
    style.Colors[ImGuiCol_TabDimmedSelectedOverline] = blue;
    style.Colors[ImGuiCol_NavCursor] = amber;
    style.ScaleAllSizes(scale);
}

} // namespace

void configure_ui(float scale) {
    auto& app = instance();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    apply_style_and_fonts(app, scale);
}

void rescale_ui(float scale) {
    auto& app = instance();
    apply_style_and_fonts(app, scale);
}

void shutdown_ui() {
    auto& app = instance();
    if (app.job.valid()) {
        try { app.job.wait(); } catch (...) {}
        try { (void)app.job.get(); } catch (...) {}
    }
}

void render_ui() {
    auto& app = instance();
    app.poll();
    if (!app.startup) {
        app.startup = true;
        app.scan(true);
    }
    const auto* screen = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(screen->WorkPos);
    ImGui::SetNextWindowSize(screen->WorkSize);
    ImGui::Begin("EDUP-NHOE", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
    ImGui::PushFont(app.title);
    ImGui::TextUnformatted("EDUP-NHOE");
    ImGui::PopFont();
    ImGui::TextUnformatted("Haptics installer for Elite Dangerous");
    ImGui::PushFont(app.body);
    ImGui::Spacing();
    const auto line_height = ImGui::GetTextLineHeight();
    const auto status_height = std::clamp(ImGui::CalcTextSize(app.status_line.c_str(), nullptr, false,
        ImGui::GetContentRegionAvail().x).y, line_height, 3 * line_height);
    const ImVec2 tab_body(0, -status_height - 2 * ImGui::GetStyle().ItemSpacing.y - 2);
    if (ImGui::BeginTabBar("Installer sections", ImGuiTabBarFlags_DrawSelectedOverline)) {
        if (ImGui::BeginTabItem("Installation")) {
            if (ImGui::BeginChild("Installation controls", tab_body)) {
                installation_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Controller")) {
            if (ImGui::BeginChild("Controller controls", tab_body)) {
                controller_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Launch setup")) {
            if (ImGui::BeginChild("Launch controls", tab_body)) {
                ImGui::BeginDisabled(app.job.valid() || (!app.target.game.empty() && app.path != utf8(app.target.game)));
                launch_section(app);
                ImGui::EndDisabled();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Guides")) {
            if (ImGui::BeginChild("Guide links", tab_body)) {
                guides_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    if (ImGui::BeginChild("Installer status", ImVec2(0, 0))) {
        ImGui::PushStyleColor(ImGuiCol_Text, app.warning ? amber : blue);
        wrapped(app.status_line);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    dialogs(app);
    ImGui::PopFont();
    ImGui::End();
}

} // namespace nhoe
