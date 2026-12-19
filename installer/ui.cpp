#include "ui.hpp"
#include "controller.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/proxy_chain.hpp"
#include "installer_fonts.hpp"
#ifndef _WIN32
#include "elite_controller_guide.hpp"
#endif
#include "edtrace/seat.hpp"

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
    edtrace::seat::Profile seat;
};

fs::path find_diagnostics(const Candidate& candidate) {
    std::error_code ec;
#ifdef _WIN32
    const auto temp = fs::temp_directory_path(ec);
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
    details.seat = edtrace::seat::Profile::Parse(saved_seat(candidate.game));
    return details;
}

struct App {
    float scale = 1.0f;
    ImFont* title = nullptr;
    ImFont* body = nullptr;
    ImFont* section = nullptr;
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
    std::optional<Release> release, installer_release;
    bool can_update_installer = false;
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
    bool pending_viper_group = false;
    std::string controller_id = "auto";
    bool controllers_scanned = false;
    edtrace::seat::Profile seat;
    std::vector<edtrace::seat::Device> seats;
    bool seats_scanned = false;
#ifdef _WIN32
    bool detailed_logging = detailed_device_logging();
#endif
    edtrace::FeedbackRoutes routes{};
    bool multi = false;
    bool effects = false;

    std::string device_versions() const {
        return nhoe::device_versions(details.status, !target.game.empty(), package_version);
    }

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
        seat = details.seat;
        seats.clear();
        seats_scanned = false;
#ifdef _WIN32
        multi = routes.Parse(controller_id);
        if (multi) controller_id = "auto";
        else routes = {};
#endif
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
    ImGui::PushFont(instance().section);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void wrapped(std::string_view text) {
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

void muted_wrapped(std::string_view text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(715 * instance().scale, ImGui::GetContentRegionAvail().x));
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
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
    const bool columns = ImGui::GetContentRegionAvail().x >= 750 * app.scale &&
        ImGui::BeginTable("Guides", 2, ImGuiTableFlags_BordersInnerV);
    if (columns) ImGui::TableNextColumn();
    heading("Installation guides");
    muted_wrapped("Choose your platform to open the guide on GitHub.");
    guide_link(app, "Linux and Proton", "INSTALL-LINUX.txt");
    guide_link(app, "Windows", "INSTALL-WINDOWS.txt");
    guide_link(app, "macOS and CrossOver", "INSTALL-MAC.txt");
    ImGui::Spacing();
    if (columns) ImGui::TableNextColumn();
    heading("Controller guides");
    muted_wrapped("Check compatibility, device modes and motor settings.");
    guide_link(app, "Four-motor controller support", "FOUR-MOTOR-RESTORATION.md");
    guide_link(app, "Turtle Beach VelocityOne setup (Windows)", "TURTLE-BEACH.md");
    guide_link(app, "Thrustmaster flight stick setup (Windows)", "THRUSTMASTER.md");
    if (columns) ImGui::EndTable();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    heading("Troubleshooting");
    guide_link(app, "Testing and diagnostics", "TESTING.md");
    guide_link(app, "OpenXR registration", "OPENXR.txt");
}

void game_section(App& app) {
    heading("Game folder");
    muted_wrapped("Choose the Live installation of Elite Dangerous. Legacy is unsupported.");
    auto label = app.target.game.empty() ? "Choose a detected installation" : app.target.source;
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(app.candidates.empty());
    if (app.candidates.empty()) label = "No game detected";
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
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##folder", "Enter the Elite Dangerous folder", &app.path,
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.choose_game(fs::u8path(app.path));
    }
    if (!app.path.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", app.path.c_str());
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
    ImGui::BeginDisabled(app.path.empty() || app.path == utf8(app.target.game));
    if (ImGui::Button("Use folder")) {
        app.choose_game(fs::u8path(app.path));
    }
    ImGui::EndDisabled();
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
    ImGui::Spacing();
    if (ImGui::Checkbox("Include preview releases", &app.previews)) {
        app.release.reset();
        app.installer_release.reset();
    }
    if (ImGui::GetContentRegionAvail().x >= 475 * app.scale) ImGui::SameLine();
    if (ImGui::Button("Check GitHub for updates")) {
        std::string version = app.bundled_version.empty() ? "0.0.0" : app.bundled_version;
        for (const auto& value : {app.package_version, app.details.status.version}) {
            if (!value.empty() && parse_version(version) < parse_version(value)) {
                version = value;
            }
        }
        app.release.reset();
        app.installer_release.reset();
        app.run("Checking GitHub Releases…", [version, previews = app.previews]() -> Finish {
            std::optional<Release> installer;
            const auto release = check_updates(version, previews, &installer);
            return [release, installer](App& a) {
                a.release = release;
                a.installer_release = installer;
                a.can_update_installer = installer && portable_installer();
                a.status_line = installer ? "Installer " + installer->version + " is available." :
                                release ? "Mod " + release->version + " is available." :
                                          "No newer installer or mod package is available on this channel.";
            };
        });
    }
    if (app.installer_release) {
        const auto& version = app.installer_release->version;
        if (app.can_update_installer) {
            muted_wrapped("Save your settings before restarting. The new installer includes the mod. "
                          "After restart, choose Update mod if your game files are older.");
            if (primary(("Update installer to " + version + " and restart").c_str())) {
                app.run("Downloading and verifying the installer…", [release = *app.installer_release]() -> Finish {
                    auto bytes = download_installer(release);
                    return [bytes = std::move(bytes), version = release.version](App&) {
                        restart_installer(bytes, version);
                    };
                });
            }
        } else {
            muted_wrapped("Use a writable copy of the installer or update through your package manager.");
            if (ImGui::Button(("View release " + version).c_str())) {
                try {
                    open_url(("https://github.com/Fenris159/EDUP-NHOE/releases/tag/v" + version).c_str());
                } catch (const std::exception& error) {
                    app.warning = true;
                    app.status_line = error.what();
                }
            }
        }
    }
    if (app.release && ImGui::Button(("Download mod ZIP " + app.release->version).c_str())) {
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

std::string seat_digest(const std::wstring& path) { return digest_file(path); }

void seat_section(App& app) {
    using namespace edtrace::seat;
    auto& p = app.seat;
    const char* models[] = {"Off", "Next Level Racing HF8 / HF8 Pro", "Razer Freyja",
        "SRS ShakeKit", "SRS U-Shake6", "ButtKicker Gamer PLUS / PRO", "Dayton / Aura / custom shakers"};
    heading("Haptic seat  ·  Experimental");
    muted_wrapped("Add a seat alongside your current controller setup. Only game events drive the seat.");
    ImGui::BeginDisabled(app.job.valid());
    ImGui::SetNextItemWidth(315 * app.scale);
    int selected_model = p.model;
    if (ImGui::BeginCombo("Seat profile", models[p.model])) {
        for (int i=0; i<IM_ARRAYSIZE(models); ++i) {
#ifndef _WIN32
            if (i == Freyja) continue;
#endif
            if (ImGui::Selectable(models[i], i == p.model)) selected_model = i;
        }
        ImGui::EndCombo();
    }
    if (p.model != selected_model) {
        p.model = selected_model;
        p.id.clear();
        p.zones.clear();
        app.seats.clear();
        app.seats_scanned = false;
    }
    bool selected = false;
    if (p.model) {
        const bool refresh = ImGui::Button("Refresh outputs");
        if ((refresh || !app.seats_scanned) && !app.job.valid()) {
            app.seats_scanned = true;
            app.run("Checking seat outputs…", [model=p.model]() -> Finish {
                auto found = Devices(model, seat_digest);
                return [found=std::move(found)](App& a) mutable {
                    a.seats = std::move(found);
                    a.status_line = a.seats.empty() ? "No compatible output found. Check your connection and refresh."
                                                     : "Select the output connected to your seat.";
                };
            });
        }
        ImGui::SameLine();
        std::string preview = p.id.empty() ? "Choose an output" : "Saved output unavailable";
        for (const auto& d : app.seats) {
            if (d.id == p.id && d.channels == static_cast<int>(p.zones.size())) {
                selected = true;
                preview = utf8(d.name);
            }
        }
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##seat-output", preview.c_str())) {
            for (const auto& d : app.seats) {
                const auto label = utf8(d.name) + "  ·  " + std::to_string(d.channels) + " ch##" + d.id;
                if (ImGui::Selectable(label.c_str(), d.id == p.id)) {
                    p.id = d.id;
                    p.zones = p.model == HF8 ? "PPPPBBBB" : p.model == Freyja ? "PPBBBB" :
                              p.model == ButtKicker || d.channels == 1 ? "AXXXXXXX" :
                              d.channels == 2 ? "PB" : d.channels == 4 ? "PPBB" : "PPPPBBBB";
                    p.zones.resize(d.channels);
                    selected = true;
                }
            }
            ImGui::EndCombo();
        }
#ifndef _WIN32
        if (p.model == HF8) muted_wrapped("Use USB in PC mode (solid LED). Your account needs access to the serial port.");
        else if (p.model == Freyja) muted_wrapped("The saved Freyja profile requires Windows and Razer Synapse.");
#else
        if (p.model == HF8) muted_wrapped("Use USB in PC mode (solid LED). Close HFS and SimHub before testing.");
        else if (p.model == Freyja) muted_wrapped("Requires Razer Synapse and the Sensa provider from SimHub 9.13.13 in Program Files. Close SimHub. Test to check the cushion.");
#endif
        else {
            muted_wrapped("Choose a dedicated shaker output. Start with the amplifier low.");
#ifndef _WIN32
            muted_wrapped("Select the multichannel profile in PipeWire or PulseAudio first. The default sink is excluded.");
#else
            if (p.model == UShake6) muted_wrapped("Configure the USB sound device for 5.1 in Windows to access all six channels.");
            if (p.model == ShakeKit) muted_wrapped("Configure four channels in Windows to access each shaker.");
#endif
        }
        ImGui::SetNextItemWidth(190 * app.scale);
        ImGui::SliderInt("Strength", &p.gain, 1, 60, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        if (p.model >= ShakeKit) {
            if (ImGui::GetContentRegionAvail().x > 600 * app.scale) ImGui::SameLine();
            ImGui::SetNextItemWidth(180 * app.scale);
            ImGui::SliderInt("Tone", &p.hz, 25, 80, "%d Hz", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::SeparatorText("Vehicle motion");
        ImGui::Checkbox("Ship motion and recoil", &p.ship);
        ImGui::SameLine();
        ImGui::Checkbox("SRV motion and recoil", &p.srv);
        ImGui::SeparatorText("On foot");
        ImGui::Checkbox("Landings on the seat pan", &p.landing);
        ImGui::SameLine();
        ImGui::Checkbox("Incoming hits on the back", &p.damage);
        muted_wrapped("Each hit picks one back zone. Footsteps, hand tools and handheld weapons stay silent.");
        if (ImGui::CollapsingHeader("Effect strength")) {
            const char* labels[] = {"Engine and boost", "Ship weapons", "Mining and equipment", "Hull and shields",
                                    "SRV suspension and thrusters", "SRV turret and missiles", "On-foot landings", "Incoming hits"};
            for (int i=0; i<8; ++i) {
                ImGui::BeginDisabled(!(i < 4 ? p.ship : i < 6 ? p.srv : i == 6 ? p.landing : p.damage));
                ImGui::SetNextItemWidth(190 * app.scale);
                ImGui::SliderInt(labels[i], &p.strength[i], 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndDisabled();
            }
        }
    }
    const bool can_save = app.details.live && app.details.has_config && app.path == utf8(app.target.game);
    ImGui::Spacing();
    ImGui::BeginDisabled(!can_save || (p.model && !selected));
    if (primary("Save seat settings")) {
        app.run("Saving seat settings…", [game=app.target.game, profile=p]() -> Finish {
            save_seat(game, profile.Encode());
            return [profile](App& a) {
                a.details.seat = profile;
                a.status_line = "Seat settings saved. They take effect the next time you start Elite.";
            };
        });
    }
    ImGui::EndDisabled();
    if (!can_save) muted_wrapped("Choose your game folder and install the mod before saving.");
    if (selected) {
        ImGui::SeparatorText("Channel assignment");
        muted_wrapped("Test each channel, then choose its location. Both accepts either on-foot effect. Off mutes the channel.");
        const char* hf[] = {"Right thigh","Left thigh","Right seat","Left seat","Right back","Left back","Right shoulder","Left shoulder"};
        const char* rz[] = {"Left leg","Right leg","Lower left","Lower right","Upper left","Upper right"};
        const char* roles[] = {"Off","Seat pan","Back","Both"};
        constexpr std::string_view codes = "XPBA";
        const int columns = ImGui::GetContentRegionAvail().x > 680 * app.scale ? 2 : 1;
        if (ImGui::BeginTable("Seat channels", columns, ImGuiTableFlags_RowBg)) {
            for (int i=0; i<static_cast<int>(p.zones.size()); ++i) {
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                ImGui::AlignTextToFramePadding();
                if (p.model == HF8 || p.model == Freyja) ImGui::TextUnformatted(p.model == HF8 ? hf[i] : rz[i]);
                else ImGui::Text("Channel %d", i+1);
                ImGui::SameLine(136 * app.scale);
                int role = static_cast<int>(codes.find(p.zones[i]));
                ImGui::SetNextItemWidth(107 * app.scale);
                if (ImGui::Combo("##location", &role, roles, 4)) p.zones[i] = codes[role];
                ImGui::SameLine();
                if (ImGui::Button("Test")) {
                    app.run("Sending a short seat pulse…", [profile=p,i]() -> Finish {
                        require_game_stopped();
                        if (!Output{}.Test(profile,i,seat_digest))
                            throw std::runtime_error("Seat output unavailable. Close competing apps, check power and refresh.");
                        return [](App& a) { a.status_line = "Test pulse sent. Check where you felt it before saving."; };
                    });
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndDisabled();
}

void controller_section(App& app) {
    heading("Controller output");
    auto refresh = [&] {
        app.controllers_scanned = true;
#ifdef _WIN32
        app.detailed_logging = detailed_device_logging();
#endif
        app.run("Detecting connected game controllers…",
                [file = app.package, hash = app.package_hash, versions = app.device_versions()]() -> Finish {
            auto found = controllers(file, hash, versions);
            return [found = std::move(found)](App& a) mutable {
                a.controllers = std::move(found);
                if (a.controllers.empty()) {
                    a.status_line = "Connect a controller with vibration support, then choose Refresh.";
                } else {
#ifdef _WIN32
                    a.status_line = "Choose Test to send a short vibration to a connected device.";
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
        return choice.name + " (" + std::to_string(count) + (count == 1 ? " motor)" : " motors)");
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

    const auto test = [&](const std::string& id) {
        app.run("Sending a short vibration pulse…",
                [file = app.package, hash = app.package_hash, id, versions = app.device_versions()]() -> Finish {
            auto result = test_controller(file, hash, id, versions);
            return [result = std::move(result)](App& a) {
                for (auto& choice : a.controllers) {
                    if (choice.id == result.id) choice.motors = result.motors;
                }
                if (const auto* model = edtrace::FlightStickForId(result.id)) {
                    if (model == &edtrace::kWinwingAll)
                        a.status_line = "Tested matching WINWING devices in sequence. Check each grip.";
                    else if (model->neo())
                        a.status_line = "Requested one NEO pulse. Confirm you felt it in the grip before saving.";
                    else if (model->single())
                        a.status_line = "Sent one pulse. Check for vibration in the grip.";
                    else
                        a.status_line = model->winwing() ? "Check for two pulses, left throttle first, then right."
                            : "Sent two pulses. Check whether you felt the base first, then the grip.";
                } else
                    a.status_line = "Test pulse sent. Check which controller vibrated.";
            };
        });
    };
    bool available = selected != app.controllers.end();
    ImGui::BeginDisabled(app.job.valid());
#ifdef _WIN32
    if (ImGui::RadioButton("One device", !app.multi)) app.multi = false;
    if (ImGui::GetContentRegionAvail().x >= 390 * app.scale) ImGui::SameLine();
    if (ImGui::RadioButton("Multiple devices (experimental)", app.multi)) {
        app.multi = true;
        if (!app.routes.count) app.routes.Add(app.controller_id);
    }
    const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetContentRegionAvail().x >= 510 * app.scale) ImGui::SameLine(right - 80 * app.scale);
    if (ImGui::Button("Refresh")) refresh();
    if (ImGui::Checkbox("Detailed device logging (24 hours)", &app.detailed_logging)) {
        if (!set_detailed_device_logging(app.detailed_logging)) {
            app.detailed_logging = detailed_device_logging();
            app.status_line = "Could not change device logging. Check access to the temporary folder.";
        } else if (app.detailed_logging) {
            refresh();
        }
    }
    if (ImGui::GetContentRegionAvail().x > 500 * app.scale) ImGui::SameLine(0, 24 * app.scale);
    if (ImGui::TextLink("Open device logs")) {
        const auto logs = find_diagnostics(app.target);
        if (logs.empty()) app.status_line = "Refresh the controller list to create device logs.";
        else path_action(app, logs);
    }
    if (app.detailed_logging)
        muted_wrapped("Records controller capabilities on refresh and at game launch. Share installer-devices.log for detection issues.");
    if (app.multi) {
        auto& routes = app.routes;
        if (ImGui::Button("Select all compatible")) {
            for (const auto& c : app.controllers)
                if (edtrace::FlightStickForId(c.id)) routes.Add(c.id);
            for (const auto& c : app.controllers) routes.Add(c.id);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) routes = {};
        if (ImGui::GetContentRegionAvail().x >= 550 * app.scale) ImGui::SameLine(right - 214 * app.scale);
        if (ImGui::RadioButton("By activity", !app.effects)) app.effects = false;
        ImGui::SameLine();
        if (ImGui::RadioButton("By effect", app.effects)) app.effects = true;
        const char* labels[] = {"Ship", "SRV", "On foot", "Native", "Movement", "Weapons", "Impacts", "Other"};
        const int first = app.effects ? 3 : 0;
        const int end = app.effects ? 8 : 3;
        const bool wide = ImGui::GetContentRegionAvail().x >= (app.effects ? 875 : 690) * app.scale;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8 * app.scale, 5 * app.scale));
        const bool table = wide && ImGui::BeginTable("Device mix", end - first + 2, ImGuiTableFlags_RowBg);
        if (table) {
            ImGui::TableSetupColumn("Device", ImGuiTableColumnFlags_WidthStretch, 3.2f);
            for (int k = first; k < end; ++k) ImGui::TableSetupColumn(labels[k], ImGuiTableColumnFlags_WidthStretch, 1);
            ImGui::TableSetupColumn("Output", ImGuiTableColumnFlags_WidthFixed, 66 * app.scale);
            ImGui::TableHeadersRow();
        }
        const auto device = [&](std::string id, const std::string& name, bool online) {
            ImGui::PushID(id.c_str());
            if (table) ImGui::TableNextColumn();
            else ImGui::Separator();
            int index = routes.Find(id);
            bool selected = index >= 0;
            if (ImGui::Checkbox("##use", &selected)) {
                if (!selected) {
                    std::move(routes.rows + index + 1, routes.rows + routes.count, routes.rows + index);
                    --routes.count;
                    index = -1;
                } else if (routes.Add(id)) index = routes.Find(id);
                else {
                    app.warning = true;
                    app.status_line = "Check for a duplicate output, a second FFB device on the same API, or the 16-device limit.";
                }
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            wrapped(name);
            if (const auto* model = edtrace::FlightStickForId(id); model && online) {
                if (model->winwing()) muted_wrapped("Disable SimAppPro vibration before use.");
                if (model->pxn()) muted_wrapped("Turn on the vibration switch if fitted.");
            }
            for (int k = first; k < end; ++k) {
                if (table) ImGui::TableNextColumn();
                if (index < 0) continue;
                ImGui::PushID(k);
                ImGui::SetNextItemWidth(table ? -1 : ImGui::GetContentRegionAvail().x * 0.58f);
                ImGui::SliderInt(table ? "##level" : labels[k], &routes.rows[index].gain[k], 0, 100,
                                 "%d%%", ImGuiSliderFlags_AlwaysClamp);
                ImGui::PopID();
            }
            if (table) ImGui::TableNextColumn();
            if (online && ImGui::Button("Test")) test(id);
            ImGui::PopID();
        };
        for (const auto& c : app.controllers)
            if (c.id != edtrace::kWinwingAll.id)
                device(c.id, c.motors & edtrace::kControllerMotorFfb ? label(c) : c.name, true);
        for (unsigned i = 0; i < routes.count;) {
            const std::string id(routes.rows[i].id);
            if (std::none_of(app.controllers.begin(), app.controllers.end(), [&](const auto& c) { return c.id == id; })) {
                const auto* model = edtrace::FlightStickForId(id);
                device(id, "Offline - " + (model ? std::string(model->name) : id.substr(0, 8) + "..." + id.substr(id.size()-6)), false);
                if (routes.Find(id) < 0) continue;
            }
            ++i;
        }
        if (table) ImGui::EndTable();
        ImGui::PopStyleVar();
        if (!routes.count) muted_wrapped("Select devices to set their vibration levels.");
        if (!app.effects) {
            ImGui::BeginDisabled(!routes.count);
            if (ImGui::Button("Flight / walking")) {
                for (unsigned i = 0; i < routes.count; ++i) {
                    auto& row = routes.rows[i];
                    const bool pad = edtrace::IsGameInputRumbleId(row.id);
                    row.gain[0] = pad ? 0 : 100;
                    row.gain[1] = row.gain[2] = pad ? 100 : 0;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("All activities"))
                for (unsigned i = 0; i < routes.count; ++i) std::fill_n(routes.rows[i].gain, 3, 100);
            ImGui::EndDisabled();
            muted_wrapped("Flight / walking waits for Elite to report your activity. Pads handle SRV and on-foot play.");
        } else {
            muted_wrapped("Native adjusts Elite’s combined vibration. The other levels adjust effects added by the mod.");
        }
        muted_wrapped("Selected devices play together. Set a level to 0% to mute it.");
        ImGui::Separator();
    }
#endif
    if (!app.multi) {
        muted_wrapped("Choose Automatic for your primary gamepad or select a specific device.");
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
        available = find_choice() != app.controllers.end();
#ifdef _WIN32
        const bool has_rumble = std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) {
            return edtrace::IsGameInputRumbleId(c.id) && (c.motors & 3u) != 0;
        });
        const bool can_test = available || (app.controller_id == "auto" && has_rumble);
#else
        const bool can_test = available || (app.controller_id == "auto" && app.controllers.size() == 1);
#endif
#ifdef _WIN32
        if (const auto* model = edtrace::FlightStickForId(app.controller_id)) {
            if (model->winwing()) muted_wrapped("Disable SimAppPro vibration before testing or playing.");
            if (model->pxn()) muted_wrapped("Turn on the stick's vibration switch if fitted.");
        }
#endif
#ifndef _WIN32
        if (ImGui::Button("Refresh")) refresh();
        ImGui::SameLine();
#endif
        ImGui::BeginDisabled(!can_test);
        if (ImGui::Button("Test vibration")) test(app.controller_id);
        ImGui::EndDisabled();
        if (ImGui::GetContentRegionAvail().x >= 415 * app.scale) ImGui::SameLine();
    }
    const bool viper = app.multi ? app.routes.Find(edtrace::kViperThrottleId) >= 0 :
        app.controller_id == edtrace::kViperThrottleId || (app.controller_id == edtrace::kWinwingAll.id &&
        std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) { return c.id == edtrace::kViperThrottleId; }));
    const std::string minimum = viper ? "0.18.1" : "0.18.0";
    const bool needs_upgrade = (app.multi || edtrace::FlightStickForId(app.controller_id)) &&
        (!app.details.status.receipt || parse_version(app.details.status.version) < parse_version(minimum));
    ImGui::BeginDisabled(!app.details.live || app.path != utf8(app.target.game) ||
                         (app.multi ? !app.routes.count : app.controller_id != "auto" && !available));
    if (primary("Save selection")) {
        const auto selection = app.multi ? app.routes.Encode() : app.controller_id;
        if (!app.details.controller || needs_upgrade) {
            app.pending_controller = selection;
            app.pending_viper_group = viper && selection == edtrace::kWinwingAll.id;
            app.warning = false;
            app.status_line = needs_upgrade ? "Selection queued. Install version " + minimum + " or newer to apply it."
                                            : "Selection will be written to nhoe.ini when you install.";
        } else {
            app.run("Saving controller selection…", [target = app.target, id = selection]() -> Finish {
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
    if (ImGui::GetContentRegionAvail().x > 740 * app.scale) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
    }
    if (!app.details.live || app.path != utf8(app.target.game)) muted_wrapped("Confirm the game folder in Installation to save your selection.");
    else if (needs_upgrade) muted_wrapped("Save now to apply this selection when you install version " + minimum + " or newer.");
    else if (!app.details.controller) muted_wrapped("This selection applies when you install the mod.");
    else muted_wrapped("Changes take effect the next time you launch Elite.");
#ifdef _WIN32
    if (app.multi) muted_wrapped("This replaces the force feedback mirror. Use one force feedback device per API.");
    else muted_wrapped("Force feedback defaults to a 30% limit. Adjust it in nhoe.ini.");
    if (!app.multi) {
        ImGui::Spacing();
        heading("Setup guides");
    }
    guide_link(app, "Turtle Beach VelocityOne setup", "TURTLE-BEACH.md");
    if (ImGui::GetContentRegionAvail().x > 520 * app.scale) ImGui::SameLine(0, 24 * app.scale);
    guide_link(app, "Thrustmaster flight stick setup", "THRUSTMASTER.md");
#else
    muted_wrapped("Automatic follows XInput slot 0. Save a physical controller to drive it directly through "
                  "SDL2 alongside Steam Input.");
    ImGui::Spacing();
    controller_guide_link(app);
    if (ImGui::TextLink("Open device logs")) {
        const auto logs = cache_directory();
        if (plain_file(logs / "installer-devices.log")) path_action(app, logs);
        else app.status_line = "Refresh the controller list to create device logs.";
    }
#endif
}

void run_install(App& app, bool repair) {
    InstallOptions options{};
    options.chain_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Chain;
    options.replace_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Replace;
    options.reset_config = app.reset;
    options.repair = repair;
    options.controller_device = app.pending_controller;
    options.viper_group = app.pending_controller && app.pending_viper_group;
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
    muted_wrapped("The companion starts automatically when you launch Elite with a headset.");
    ImGui::Spacing();
    ImGui::Separator();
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
    muted_wrapped("Enable this for VR controller vibration through OpenXR tools such as OpenComposite. "
                  "Leave it off for gamepads, SteamVR and native Meta or Oculus VR.");
    muted_wrapped("Registration adds an OpenXR layer for your account. It keeps your runtime and bindings intact.");
    if (!app.details.status.receipt) muted_wrapped("Your choice takes effect when you install the mod.");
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
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(19 * app.scale, 10 * app.scale));
    if (primary(install_label)) {
        run_install(app, false);
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    if (status.receipt) {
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
        ImGui::Spacing();
        if (ImGui::TextLink("Open game folder")) {
            path_action(app, app.target.game);
        }
        if (app.details.has_config) {
            ImGui::SameLine();
            if (ImGui::TextLink("Open nhoe.ini")) {
                path_action(app, app.target.game / "nhoe.ini");
            }
        }
        if (!app.details.diagnostics.empty()) {
            if (ImGui::TextLink("Open diagnostics")) {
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
        ImGui::AlignTextToFramePadding();
    }
    ImGui::BeginDisabled(app.job.valid());
    game_section(app);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    package_section(app);
    ImGui::EndDisabled();
    if (columns) {
        ImGui::TableNextColumn();
    } else {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
    }
    heading(app.details.status.receipt ? "Manage installation" : "Installation summary");
    const bool folder_ready = app.details.live && app.path == utf8(app.target.game);
    const auto summary = [](const char* label, const char* value, bool ready) {
        ImGui::TextDisabled("%s", label);
        ImGui::SameLine(0, 112 * instance().scale - ImGui::GetItemRectSize().x);
        ImGui::PushStyleColor(ImGuiCol_Text, ready ? blue : amber);
        wrapped(value);
        ImGui::PopStyleColor();
    };
    summary("Game", folder_ready ? "Live" : "Select a folder", folder_ready);
    summary("Package", app.package_version.empty() ? "Select a ZIP" : app.package_version.c_str(), !app.package_version.empty());
    const std::string_view output = app.pending_controller ? *app.pending_controller :
                                    app.details.controller ? std::string_view(*app.details.controller) : "auto";
    summary("Controller", output == "auto" ? "Automatic" :
            output.find('|') != std::string::npos ? "Multiple devices" : "Selected device", true);
    summary("OpenXR", app.openxr ? "Enabled" : "Off", true);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::BeginDisabled(app.job.valid() || (!app.target.game.empty() && app.path != utf8(app.target.game)));
    actions(app);
    ImGui::EndDisabled();
    if (!app.details.status.receipt) {
        ImGui::Spacing();
        muted_wrapped("Use Controller to choose where you feel vibration. For VR, review Launch setup before installing.");
    }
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
    app.section = installer_font(22 * scale, font_data::bold, sizeof(font_data::bold));
    app.body = installer_font(18 * scale, font_data::regular, sizeof(font_data::regular));
    app.title = installer_font(32 * scale, font_data::bold, sizeof(font_data::bold));
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = ImVec2(24, 20);
    style.FramePadding = ImVec2(13, 7);
    style.ItemSpacing = ImVec2(10, 10);
    style.CellPadding = ImVec2(16, 6);
    style.TabBarOverlineSize = 3;
    style.TabRounding = 3;
    style.GrabMinSize = 11;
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
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.21f, 0.49f, 0.61f, 1);
    style.Colors[ImGuiCol_SliderGrabActive] = amber;
    style.Colors[ImGuiCol_TableHeaderBg] = background;
    style.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.5f, 0.8f, 1, 0.045f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.15f, 0.224f, 0.294f, 1);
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
    style.Colors[ImGuiCol_TabSelectedOverline] = amber;
    style.Colors[ImGuiCol_TabDimmed] = background;
    style.Colors[ImGuiCol_TabDimmedSelected] = surface;
    style.Colors[ImGuiCol_TabDimmedSelectedOverline] = amber;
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
    ImGui::PushFont(app.body);
    const auto origin = ImGui::GetCursorScreenPos();
    constexpr int pulse[] = {4, 12, 22, 10, 32, 19, 8, 15, 5};
    for (int i = 0; i < 9; ++i) {
        const float x = origin.x + (2 + i * 5) * app.scale;
        ImGui::GetWindowDrawList()->AddLine({x, origin.y + (16 - pulse[i] * 0.5f) * app.scale},
            {x, origin.y + (16 + pulse[i] * 0.5f) * app.scale},
            ImGui::GetColorU32(i == 4 ? amber : blue), 3 * app.scale);
    }
    ImGui::Dummy({46 * app.scale, 32 * app.scale});
    ImGui::SameLine();
    ImGui::PushFont(app.title);
    ImGui::TextUnformatted("EDUP-NHOE");
    ImGui::PopFont();
    if (ImGui::GetContentRegionAvail().x > 530 * app.scale) {
        ImGui::SameLine(0, 18 * app.scale);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 9 * app.scale);
    }
    ImGui::TextDisabled("Haptics installer " NHOE_INSTALLER_VERSION " for Elite Dangerous");
    ImGui::Spacing();
    const auto line_height = ImGui::GetTextLineHeight();
    const auto status_height = std::clamp(ImGui::CalcTextSize(app.status_line.c_str(), nullptr, false,
        ImGui::GetContentRegionAvail().x).y, line_height, 3 * line_height);
    const ImVec2 tab_body(0, -status_height - 2 * ImGui::GetStyle().ItemSpacing.y - 2);
    if (ImGui::BeginTabBar("Installer sections", ImGuiTabBarFlags_DrawSelectedOverline)) {
        if (ImGui::BeginTabItem("Installation")) {
            if (ImGui::BeginChild("Installation controls", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                installation_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Controller")) {
            if (ImGui::BeginChild("Controller controls", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                controller_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Haptic seats")) {
            if (ImGui::BeginChild("Seat controls", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                seat_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Launch setup")) {
            if (ImGui::BeginChild("Launch controls", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                ImGui::BeginDisabled(app.job.valid() || (!app.target.game.empty() && app.path != utf8(app.target.game)));
                launch_section(app);
                ImGui::EndDisabled();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Guides")) {
            if (ImGui::BeginChild("Guide links", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                guides_section(app);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, background);
    if (ImGui::BeginChild("Installer status", ImVec2(0, 0))) {
        ImGui::PushStyleColor(ImGuiCol_Text, app.warning ? amber : blue);
        wrapped(app.status_line);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    dialogs(app);
    ImGui::PopFont();
    ImGui::End();
}

} // namespace nhoe
