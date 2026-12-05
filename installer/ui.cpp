#include "ui.hpp"
#include "installer_fonts.hpp"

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
constexpr float sidebar_width = 342;

struct App;
using Finish = std::function<void(App&)>;

struct GameDetails {
    std::string build;
    InstallStatus status;
    bool live = false;
    std::vector<SteamAccount> accounts;
    std::string steam_error;
    bool openxr = false;
};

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
    details.openxr = openxr_registered(candidate.game);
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
    bool replace = false;
    bool reset = false;
    bool openxr = false;
    bool remove_config = false;
    bool remove_vr_wrapper = false;
    bool startup = false;
    int account = -1;
    LaunchEdit preview;
    bool show_preview = false;
    std::optional<std::string> hid;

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
            job.get()(*this);
        } catch (const std::exception& error) {
            warning = true;
            status_line = error.what();
        }
    }

    void finish_selection(Candidate selection, GameDetails readback) {
        target = std::move(selection);
        details = std::move(readback);
        path = utf8(target.game);
        openxr = details.openxr;
        account = details.accounts.size() == 1 ? 0 : -1;
        replace = false;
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
                app.status_line = app.candidates.empty() ? "Browse to the folder where Elite Dangerous is installed." :
                    "Choose a Live installation.";
                if (!discovery_error.empty()) {
                    app.status_line = "Automatic detection stopped. Choose the game folder manually.";
                    app.warning = true;
                }
                if (!saved.empty() && fs::is_directory(fs::u8path(saved))) {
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

void run_install(App& app, bool repair) {
    app.run(repair ? "Repairing files from the verified package…" : "Verifying and installing the package…",
            [target = app.target, file = app.package, hash = app.package_hash, repair, replace = app.replace, reset = app.reset,
             openxr = app.openxr]() -> Finish {
        const auto package = load_payload(file, hash);
        install(target.game, package, {replace, reset, repair});
        std::string message = "Version " + package.version + (repair ? " repaired." : " installed.");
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
    heading("Launch setup");
#ifndef _WIN32
    ImGui::Checkbox("SteamVR companion", &app.vr);
    if (app.target.game.empty()) {
        ImGui::TextDisabled("Select a game folder to see launch options.");
    } else {
        try {
            auto options = launch_options({}, app.target.game, app.vr);
            ImGui::InputTextMultiline("##launch", &options, ImVec2(-1, 74 * app.scale), ImGuiInputTextFlags_ReadOnly);
            if (ImGui::Button("Copy launch options")) {
                ImGui::SetClipboardText(options.c_str());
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
        if (app.hid) {
            wrapped(*app.hid);
        }
    }
#else
    wrapped("SteamVR starts its companion when you launch Elite with a headset.");
#endif
    const auto registered = app.details.openxr;
    ImGui::Checkbox("Register OpenXR haptics", &app.openxr);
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
        wrapped("Another DirectInput proxy is installed.");
        ImGui::PopStyleColor();
        ImGui::Checkbox("Back up and replace dinput8.dll", &app.replace);
    }
    if (!app.target.game.empty()) {
        if (status.legacy_config) {
            wrapped("When nhoe.ini is absent, install copies your existing settings from ed-onfoot-haptics.ini.");
        }
        if (plain_file(app.target.game / "nhoe.ini")) {
            ImGui::Checkbox("Reset nhoe.ini and keep a backup", &app.reset);
        }
    }
    ImGui::BeginDisabled(!app.details.live || app.package_version.empty() || (status.foreign && !app.replace));
    if (primary(status.receipt && app.package_version != status.version ? "Update mod" :
                status.receipt ? "Reinstall mod" : "Install mod")) {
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
            ImGui::OpenPopup("Uninstall EDUP-NHOE");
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
        if (plain_file(app.target.game / "nhoe.ini")) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Open nhoe.ini")) {
                path_action(app, app.target.game / "nhoe.ini");
            }
        }
#ifdef _WIN32
        const auto diagnostics = environment("TEMP") / "EDRumbleRestoration";
#else
        fs::path diagnostics;
        if (!app.target.prefix.empty()) {
            const auto users = app.target.prefix / "drive_c/users";
            for (const auto& user : {"steamuser", "crossover"}) {
                for (const auto* temp : {"Temp", "AppData/Local/Temp"}) {
                    const auto candidate = users / user / temp / "EDRumbleRestoration";
                    if (fs::is_directory(candidate)) {
                        diagnostics = candidate;
                        break;
                    }
                }
                if (!diagnostics.empty()) {
                    break;
                }
            }
        }
#endif
        if (!diagnostics.empty() && fs::is_directory(diagnostics)) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Diagnostics")) {
                path_action(app, diagnostics);
            }
        }
    }
}

void dialogs(App& app) {
    if (app.show_preview) {
        app.show_preview = false;
        ImGui::OpenPopup("Review Steam changes");
    }
    ImGui::SetNextWindowSize(ImVec2(650 * app.scale, 0), ImGuiCond_Appearing);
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
    if (ImGui::BeginPopupModal("Uninstall EDUP-NHOE", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Remove the mod and reverse its launcher and OpenXR setup.");
        ImGui::Checkbox("Remove unmodified installer-created nhoe.ini", &app.remove_config);
#ifndef _WIN32
        ImGui::Checkbox("Remove the SteamVR script after clearing manual launch options", &app.remove_vr_wrapper);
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

} // namespace

void configure_ui(float scale) {
    auto& app = instance();
    app.scale = scale;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    app.body = installer_font(17 * scale, font_data::regular, sizeof(font_data::regular));
    app.title = installer_font(36 * scale, font_data::bold, sizeof(font_data::bold));
    auto& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(23, 21);
    style.FramePadding = ImVec2(11, 7);
    style.ItemSpacing = ImVec2(8, 9);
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
    style.Colors[ImGuiCol_NavCursor] = amber;
    style.ScaleAllSizes(scale);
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
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PushFont(app.title);
    ImGui::TextUnformatted("EDUP-NHOE");
    ImGui::PopFont();
    ImGui::TextUnformatted("Haptics installer for Elite Dangerous");
    ImGui::Separator();
    ImGui::PushFont(app.body);
    ImGui::BeginDisabled(app.job.valid());
    const bool columns = ImGui::GetContentRegionAvail().x >= 780 * app.scale;
    if (columns) {
        ImGui::BeginChild("Game and package", ImVec2(-sidebar_width * app.scale, 0),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    }
    game_section(app);
    ImGui::Spacing();
    ImGui::Separator();
    package_section(app);
    if (columns) {
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("Launch and actions", ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    } else {
        ImGui::Separator();
    }
    ImGui::BeginDisabled(!app.target.game.empty() && app.path != utf8(app.target.game));
    launch_section(app);
    ImGui::Spacing();
    ImGui::Separator();
    actions(app);
    ImGui::EndDisabled();
    if (columns) {
        ImGui::EndChild();
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, app.warning ? amber : blue);
    wrapped(app.status_line);
    ImGui::PopStyleColor();
    dialogs(app);
    ImGui::PopFont();
    ImGui::End();
}

} // namespace nhoe
