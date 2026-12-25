#include "ui.hpp"
#include "controller.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/proxy_chain.hpp"
#include "installer_fonts.hpp"
#include "tuning_defaults.hpp"
#include "edtrace/ffb_mapping.hpp"
#include <cmath>
#include <sstream>
#include <fstream>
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
#include <tuple>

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
    bool vr_haptics = true;
    std::optional<std::string> controller;
    std::vector<edtrace::seat::Profile> outputs;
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
    if (details.has_config) {
        std::vector<TuningSetting> vr{{"VR","EnableHaptics",{}}};
        read_tuning(candidate.game,vr);
        details.vr_haptics = vr.front().value != "0";
    }
    details.diagnostics = find_diagnostics(candidate);
    details.openxr = openxr_registered(candidate.game);
    details.controller = saved_controller(candidate.game);
    details.outputs = edtrace::seat::ParseOutputs(saved_seat(candidate.game));
    return details;
}

enum class Tune { Game, Hardware, Pad, Seat, Route, VR };

struct Dial {
    std::string section, key, label;
    int factory, low = 0, high = 100, saved = 0, value = 0;
    std::string group;
    int seat_zones = 3;
    int missing_default = 0;
};

struct MotorEdit {
    edtrace::MotorLevels saved, values;
    int count = 0;
};

struct Tuning {
    edtrace::MotorMixes motor_mix{}, saved_mix{};
    unsigned motor_mask=1;
    bool expanded=true, reset_trims=false;
    edtrace::seat::Profile profile;
    bool online=false;
    std::map<std::string, MotorEdit> motors;
    std::string id;
    int activity = 0, motor = 0, highlight = 0;
    bool all = false;
    Tune mode{};
    bool open = false, keys = false, subpopup_open = false;
    int route = -1, bank = 0, preview = 0;
    std::string title, group, search;
    std::vector<Dial> fields;
};

struct App {
    Tuning tuning;
    float scale = 1.0f;
    ImFont* title = nullptr;
    ImFont* body = nullptr;
    ImFont* section = nullptr;
    std::atomic<int> identifying{0};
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
    std::future<Finish> update_check;
    std::string check_error;
    bool can_update_installer = false, show_update = false;
    SystemPackage system = SystemPackage::Unmanaged;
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
    bool xbox_blocked = false;
    std::vector<edtrace::ControllerChoice> controllers;
    std::map<std::string,std::string> controller_names;
    std::optional<std::string> pending_controller;
    std::optional<std::string> pending_seat;
    bool pending_viper_group = false;
    std::string controller_id = "auto";
    bool controllers_scanned = false;
    std::string steam_slots;
    std::vector<edtrace::seat::Profile> outputs;
    size_t output=0;

    std::map<std::string,std::string> output_names;
    edtrace::seat::Profile empty_output;
    edtrace::seat::Profile& current_output() { return output<outputs.size() ? outputs[output] : empty_output; }
    std::vector<edtrace::seat::Device> seats;
    bool seats_scanned = false;
    bool detailed_logging = detailed_device_logging();
    edtrace::FeedbackRoutes routes{};
    bool multi = false;

    std::string device_versions() const {
        return nhoe::device_versions(details.status, !target.game.empty(), package_version);
    }

    template<class Work>
    void run(std::string message, Work work) {
        warning = false;
        waiting=0;
        status_line = std::move(message);
        job = std::async(std::launch::async, std::move(work));
    }

    bool newer_mod() const {
        if (!release) return false;
        try {
            const auto latest = parse_version(release->version);
            return (package_version.empty() || parse_version(package_version) < latest) &&
                   (!details.status.receipt || parse_version(details.status.version) < latest);
        } catch (const std::exception&) { return false; }
    }

    void check_releases() {
        release.reset();
        installer_release.reset();
        check_error.clear();
        update_check = std::async(std::launch::async, [include = previews]() -> Finish {
            std::optional<Release> installer;
            auto mod = check_updates("0.0.0", include, &installer);
            const auto system = installer ? system_package() : SystemPackage::Unmanaged;
            bool supported = system != SystemPackage::Unmanaged || (installer && portable_installer());
#ifndef _WIN32
            if (system == SystemPackage::Arch) supported = arch_installer_owned();
#endif
            return [mod,installer,system,supported](App& a) {
                a.release = mod;
                a.installer_release = installer;
                a.can_update_installer = supported;
                a.system = system;
            };
        });
    }

    edtrace::seat::LiveLevels levels{};
    double read_at=0,updated=0,deadline=0;
    std::uint32_t waiting=0,serial=0;
    void saved(std::uint32_t tag) {
        if (levels.serial) {
            waiting=tag;
            deadline=ImGui::GetTime()+3;
            status_line="Saved. Waiting for Elite to reload tuning…";
        }
    }
    void poll() {
        const auto now=ImGui::GetTime();
        if (!details.live || path!=utf8(target.game)) {
            levels={};
            serial=waiting=0;
        } else if (now>=read_at) {
            read_at=now+.1;
            edtrace::seat::LiveLevels next{};
            const auto file=target.game/"nhoe.live";
#ifdef _WIN32
            const bool ok=read_live(file,&next,sizeof(next));
#else
            std::error_code ec;
            const bool ok=fs::is_regular_file(fs::symlink_status(file,ec)) && fs::file_size(file,ec)==sizeof(next) && std::ifstream(file,std::ios::binary).read(reinterpret_cast<char*>(&next),sizeof(next));
#endif
            if (ok && next.Valid() && next.serial!=serial) {
                serial=next.serial;
                levels=next;
                updated=now;
                if (waiting && waiting==levels.config) {
                    waiting=0;
                    status_line="Elite loaded the saved tuning.";
                }
            } else if (now-updated>1) levels={};
            if (waiting && now>=deadline) { waiting=0; status_line="Saved. No live confirmation from Elite."; }
        }
        if (update_check.valid() && update_check.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { update_check.get()(*this); }
            catch (const std::exception& error) { check_error = error.what(); }
        }
        if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        try {
            identifying = 0;
            auto finish = job.get();
            finish(*this);
        } catch (const std::exception& error) {
            warning = true;
            status_line = error.what();
        }
    }

    void finish_selection(Candidate selection, GameDetails readback) {
        if (target.game != selection.game || target.prefix != selection.prefix) {
            steam_slots.clear();
            levels={};
            serial=waiting=0;
            controllers_scanned = false;
        }
        target = std::move(selection);
        details = std::move(readback);
        pending_controller.reset();
        pending_seat.reset();
        controller_id = details.controller.value_or("auto");
        for (auto& p : details.outputs) {
            if (!p.ship) p.activity[0]=0;
            if (!p.srv) p.activity[1]=0;
            if (p.layout.empty() && (p.model==edtrace::seat::ButtKicker || p.model==edtrace::seat::Custom) &&
                !p.zones.empty() && p.zones.front()=='A' && p.zones.find_first_not_of('X',1)==std::string::npos)
                p.zones.front()='P';
        }
        outputs = details.outputs;
        output = 0;
        seats.clear();
        seats_scanned = false;
        multi = routes.Parse(controller_id);
        if (multi) controller_id = "auto";
        else routes = {};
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
    }

    // Rereads the same game after an action elsewhere and keeps unsaved device and output edits.
    void refresh_details(GameDetails readback) {
        using edtrace::seat::EncodeOutputs;
        const bool device_edits = pending_controller ||
            (multi ? routes.Encode() : controller_id) != details.controller.value_or("auto");
        const bool output_edits = pending_seat || EncodeOutputs(outputs) != EncodeOutputs(details.outputs);
        auto kept = std::tuple(controller_id, multi, routes, pending_controller);
        auto kept_outputs = std::tuple(outputs, output, pending_seat);
        finish_selection(target, std::move(readback));
        if (device_edits) std::tie(controller_id, multi, routes, pending_controller) = std::move(kept);
        if (output_edits) std::tie(outputs, output, pending_seat) = std::move(kept_outputs);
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
            const bool blocked = xbox_access_blocked();
            return [installed = std::move(installed), bundled = std::move(bundled),
                    bundled_hash = std::move(bundled_hash), discovery_error = std::move(discovery_error),
                    saved = std::move(saved), notice, blocked, first](App& app) mutable {
                app.candidates = std::move(installed);
                app.bundled_version = std::move(bundled);
                app.bundled_hash = std::move(bundled_hash);
                if (app.package.empty()) {
                    app.package_version = app.bundled_version;
                    app.package_hash = app.bundled_hash;
                }
                app.hid = notice;
                app.xbox_blocked = blocked;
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

float combo_width(const char* text) {
    return ImGui::CalcTextSize(text, nullptr, true).x + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x;
}

bool begin_combo(const char* label, const char* preview) {
    const float caption = ImGui::CalcTextSize(label, nullptr, true).x;
    if (combo_width(preview) + (caption ? caption + ImGui::GetStyle().ItemInnerSpacing.x : 0) > ImGui::GetContentRegionAvail().x) {
        wrapped(preview);
        preview = "Change selection";
    }
    return ImGui::BeginCombo(label, preview, ImGuiComboFlags_WidthFitPreview);
}

bool combo_option(const std::string& label, bool selected) {
    const auto& style = ImGui::GetStyle();
    const float width = ImGui::GetMainViewport()->WorkSize.x - 2 * (style.WindowPadding.x + style.DisplayWindowPadding.x) - style.ScrollbarSize;
    if (width <= 0 || ImGui::CalcTextSize(label.c_str(), nullptr, true).x <= width)
        return ImGui::Selectable(label.c_str(), selected);
    auto* font = ImGui::GetFont();
    const char* start = label.c_str();
    const char* end = start + std::min(label.size(), label.find("##"));
    std::string lines;
    while (start < end) {
        const auto* next = font->CalcWordWrapPositionA(ImGui::GetFontSize() / font->FontSize, start, end, width);
        if (next <= start) {
            next = start + 1;
            while (next < end && (static_cast<unsigned char>(*next) & 0xC0) == 0x80) ++next;
        }
        if (!lines.empty()) lines += '\n';
        lines.append(start, next);
        start = next;
    }
    return ImGui::Selectable((lines + end).c_str(), selected);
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

std::string readable(const std::string& key) {
    static const std::map<std::string, std::string> labels{
        {"MissilesTorpedoesMines","Missiles, torpedoes and mines"}, {"Native", "Native vibration"}, {"Native.Categories", "Native effects"},
        {"ShipCombat.DefensesAndUtilities", "Ship · Defences and utilities"},
        {"ShipCombat.Weapons", "Ship · Weapons"}, {"ShipEnginesAndModules", "Engines, boost and modules"},
        {"FsdAndSupercruise", "FSD and supercruise"}, {"ShipImpacts", "Hull impacts and collisions"},
        {"SCO", "Supercruise overcharge"}, {"Space", "Space and exploration"},
        {"FsdSupercharge", "FSD supercharge"}, {"FlightDynamics", "Acceleration and engine shake"}, {"TriggerHandedness", "Trigger layout"},
        {"MuteMenuCameras", "Mute preview cameras"}, {"SustainTaper", "Soften sustained vibration"},
        {"Strength", "Overall strength"}, {"LowFrequencyHz", "Low frequency"}, {"HighFrequencyHz", "High frequency"},
        {"ForceFeedback", "Force feedback · All bases"}, {"MozaAB6", "MOZA AB6"},
        {"MozaAB9", "MOZA AB9"}, {"VPforceRhino", "VPforce Rhino"}, {"Srv", "SRV"},
        {"WinCtrlCyberTaurus", "WINCTRL Cyber Taurus"}, {"BrunnerFFB", "BRUNNER FFB"},
        {"FFBeastJoystick", "FFBeast Joystick"},
        {"EcmAndNeutraliser", "ECM and neutraliser"}, {"EBreach", "E-Breach"}};
    for (const auto& model : edtrace::kFlightStickModels)
        if (key == model.section) return model.name;
    if (auto it = labels.find(key); it != labels.end()) return it->second;
    std::string text;
    for (size_t i = 0; i < key.size(); ++i) {
        if (key[i] == '.') { text += " · "; continue; }
        if (key.compare(i, 3, "Srv") == 0) {
            if (!text.empty() && text.back() != ' ') text += ' ';
            text += "SRV";
            if (i + 3 < key.size() && key[i + 3] != '.') text += ' ';
            i += 2;
            continue;
        }
        if (key.compare(i, 2, "Ms") == 0) break;
        char c = key[i];
        if (i && key[i-1] >= 'a' && key[i-1] <= 'z' && c >= 'A' && c <= 'Z') {
            if (!text.empty() && text.back() != ' ') text += ' ';
            if (i+1 < key.size() && key[i+1] >= 'a') c += 'a'-'A';
        }
        text += c;
    }
    return text;
}

constexpr const char* hands[] = {"auto", "right", "left"};

int dial_value(const std::string& text, int fallback, int high = 100) {
    if (high == 1) {
        if (text == "1" || text == "on" || text == "true" || text == "yes") return 1;
        if (text == "0" || text == "off" || text == "false" || text == "no") return 0;
        return fallback;
    }
    if (high == 2) {
        if (text == "auto" || text == "0") return 0;
        if (text == "right" || text == "default" || text == "1") return 1;
        if (text == "left" || text == "swapped" || text == "2") return 2;
        return fallback;
    }
    int value = 0;
    auto parsed = std::from_chars(text.data(), text.data()+text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data()+text.size() ? value : fallback;
}

constexpr const char* activities[]{"Ship","SRV","On foot"};
constexpr const char* jet_zones[]{"Left seat pair","Right seat pair","Left lower back","Right lower back","Left mid back","Right mid back"};

std::string motor_key(int activity, int motor) {
    constexpr const char* prefixes[]{"ShipMotor","SrvMotor","OnFootMotor"};
    return prefixes[activity]+std::to_string(motor+1);
}

std::string srs_preview(int model) {
    using namespace edtrace::seat;
    if (model != ShakeKit && model != UShake6) return {};
    return SrsLocations(model,model == ShakeKit ? "LRBD" : "LRCWBD");
}

std::string_view output_layout(const App& app, const edtrace::seat::Profile& p) {
    if (p.layout.empty() && !p.id.empty())
        for (const auto& d:app.seats) if (p.Matches(d)) return d.layout;
    return p.layout;
}

std::string srs_positions(const edtrace::seat::Profile& p, std::string_view layout) {
    using namespace edtrace::seat;
    if (p.model!=ShakeKit && p.model!=UShake6) return {};
    if (p.zones.empty()) return srs_preview(p.model);
    auto positions=SrsLocations(p.model,layout);
    if (positions.size()!=p.zones.size() || positions.find_first_not_of('0')==positions.npos) return {};
    for (size_t i=0;i<positions.size();++i) {
        if (p.zones[i]=='X') continue;
        if (p.zones[i]!="XPBAPPBBPP"[positions[i]-'0'] ||
            (!p.locations.empty() && p.locations[i]!=positions[i])) return {};
    }
    return positions;
}

void remap_srs_levels(edtrace::seat::Profile& p, const std::string& from, const std::string& to) {
    const auto mixes=p.mix;
    p.mix={};
    const auto channels=p.channels;
    p.channels={};
    for (size_t i=0;i<to.size();++i) {
        const auto index=from.find(to[i]);
        if (to[i]!='0' && index!=from.npos) p.channels[i]=channels[index];
    }
    for (int a=0;a<3;++a) {
        auto& levels=p.motors.activity[a];
        const auto saved=levels;
        levels=edtrace::MotorLevels::full;
        for (size_t i=0;i<to.size();++i) {
            const auto index=from.find(to[i]);
            if (to[i]!='0' && index!=from.npos) { levels[i]=saved[index]; p.mix[a][i]=mixes[a][index]; }
        }
    }
}

bool reorder_channels(edtrace::seat::Profile& p, const edtrace::seat::Device& d) {
    if (p.id!=d.id || p.layout.empty() || p.layout.size()!=d.layout.size() ||
        d.layout.find('Z')!=d.layout.npos) return false;
    const auto saved=p;
    for (size_t i=0;i<d.layout.size();++i) {
        const auto src=saved.layout.find(d.layout[i]);
        if (src==saved.layout.npos || d.layout.find(d.layout[i])!=i) {
            p=saved;
            return false;
        }
        p.zones[i]=saved.zones[src];
        if (!p.locations.empty()) p.locations[i]=saved.locations[src];
        p.events[i]=saved.events[src];
        p.channels[i]=saved.channels[src];
        for (int a=0;a<3;++a) {
            p.motors.activity[a][i]=saved.motors.activity[a][src];
            p.mix[a][i]=saved.mix[a][src];
        }
    }
    p.layout=d.layout;
    return true;
}

std::string seat_zones(const edtrace::seat::Profile& p) {
    using namespace edtrace::seat;
    if (p.layout.empty() && (p.model == ButtKicker || p.model == Custom) && !p.zones.empty() && p.zones.front() == 'A' &&
        p.zones.find_first_not_of('X',1) == std::string::npos) {
        std::string normalized = p.zones;
        normalized.front() = 'P';
        return normalized;
    }
    if (!p.zones.empty()) return p.zones;
    if (p.model == HF8) return "PPPPBBBB";
    if (p.model == Freyja || p.model == JetPad) return "PPBBBB";
    if (p.model == ShakeKit) return "PPBB";
    if (p.model == UShake6) return "PPBPBB";
    return "P";
}

int seat_mask(const edtrace::seat::Profile& p) {
    int mask = 0;
    for (char zone : seat_zones(p))
        mask |= zone=='P' ? 1 : zone=='B' ? 2 : zone=='A' ? 3 : 0;
    return mask;
}

auto seat_groups(std::string_view zones, int activity, size_t motor) {
    using namespace edtrace;
    auto groups=MotorMix{}.groups;
    if (activity==2 || motor>=zones.size() || zones.find('P')==zones.npos || zones.find('B')==zones.npos)
        return groups;
    if (zones[motor]=='P') groups[EffectGroup(fx::Weapons)]=65;
    if (zones[motor]=='B') {
        groups[EffectGroup(fx::Engines)]=activity==0 ? 75 : 60;
        groups[EffectGroup(fx::Equipment)]=65;
    }
    return groups;
}

void update_seat_groups(edtrace::seat::Profile& p, std::string_view previous={}) {
    const auto zones=seat_zones(p);
    for (int a=0;a<2;++a) for (size_t m=0;m<zones.size();++m) {
        auto& groups=p.mix[a][m].groups;
        if (groups==seat_groups(previous,a,m)) groups=seat_groups(zones,a,m);
    }
}

// A pad joins the device mix at the levels it uses on its own.
bool add_route(App& app, edtrace::FeedbackRoutes& routes, const std::string& id) {
    if (!routes.Add(id)) return false;
    if (!app.details.has_config || edtrace::FlightStickForId(id) || edtrace::IsFfbControllerId(id)) return true;
    const auto load=[&](const std::string& section) {
        std::vector<TuningSetting> saved{{section,"Strength",{}},{section,"MainMotors",{}},{section,"TriggerMotors",{}}};
        for (int a=0;a<3;++a) for (int m=0;m<4;++m) saved.push_back({section,motor_key(a,m),{}});
        try { read_tuning(app.target.game,saved); }
        catch (const std::exception& e) { app.warning=true; app.status_line=e.what(); return false; }
        if (std::all_of(saved.begin(),saved.end(),[](const auto& field) { return field.value.empty(); })) return false;
        const auto level=[&](size_t i) { return std::clamp(dial_value(saved[i].value,100),0,100); };
        auto& row=routes.rows[routes.count-1];
        row.master=level(0);
        row.owns_levels=true;
        for (int a=0;a<3;++a) for (int m=0;m<4;++m)
            row.motors[a][m].level=(level(m<2 ? 1 : 2)*level(3+a*4+m)+50)/100;
        return true;
    };
    if (!load("Gamepad."+id) && app.details.controller.value_or("auto")=="auto") load("Gamepad.auto");
    return true;
}

void open_tuning(App& app, Tune mode, std::string title, std::string id = {}, int route = -1) {
    auto& t = app.tuning;
    bool owns_levels = false;
    t = {};
    t.mode = mode;
    t.title = std::move(title);
    t.route = route;
    t.id = id;
    auto& fields = t.fields;
    if (mode == Tune::Seat) {
        const auto& p = app.current_output();
        t.profile=p;
        t.motor_mix=t.saved_mix=p.mix;
        auto& edit=t.motors["Seat"];
        edit.count=static_cast<int>(seat_zones(p).size());
        for (int a=0;a<3;++a) for (int m=0;m<8;++m) {
            const int gain=(!a && !p.ship) || (a==1 && !p.srv) ? 0 : p.activity[a];
            edit.saved.activity[a][m]=(p.motors.activity[a][m]*gain+50)/100;
        }
        edit.values=edit.saved;
    } else if (mode == Tune::VR) {
        std::vector<TuningSetting> vr{{"VR","Ship",{}},{"VR","Srv",{}},{"VR","OnFoot",{}},{"VR","HandMix",{}}};
        if (app.details.has_config) {
            try { read_tuning(app.target.game,vr); }
            catch (const std::exception& e) { app.warning=true; app.status_line=e.what(); return; }
        }
        edtrace::MotorBanks<4> mix{};
        if (!edtrace::ParseMix(vr[3].value,mix)) mix={};
        auto& edit=t.motors["VR"];
        edit.count=2;
        for (int a=0;a<3;++a) {
            const int gain=std::clamp(dial_value(vr[a].value,100),0,100);
            std::copy_n(mix[a].begin(),4,t.motor_mix[a].begin());
            for (int m=0;m<2;++m) edit.saved.activity[a][m]=(gain*mix[a][m].level+50)/100;
        }
        edit.values=edit.saved;
        t.saved_mix=t.motor_mix;
        t.id="vr";
        t.open=true;
        return;
    } else if (mode == Tune::Route) {
        edtrace::FeedbackRoutes fresh;
        if (route<0) add_route(app,fresh,id);
        const auto& row=route<0 ? fresh.rows[0] : app.routes.rows[route];
        owns_levels=row.owns_levels;
        for (int a=0;a<3;++a) for (int m=0;m<4;++m) {
            auto& motor=t.motor_mix[a][m];
            motor=row.motors[a][m];
            motor.level=(motor.level*row.gain[a]+50)/100;
            for (int i=0;i<edtrace::fx::Count;++i)
                if (motor.effects.level[i]<0) motor.effects.level[i]=row.effects.level[i];
        }
        t.saved_mix=t.motor_mix;
    } else {
        if (mode == Tune::Pad) {
            for (const char* key : {"Strength","MainMotors","TriggerMotors"}) {
                Dial f{"Gamepad."+id,key,readable(key),100};
                if (edtrace::SteamMotorMask(id)) {
                    if (f.key == "MainMotors") f.label = "Grip rumble";
                    if (f.key == "TriggerMotors") f.label = edtrace::SteamMotorMask(id) == 15
                        ? "Trigger cues on trackpads" : "Trigger cues on grips";
                }
                f.missing_default = 100;
                fields.push_back(std::move(f));
            }
        } else {
            t.group = mode == Tune::Game ? "Native.Categories" : "VelocityOneFlightstick";
            if (const auto* model = edtrace::FlightStickForId(id); model) {
                if (model == &edtrace::kWinwingAll) {
                    for (const auto& candidate : edtrace::kFlightStickModels) {
                        if (candidate.winwing() && *candidate.section) {
                            t.group = candidate.section;
                            break;
                        }
                    }
                    for (const auto& c : app.controllers) {
                        if (const auto* connected = edtrace::FlightStickForId(c.id);
                            connected && connected->winwing() && *connected->section) {
                            t.group = connected->section;
                            break;
                        }
                    }
                } else if (*model->section) {
                    t.group = model->section;
                }
            }
            if (edtrace::IsFfbControllerId(id)) {
                t.group = "ForceFeedback";
                std::uint16_t vid{}, pid{};
                const edtrace::ForceFeedbackConfig ffb{};
                edtrace::ExtractControllerVidPid(id,vid,pid);
                for (const auto& c : app.controllers)
                    if (c.id == id && c.vendor) { vid = c.vendor; pid = c.product; break; }
                for (const auto& base : ffb.bases)
                    if (base.matches(vid,pid)) t.group = base.section;
            }
            std::istringstream in(tuning_defaults);
            std::string line, section;
            bool hardware = false;
            while (std::getline(in,line)) {
                if (line.empty()) continue;
                if (line[0] == '[') {
                    section = line.substr(1,line.size()-2);
                    if (section == "Controller") hardware = true;
                    if (section == "Proxy") break;
                    continue;
                }
                if (section == "Controller" || hardware != (mode == Tune::Hardware)) continue;
#ifndef _WIN32
                if (hardware && std::none_of(std::begin(edtrace::kFlightStickModels), std::end(edtrace::kFlightStickModels),
                        [&](const auto& model) { return model.linuxOutput() && section == model.section; })) continue;
#else
                if (hardware && std::any_of(std::begin(edtrace::kFlightStickModels), std::end(edtrace::kFlightStickModels),
                        [&](const auto& model) { return model.linuxDriver() && !model.neo() && section == model.section; })) continue;
#endif
                const auto split = line.find('=');
                const auto key = line.substr(0,split);
                if (key == "MirrorDeviceId") continue;
                Dial f{section,key,readable(key),0};
                f.group = section;
                if (key == "TriggerHandedness") f.high = 2;
                else if (key == "Enabled" || key == "HullSizeScaling" || key == "ApplyToNative" ||
                         key == "SustainTaper" || key == "MuteMenuCameras") f.high = 1;
                else if (key == "LowFrequencyHz") { f.low = 8; f.high = 45; }
                else if (key == "HighFrequencyHz") { f.low = 25; f.high = 100; }
                else if (key == "TriggerStrength") f.high = 300;
                else if (key.find("SmoothingMs") != key.npos) f.high = 500;
                else if (key.find("Gain") != key.npos || section == "Native" ||
                         (!hardware && section != "Comfort" && key != "Strength")) f.high = 200;
                f.factory = std::clamp(dial_value(line.substr(split+1), 0, f.high), f.low, f.high);
                f.missing_default = f.factory;
                if ((section == "ShipCombat" && key == "TriggerStrength") ||
                    ((section == "OnFoot" || section == "ShipCombat" || section == "Space" || section == "SRV") &&
                     key == "Enabled")) {
                    f.missing_default = 0;
                }
                fields.push_back(std::move(f));
            }
        }
    }
    if (mode != Tune::Seat) {
        const auto* route_stick = mode == Tune::Route ? edtrace::FlightStickForId(id) : nullptr;
        for (const auto& model : edtrace::kFlightStickModels)
            if (mode == Tune::Hardware || route_stick == &model)
                t.motors[model.section].count = model.single() ? 1 : 2;
        if (mode == Tune::Pad || (mode == Tune::Route && !route_stick && (edtrace::SteamMotorMask(id) || edtrace::IsGameInputRumbleId(id) || edtrace::IsLinuxControllerId(id))))
            t.motors["Gamepad."+id].count = 4;
        if (mode==Tune::Route) {
            for (auto& [section,edit]:t.motors) {
                std::vector<TuningSetting> previous;
                if (app.details.has_config && !owns_levels) {
                    for (int a=0;a<3;++a) for (int m=0;m<edit.count;++m)
                        previous.push_back({section,motor_key(a,m),{}});
                    try { read_tuning(app.target.game,previous); }
                    catch (const std::exception& e) { app.warning=true; app.status_line=e.what(); return; }
                }
                for (int a=0;a<3;++a) for (int m=0;m<edit.count;++m) {
                    const int old=previous.empty() ? 100 : std::clamp(dial_value(previous[a*edit.count+m].value,100,100),0,100);
                    edit.saved.activity[a][m]=(t.motor_mix[a][m].level*old+50)/100;
                }
                edit.values=edit.saved;
            }
            t.open=true;
            return;
        }
        std::vector<TuningSetting> settings;
        for (const auto& f : fields) settings.push_back({f.section,f.key,{}});
        for (const auto& [section,edit] : t.motors)
            for (int a=0; a<3; ++a) for (int m=0; m<edit.count; ++m)
                settings.push_back({section,motor_key(a,m),{}});
        if (app.details.has_config) {
            try { read_tuning(app.target.game,settings); }
            catch (const std::exception& e) { app.warning = true; app.status_line = e.what(); return; }
        }
        size_t i = 0;
        for (auto& f : fields) {
            const auto& raw = settings[i++].value;
            const int fallback = app.details.has_config ? f.missing_default : f.factory;
            f.saved = std::clamp(raw.empty() ? fallback : dial_value(raw, fallback, f.high), f.low, f.high);
        }
        for (auto& [section,edit] : t.motors) {
            for (int a=0; a<3; ++a) for (int m=0; m<edit.count; ++m)
                edit.saved.activity[a][m] = std::clamp(dial_value(settings[i++].value,100,100),0,100);
            edit.values = edit.saved;
        }
    }
    for (auto& f : fields) f.value = f.saved;
    t.open = true;
}

bool gear(const char* hint, const char* label = nullptr) {
    const float h = ImGui::GetFrameHeight();
    const auto p = ImGui::GetCursorScreenPos();
    const float width = label ? h+ImGui::CalcTextSize(label).x+ImGui::GetStyle().FramePadding.x : h;
    const bool clicked = ImGui::Button("##tune",{width,h});
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 center{p.x+h*.5f,p.y+h*.5f};
    const auto color = ImGui::GetColorU32(ImGui::IsItemHovered() ? amber : blue);
    if (label) draw->AddText({p.x+h,p.y+ImGui::GetStyle().FramePadding.y},ImGui::GetColorU32(ImGuiCol_Text),label);
    draw->AddCircle(center,h*.20f,color,20,h*.09f);
    for (int i=0; i<8; ++i) {
        float x = std::cos(i*.785398f)*h, y = std::sin(i*.785398f)*h;
        draw->AddLine({center.x+x*.21f,center.y+y*.21f},{center.x+x*.31f,center.y+y*.31f},color,h*.11f);
    }
    ImGui::SetItemTooltip("%s",hint);
    return clicked;
}

void dial_control(Dial& f, bool keys, int zones, int& highlight) {
    const float scale = instance().scale;
    ImGui::PushID(&f);
    ImGui::TableNextColumn();
    const auto origin = ImGui::GetCursorScreenPos();
    if (zones) {
        const float y = origin.y + ImGui::GetFrameHeight()*.5f;
        auto* draw = ImGui::GetWindowDrawList();
        if (zones & 1) draw->AddCircleFilled({origin.x+5*scale,y},4*scale,ImGui::GetColorU32(amber));
        if (zones & 2) draw->AddCircleFilled({origin.x+(zones==3 ? 16 : 5)*scale,y},4*scale,ImGui::GetColorU32(blue));
        ImGui::Dummy({21*scale,1});
        ImGui::SameLine(0,6*scale);
    }
    ImGui::AlignTextToFramePadding();
    if (f.saved != f.value) ImGui::PushStyleColor(ImGuiCol_Text,amber);
    wrapped(f.label);
    if (f.saved != f.value) ImGui::PopStyleColor();
    if (keys) muted_wrapped("[" + f.section + "] " + f.key);
    ImGui::TableNextColumn();
    if (f.high == 1) {
        bool value = f.value != 0;
        if (ImGui::Checkbox(value ? "On###toggle" : "Off###toggle",&value)) f.value = value;
    } else if (f.high == 2) {
        constexpr const char* layouts[]{"Auto","Right","Left"};
        ImGui::SetNextItemWidth(combo_width("Right"));
        ImGui::Combo("##hand",&f.value,layouts,3);
    } else {
        const char* format = f.high == 500 ? "%d ms" : f.low > 1 ? "%d Hz" : "%d%%";
        const auto available = ImGui::GetContentRegionAvail().x;
        const float number = 82*scale;
        if (available > number + 60*scale) {
            ImGui::SetNextItemWidth(available-number-ImGui::GetStyle().ItemSpacing.x);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha,0);
            ImGui::SliderInt("##level",&f.value,f.low,f.high,"",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoInput);
            ImGui::PopStyleVar();
            const auto start = ImGui::GetItemRectMin(), end = ImGui::GetItemRectMax();
            const float pad = ImGui::GetStyle().GrabMinSize*.5f+2;
            const float y = (start.y+end.y)*.5f;
            const float x = start.x+pad+(end.x-start.x-2*pad)*(f.value-f.low)/(f.high-f.low);
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddLine({start.x+pad,y},{end.x-pad,y},ImGui::GetColorU32(line),5*scale);
            draw->AddLine({start.x+pad,y},{x,y},ImGui::GetColorU32(blue),5*scale);
            draw->AddCircleFilled({x,y},7*scale,ImGui::GetColorU32(ImGui::IsItemFocused() || ImGui::IsItemHovered() ? amber : blue));
            ImGui::SetItemTooltip("Range %d – %d",f.low,f.high);
            ImGui::SameLine();
        }
        ImGui::SetNextItemWidth(std::min(number,available));
        if (ImGui::InputScalar("##value",ImGuiDataType_S32,&f.value,nullptr,nullptr,format,ImGuiInputTextFlags_AutoSelectAll))
            f.value = std::clamp(f.value,f.low,f.high);
        ImGui::SetItemTooltip("Range %d – %d",f.low,f.high);
    }
    if (ImGui::IsMouseHoveringRect(origin,ImGui::GetItemRectMax())) highlight = zones;
    ImGui::PopID();
}

std::string seat_digest(const std::wstring& path);
const char* channel_name(char code);

bool released_slider() {
    return ImGui::IsItemDeactivatedAfterEdit() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
}

void motor_sample(App& app, std::string id, int motor, int level, edtrace::seat::Profile seat = {}, int voice = -1) {
    if (seat.model) id = seat.id;
    const auto game = app.details.live && app.details.has_config && app.path == utf8(app.target.game)
        ? app.target.game : fs::path{};
    const bool saved=voice<0 || std::any_of(app.details.outputs.begin(),app.details.outputs.end(),
        [&](const auto& p){return p.Encode()==seat.Encode();});
    const bool legacy_preview=voice>=edtrace::seat::voices && !app.details.status.shaker_response &&
        (!app.details.status.receipt || parse_version(app.details.status.version)<parse_version("0.21.1"));
    app.run("Sampling motor…",[id,motor,level,seat,game,voice,saved,legacy_preview,file=app.package,hash=app.package_hash,versions=app.device_versions()]() -> Finish {
        if (!running_game(GameCheck::TestPulse).empty()) {
            if (game.empty()) throw std::runtime_error("Choose the running game's installation to sample a motor.");
            if (legacy_preview) throw std::runtime_error("Update the mod for per-channel and gameplay previews or close Elite to preview here.");
            if (!saved) throw std::runtime_error("Apply and save this output before previewing effects in Elite.");
            const edtrace::MotorPulse pulse{static_cast<unsigned char>(motor),static_cast<unsigned char>(voice<0 ? level : voice+1),
                static_cast<unsigned char>(seat.model ? seat.gain : 0),static_cast<unsigned char>(seat.model ? seat.Channel(motor).hz : seat.hz)};
            const auto path = game / "nhoe.motor-pulse";
            atomic_write(path,std::string(reinterpret_cast<const char*>(&pulse),sizeof(pulse))+(voice<0 ? id : "voice:"+id),false,false,true);
            for (int i=0; i<40 && path_exists(path); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            if (path_exists(path)) {
                remove_file(path);
                throw std::runtime_error("No response from Elite. Check that the matching mod is running.");
            }
            return [](App& a) { a.status_line="Sample requested. Only active outputs can respond while Elite is running."; };
        }
        if (id=="vr" || id=="vr-both")
            return [](App& a) { a.status_line="Start Elite in VR to preview hand vibration."; };
        if (level && seat.model) {
            if (!edtrace::seat::Output{}.Test(seat,motor,seat_digest,level,voice))
                throw std::runtime_error("Output unavailable. Check the connection and refresh.");
        } else if (level) {
            auto result = test_controller(file,hash,id,versions,motor,level*.01f);
            return [result=std::move(result)](App& a) {
                for (auto& choice : a.controllers)
                    if (choice.id == result.id) choice.motors = result.motors;
                a.status_line="Motor pulse sent.";
            };
        }
        return [level](App& a) { a.status_line=level ? "Motor pulse sent." : "Motor level set to zero."; };
    });
}

unsigned motor_layout(App& app, MotorEdit& edit, const edtrace::FlightStickModel* stick) {
    auto& t = app.tuning;
    const bool seat = t.mode == Tune::Seat;
    const bool vr=t.mode==Tune::VR;
    const bool mixing=seat || vr || t.mode==Tune::Route;
    const bool throttle = stick && stick->throttle();
    auto id = stick ? std::string(stick->id) : t.id;
#ifndef _WIN32
    if (stick && stick->linuxOutput()) id.insert(0, edtrace::kLinuxControllerPrefix);
#endif
    const auto& p = app.current_output();
    const auto zones = seat_zones(p);
    const float s = app.scale;
    const float width = 212*s;
    ImGui::BeginGroup();
    if (!mixing) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Motors");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(combo_width("On foot"));
        ImGui::Combo("##activity",&t.activity,activities,3);
    }
    unsigned mask = 0;
    int matches = 0;
    for (const auto& c : app.controllers) {
        if (c.id == id || (id == "auto" && !edtrace::FlightStickForId(c.id) && !edtrace::SteamMotorMask(c.id) && (edtrace::IsGameInputRumbleId(c.id) || edtrace::IsLinuxControllerId(c.id)))) {
            mask = c.motors;
            ++matches;
        }
    }
    const unsigned steam = edtrace::SteamMotorMask(id);
    if (matches != 1 || !mask) mask = steam ? steam : 15;
    if (mixing) {
        t.online=seat ? !p.id.empty() && !p.muted : matches==1;
        t.motor_mask=stick ? (1u<<edit.count)-1 : mask&15u;
        if (vr) {
            t.motor_mask=3;
            t.online=app.details.vr_haptics && app.levels.serial;
            if (t.all) id="vr-both";
        }
        if (seat) {
            t.motor_mask=0;
            for (int i=0;i<edit.count;++i) if (zones[i]!='X') t.motor_mask|=1u<<i;
        }
        if (!(t.motor_mask & (1u<<t.motor)))
            for (int i=0;i<edit.count;++i) if (t.motor_mask & (1u<<i)) { t.motor=i; break; }
    }
    const auto pos = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    const auto at = [&](float x,float y) { return ImVec2{pos.x+x*s,pos.y+y*s}; };
    const auto edge = ImGui::GetColorU32(line);
    const auto box = [&](float x,float y,float w,float h,float radius) {
        draw->AddRect(at(x,y),at(x+w,y+h),edge,radius*s,0,2*s);
    };
    const bool jet = seat && p.model == edtrace::seat::JetPad;
    const auto order = seat ? srs_preview(p.model) : std::string{};
    const auto layout = output_layout(app,p);
    const auto positions = seat ? srs_positions(p,layout) : std::string{};
    const bool srs = !positions.empty();
    const bool audio = seat && edtrace::seat::IsAudio(p.model) && !srs;
    const auto number = [&](int i) { return srs ? static_cast<int>(order.find(positions[i]))+1 : i+1; };
    const float height = seat ? 210 : 164;
    draw->AddRectFilled(pos,at(212,height),ImGui::GetColorU32(background),8*s);
    if (vr) {
        for (int i=0;i<2;++i) {
            const float x=i ? 158 : 54, side=i ? -1 : 1;
            box(x-22,60,44,94,21);
            draw->AddCircleFilled(at(x,48),37*s,ImGui::GetColorU32(background));
            draw->AddCircle(at(x,48),37*s,edge,40,2*s);
            draw->AddCircle(at(x-10*side,43),12*s,edge,24,2*s);
            for (float y:{37.f,54.f}) draw->AddCircleFilled(at(x+16*side,y),4*s,edge);
            draw->AddLine(at(x+22*side,76),at(x+22*side,91),ImGui::GetColorU32(blue),4*s);
        }
    } else if (audio) {
        draw->AddText(at(17,18),ImGui::GetColorU32(blue),"Playback channels");
        box(8,49,196,136,12);
    } else if (seat) {
        if (srs) box(33,7,146,100,19);
        else box(47,7,118,100,19);
        box(31,108,150,95,14);
    } else if (throttle) {
        box(16,119,180,32,7);
        for (int i=0; i<edit.count; ++i) {
            const float x = edit.count == 1 ? 106 : 67+i*78;
            box(x-22,63,44,56,5);
            box(x-36,21,72,55,12);
        }
    } else if (stick) {
        box(31,106,150,50,10);
        box(92,69,28,37,5);
        box(78,9,56,76,14);
        box(66,20,12,25,4);
        draw->AddLine(at(85,61),at(125,61),edge,s*2);
    } else if (steam) {
        const ImVec2 shell[]{at(10,43),at(27,13),at(185,13),at(202,43),at(199,130),
            at(185,152),at(163,150),at(134,110),at(78,110),at(49,150),at(27,152),at(13,130)};
        draw->AddPolyline(shell,12,edge,ImDrawFlags_Closed,s*2);
        for (float x : {43.f,169.f}) {
            box(x-21,56,42,40,9);
            draw->AddCircle(at(x<106 ? 79 : 133,42),13*s,edge,24,2*s);
        }
        draw->AddLine(at(29,33),at(49,33),edge,5*s);
        draw->AddLine(at(39,23),at(39,43),edge,5*s);
        for (auto pt : {at(173,24),at(173,42),at(164,33),at(182,33)}) draw->AddCircleFilled(pt,3*s,edge);
    } else {
        box(32,9,48,39,12);
        box(132,9,48,39,12);
        const ImVec2 outline[]{at(29,47),at(183,47),at(201,140),at(170,151),
            at(142,113),at(70,113),at(42,151),at(11,140)};
        draw->AddPolyline(outline,8,edge,ImDrawFlags_Closed,s*2);
        draw->AddLine(at(41,71),at(65,71),edge,6*s);
        draw->AddLine(at(53,59),at(53,83),edge,6*s);
        for (auto pt : {at(159,61),at(159,81),at(149,71),at(169,71)})
            draw->AddCircleFilled(pt,4*s,edge);
        for (float x : {86.f,126.f}) draw->AddCircle(at(x,92),10*s,edge,24,2*s);
    }
    const auto motor_name = [&](int m) -> std::string {
        if (seat) {
            const char* zone_label = zones[m]=='P' ? "Seat pan" : zones[m]=='B' ? "Back" : zones[m]=='A' ? "Both zones" : "Off";
            if (srs) {
                constexpr const char* parts[]{"","Center seat","Center back","","Left seat","Right seat","Left back","Right back"};
                const auto channel = p.id.empty() ? std::string{} : "  ·  Channel "+std::to_string(m+1);
                return parts[positions[m]-'0'] + channel;
            }
            if (audio) {
                const char code = m < static_cast<int>(layout.size()) ? layout[m] : 'Z';
                return std::string(channel_name(code)) + "  ·  " + zone_label;
            }
            constexpr const char* hf[]{"Right thigh","Left thigh","Right seat","Left seat","Right back","Left back","Right shoulder","Left shoulder"};
            constexpr const char* rz[]{"Right leg","Left leg","Right waist","Left waist","Right shoulder","Left shoulder"};
            const char* part = jet ? jet_zones[m] : p.model == edtrace::seat::HF8 && m < 8 ? hf[m] :
                               p.model == edtrace::seat::Freyja && m < 6 ? rz[m] : nullptr;
            return part ? std::string(part) + "  ·  " + zone_label : std::string(zone_label);
        }
        if (throttle) return edit.count == 1 ? "Throttle" : m ? "Right throttle" : "Left throttle";
        if (stick) return !stick->single() && m==0 ? "Base" : "Grip";
        if (steam && m>=2) return m==2 ? "Left trackpad" : "Right trackpad";
        constexpr const char* names[]{"Left grip","Right grip","Left trigger","Right trigger"};
        return names[m];
    };
    auto& levels = edit.values.activity[t.activity];
    for (int i=0; i<edit.count; ++i) {
        float x, y;
        int zone;
        if (vr) {
            x=i ? 158 : 54;
            y=118;
            zone=1;
        } else if (seat) {
            const bool right_first = p.model == edtrace::seat::HF8 || p.model == edtrace::seat::Freyja;
            const int row = i/2;
            x = (i%2 == (right_first ? 0 : 1)) ? 132 : 80;
            y = 180-row*50;
            if ((jet || p.model == edtrace::seat::Freyja) && row) y -= 50;
            if (edit.count <= 2) {
                x = 106;
                y = i ? 56 : 155;
            } else if (edit.count <= 4) y = row ? 56 : 155;
            if (srs) {
                const char part = positions[i];
                if (part=='0') continue;
                x = part=='4' || part=='6' ? 62 : part=='5' || part=='7' ? 150 : 106;
                y = part=='2' || part=='6' || part=='7' ? 56 : 155;
            } else if (audio) {
                const int cols = std::min(4,edit.count);
                x = 106 + (i%cols - (cols-1)*.5f)*46;
                y = edit.count <= 4 ? 117 : i<4 ? 86 : 148;
            }
            zone = zones[i]=='X' ? 0 : zones[i]=='P' ? 1 : zones[i]=='B' ? 2 : 3;
        } else if (throttle) {
            x = edit.count == 1 ? 106 : 67+i*78; y = 48;
            zone = i ? 2 : 1;
        } else if (stick) {
            x = 106;
            zone = stick->single() || i ? 2 : 1;
            y = zone == 2 ? 36 : 131;
        } else {
            x = i<2 ? (i ? 169 : 43) : (i==3 ? 156 : 56);
            y = i<2 ? 117 : 28;
            if (steam) { x = i%2 ? 169 : 43; y = i<2 ? 124 : 76; }
            zone = !(mask & (1u<<i)) ? 0 : i<2 ? 1 : 2;
        }
        const bool pair = jet && i<2;
        if (pair) y=178;
        ImGui::SetCursorScreenPos(at(x-17,y-(pair ? 61 : 17)));
        ImGui::PushID(i);
        ImGui::BeginDisabled(!zone);
        const bool clicked = ImGui::InvisibleButton("##motor",{34*s,(pair ? 78 : 34)*s},ImGuiButtonFlags_EnableNav);
        ImGui::EndDisabled();
        ImGui::PopID();
        if (clicked && mixing) { t.motor=i; t.all=false; }
        else if (clicked) {
            t.motor = i;
            t.all = false;
            ImGui::OpenPopup("Motor level");
        }
        const bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        const auto color = ImGui::GetColorU32(!zone ? line : zone == 1 ? amber : blue);
        const auto label = vr ? std::string(i ? "R" : "L") : std::to_string(number(i));
        if (pair) draw->AddLine(at(x,y-29),at(x,y-15),color,2*s);
        for (int motor=0; motor<(pair ? 2 : 1); ++motor) {
            const float cy=y-44*motor;
            const auto center=at(x,cy);
            if (mixing && zone && (i==t.motor || t.all)) draw->AddCircle(center,20*s,color,32,2*s);
            if (hover || (!mixing && (zone & t.highlight)) || (i == t.motor && ImGui::IsPopupOpen("Motor level")))
                draw->AddCircleFilled(center,19*s,edge);
            draw->AddCircle(center,15*s,color,32,2*s);
            if (zone == 3) {
                draw->PathArcTo(center,15*s,1.57f,4.71f,16);
                draw->PathStroke(ImGui::GetColorU32(amber),0,2*s);
            }
            draw->AddText(at(x-5,cy-9),color,label.c_str());
            const bool custom=seat && t.bank ? t.profile.channels[i].has_value() :
                levels[i]!=100 || (mixing && (vr ? t.motor_mix[t.activity][i].filtered() : t.motor_mix[t.activity][i].active())) ||
                (vr && t.motor_mix[t.activity][i+2].level!=100);
            if (zone && custom)
                draw->AddCircleFilled(at(x+11,cy-11),4*s,ImGui::GetColorU32(amber));
        }
        if (hover && vr) ImGui::SetItemTooltip("Edit %s hand",i ? "right" : "left");
        else if (hover && mixing) ImGui::SetTooltip("Edit %s",motor_name(i).c_str());
        else if (hover) ImGui::SetTooltip("%s  ·  %s  ·  %d%%",motor_name(i).c_str(),activities[t.activity],levels[i]);
    }
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy({width,height*s});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+width);
    if (mixing) {
        if (!t.motor_mask) muted_wrapped("Assign a channel to tune this output.");
        else {
            if (vr) ImGui::TextColored(blue,"%s",t.all ? "Both hands" : t.motor ? "Right hand" : "Left hand");
            else {
                ImGui::TextColored(blue,"%s %d",audio ? "Channel" : jet ? "Zone" : "Motor",number(t.motor));
                wrapped(motor_name(t.motor));
            }
            if (jet && t.motor<2) muted_wrapped("Both motors share this zone.");
            if (t.motor_mask & (t.motor_mask-1)) {
                ImGui::Checkbox(vr ? "ALL hands" : audio ? "ALL channels" : jet ? "ALL zones" : "ALL motors",&t.all);
                if (seat && t.bank)
                    ImGui::TextWrapped("%s",t.all ? "Showing this channel. Edits apply to all assigned channels." : "Check ALL to edit all assigned channels.");
                else ImGui::TextWrapped("Check ALL to edit this activity across %s.",vr ? "both hands" : audio ? "assigned channels" : jet ? "all zones" : "all motors");
            }
            const int pulse=seat && t.bank ? std::max({edit.values.activity[0][t.motor],
                edit.values.activity[1][t.motor],edit.values.activity[2][t.motor]}) : levels[t.motor];
            ImGui::BeginDisabled(!t.online || app.job.valid() || !pulse);
            if (ImGui::Button("Test pulse")) motor_sample(app,id,t.motor,pulse,t.profile);
            ImGui::EndDisabled();
            if (vr) {
                ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextWrapped("Preview in an active VR session. If a trigger has no motor, its pulse goes to the same grip.");
                ImGui::PopStyleColor();
            }
        }
    } else ImGui::TextDisabled("Select a motor to tune it.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    t.highlight = 0;
    if (!mixing && ImGui::BeginPopup("Motor level")) {
        const int m = t.motor;
        int& level = levels[m];
        ImGui::Text("%s %d  ·  %s",audio ? "Channel" : jet ? "Zone" : "Motor",number(m),motor_name(m).c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(blue,"%s",activities[t.activity]);
        ImGui::SameLine(156*s);
        bool change = ImGui::Checkbox("All activities",&t.all);
        ImGui::SetNextItemWidth(154*s);
        change |= ImGui::SliderInt("##strength",&level,0,100,"%d%%",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoInput);
        const bool released = released_slider();
        ImGui::SetItemTooltip("Release to feel this level for 1.5 seconds.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70*s);
        if (ImGui::InputScalar("##strength_num",ImGuiDataType_S32,&level,nullptr,nullptr,"%d%%",ImGuiInputTextFlags_AutoSelectAll)) {
            level = std::clamp(level,0,100);
            change = true;
        }
        if (ImGui::Button("Reset")) { level = 100; change = true; }
        if (change && t.all) for (auto& row : edit.values.activity) row[m] = level;
        ImGui::SameLine();
        bool online = matches==1;
#ifdef _WIN32
        if (id=="auto" && matches>0) online=true;
#endif
        ImGui::BeginDisabled(!online || !level || app.job.valid());
        if (ImGui::Button("Test pulse") || (released && online && !app.job.valid())) {
            motor_sample(app,id,m,level);
        }
        ImGui::EndDisabled();
        if (!online) ImGui::TextDisabled("Connect an output to test.");
        if (app.warning) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+232*s);
            ImGui::TextColored(amber,"%s",app.status_line.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndPopup();
    }
    return (mask & 3 ? 1u : 0u) | (mask & 12 ? 2u : 0u);
}

void audio_events(App&,edtrace::seat::Profile&,float);
void activity_mix(App& app, MotorEdit* edit) {
    using namespace edtrace;
    using namespace edtrace::fx;
    auto& t=app.tuning;
    const bool seat=t.mode==Tune::Seat, vr=t.mode==Tune::VR;
    const auto& p=t.profile;
    const float h=ImGui::GetFrameHeightWithSpacing();
    const float height=std::max(h*2,ImGui::GetContentRegionAvail().y-3*h);
    constexpr const char* names[3][Count]{
        {"Engines","Acceleration","Boost","FSD and supercruise","Weapon recoil","Mining and equipment",
         "Hull and collisions","Shield impacts","Touchdown",nullptr,nullptr,"Environment","Other native vibration"},
        {nullptr,nullptr,nullptr,nullptr,"Turret and missiles","Mining rig and tools","Collisions","Shield impacts",
         "Touchdown","Suspension and thrusters",nullptr,"Other effects","Other native vibration"},
        {nullptr,nullptr,nullptr,nullptr,"Weapon recoil","Tools and equipment",nullptr,"Shield impacts",
         "Jump landing","Footsteps and jetpack","Incoming damage","Other effects","Other native vibration"}};
    constexpr const char* groups[]{"Other vibration","Propulsion","Weapons","Impacts and landing","Equipment"};
    const auto selected=[&](int m) {
        return (t.motor_mask&(1u<<m)) && (t.all || t.motor==m);
    };
    const int current=t.expanded ? t.activity : -1;
    for (int a=0;a<3;++a) {
        ImGui::PushID(a);
        ImGui::SetNextItemOpen(current==a,ImGuiCond_Always);
        if (ImGui::CollapsingHeader(activities[a])!=(current==a)) {
            t.activity=a;
            t.expanded=current!=a;
        }
        if (a!=current) { ImGui::PopID(); continue; }
        if (ImGui::BeginChild("Activity",{0,height})) {
            ImGui::BeginDisabled(!t.motor_mask);
            if (seat && edtrace::seat::IsAudio(p.model) && p.events[t.motor]!=edtrace::seat::all_events)
                muted_wrapped("Channel routing filters some effects on this output.");
            auto& bank=t.motor_mix[a];
            const auto zones=seat ? seat_zones(p) : std::string{};
            const auto supports=[&](int m,int k) {
                if (k<0 || !seat) return true;
                if (k==Native || (a==1 && k==Other)) return false;
                if (a!=2) return true;
                return k==Landing ? zones[m]!='B' : k==Damage && (zones[m]!='P' || seat_mask(p)==1);
            };
            const auto value=[&](int m,int g,int k) -> int& {
                if (g==-2) return bank[m+2].level;
                if (g<0) return edit ? edit->values.activity[a][m] : bank[m].level;
                return k<0 ? bank[m].groups[g] : bank[m].effects.level[k];
            };
            const auto slider=[&](int g,int k) {
                int first=-1;
                bool mixed=false;
                for (int m=0;m<8;++m) if (selected(m) && supports(m,k)) {
                    if (first<0) first=m;
                    else mixed |= value(m,g,k)!=value(first,g,k);
                }
                if (first<0) { ImGui::TextDisabled("Unavailable"); return; }
                const int before=value(first,g,k);
                const auto set=[&](int level) {
                    for (int m=0;m<8;++m) if (selected(m) && supports(m,k)) value(m,g,k)=level;
                };
                const bool off=seat && a==2 && ((k==Landing && !p.landing) || (k==Damage && !p.damage));
                int level=before<0 ? (off ? 0 : 100) : before;
                ImGui::SetNextItemWidth(std::max(45.f,ImGui::GetContentRegionAvail().x-(g<0 ? 0.f : h+6*app.scale)));
                if (ImGui::SliderInt("##level",&level,0,100,mixed ? "Mixed" : before<0 && k>=0 ? (off ? "Off" : "Inherited") : "%d%%",ImGuiSliderFlags_AlwaysClamp))
                    set(level);
                if (released_slider() && (level || vr) && t.online && !app.job.valid())
                    motor_sample(app,vr && t.all ? "vr-both" : t.id,first+(g==-2 ? 2 : 0),level,p);
                if (g>=0) {
                    ImGui::SameLine();
                    const bool inherited=before<0 && !mixed;
                    ImGui::BeginDisabled(inherited && k<0);
                    if (ImGui::Button(inherited && k>=0 ? "+" : "x",{ImGui::GetFrameHeight(),0})) set(inherited ? 100 : -1);
                    ImGui::SetItemTooltip("%s",k<0 ? "Reset group to 100%" : inherited ? "Override at 100%" : "Use the inherited setting");
                    ImGui::EndDisabled();
                }
            };
            if (ImGui::BeginTable("Mix",2,ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("Effect",ImGuiTableColumnFlags_WidthStretch,1.1f);
                ImGui::TableSetupColumn("Level",ImGuiTableColumnFlags_WidthStretch,1.f);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(blue,"Activity strength");
                ImGui::TableNextColumn();
                slider(-1,-1);
                if (vr) {
                    ImGui::PushID("Trigger");
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextColored(blue,"Trigger strength");
                    ImGui::SetItemTooltip("Scales trigger cues after hand and effect levels.");
                    ImGui::TableNextColumn();
                    slider(-2,-1);
                    ImGui::PopID();
                }
                for (int g:{1,2,3,4,0}) {
                    const auto visible=[&](int k) {
                        if (!names[a][k] || EffectGroup(k)!=static_cast<unsigned>(g)) return false;
                        for (int m=0;m<8;++m) if (selected(m) && supports(m,k)) return true;
                        return false;
                    };
                    int n=0;
                    for (int k=0;k<Count;++k) n+=visible(k);
                    if (!n) continue;
                    ImGui::PushID(g);
                    ImGui::TableNextColumn();
                    const char* name=g==1 && a ? "Movement" : groups[g];
                    const bool open=ImGui::TreeNodeEx(name,ImGuiTreeNodeFlags_NoTreePushOnOpen|ImGuiTreeNodeFlags_SpanAvailWidth|
                        ImGuiTreeNodeFlags_FramePadding|(g==1 || a==2 ? ImGuiTreeNodeFlags_DefaultOpen : 0));
                    ImGui::TableNextColumn();
                    slider(g,-1);
                    if (open) for (int k=0;k<Count;++k) if (visible(k)) {
                        ImGui::PushID(k);
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::Indent(18*app.scale);
                        wrapped(names[a][k]);
                        ImGui::Unindent(18*app.scale);
                        ImGui::TableNextColumn();
                        slider(g,k);
                        ImGui::PopID();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (ImGui::Button("Reset activity")) for (int m=0;m<8;++m) if (selected(m)) {
                bank[m]={};
                value(m,-1,-1)=100;
                if (vr) bank[m+2]={};
            }
            ImGui::SetItemTooltip("Restore inherited effects and full activity and group levels for this selection.");
            if (seat && a!=2 && zones.find('P')!=zones.npos && zones.find('B')!=zones.npos) {
                ImGui::SameLine();
                if (ImGui::Button("Seat defaults"))
                    for (int m=0;m<8;++m) if (selected(m)) bank[m].groups=seat_groups(zones,a,m);
                ImGui::SetItemTooltip("Restore group levels for the selected motors. Favor movement in the seat pan and recoil in the backrest. Keep individual effect settings.");
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        ImGui::PopID();
    }
}

void store_outputs(App& app) {
    using namespace edtrace::seat;
    const auto encoded_outputs=EncodeOutputs(app.outputs);
    if (encoded_outputs.size()>16384) {
        app.warning=true;
        app.status_line="Output settings exceed 16 KiB. Reduce the number of overrides before saving.";
        return;
    }
    const auto minimum=seat_minimum_version(encoded_outputs,app.details.status.shaker_response);
    const bool writable=app.details.has_config;
    const bool needs_upgrade=!minimum.empty() &&
        (!app.details.status.receipt || parse_version(app.details.status.version)<parse_version(minimum));
    if (!writable || needs_upgrade) {
        app.pending_seat = encoded_outputs;
        app.warning = false;
        app.status_line = needs_upgrade
            ? "Outputs queued. Install version " + minimum + " or newer to apply them."
            : "Outputs will be written to nhoe.ini when you install.";
    } else {
        app.run("Saving outputs…",[game=app.target.game,outputs=app.outputs,encoded=encoded_outputs]() -> Finish {
            save_seat(game,encoded);
            const auto tag=LiveLevels::Tag(read(game/"nhoe.ini",1024*1024));
            return [outputs,tag](App& a) {
                a.details.outputs=outputs;
                a.pending_seat.reset();
                a.status_line="Output tuning saved.";
                a.saved(tag);
            };
        });
    }
}

struct DeviceRequirement {
    std::string minimum;
    bool needs_upgrade = false;
    bool viper = false;
};

DeviceRequirement device_requirement(const App& app) {
    using edtrace::FeedbackRoutes;
    const bool group = !app.multi && app.controller_id == edtrace::kWinwingAll.id;
    const bool viper = app.multi ? app.routes.Find(edtrace::kViperThrottleId) >= 0 :
        app.controller_id == edtrace::kViperThrottleId || (group &&
        std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) { return c.id == edtrace::kViperThrottleId; }));
    const bool linux_routes = edtrace::IsLinuxControllerId(!app.multi ? std::string_view(app.controller_id) :
        app.routes.count ? std::string_view(app.routes.rows[0].id) : std::string_view());
    const bool native_hid = app.multi ? app.routes.NeedsNativeHid() : FeedbackRoutes::NeedsNativeHid(app.controller_id);
    const bool expanded = app.multi ? app.routes.NeedsExpandedProfiles() : FeedbackRoutes::NeedsExpandedProfiles(app.controller_id) ||
        (group && std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) {
            const auto* model = edtrace::FlightStickForId(c.id);
            return model && model->winwing() && FeedbackRoutes::NeedsExpandedProfiles(c.id);
        }));
    const std::string minimum = expanded ? "0.21.0" : native_hid ? "0.19.2" : linux_routes ? "0.19.1" : viper ? "0.18.1" : "0.18.0";
    return {minimum, (native_hid || app.multi || edtrace::FlightStickForId(app.controller_id)) &&
        (!app.details.status.receipt || parse_version(app.details.status.version) < parse_version(minimum)), viper};
}

void store_controller(App& app) {
    const auto [minimum, needs_upgrade, viper] = device_requirement(app);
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
            const auto tag=edtrace::seat::LiveLevels::Tag(read(target.game/"nhoe.ini",1024*1024));
            return [id,tag](App& a) {
                a.details.controller = id;
                a.pending_controller.reset();
                a.status_line = "Selection saved. Restart Elite for device changes.";
                a.saved(tag);
            };
        });
    }
}

void shaker_guide_link(bool tuning=false) {
    const char* title="Audio shaker guide";
    const bool requested=ImGui::TextLink(tuning ? "Tuning guide" : title);
    if (requested) ImGui::OpenPopup(title);
    if (!ImGui::IsPopupOpen(title)) return;
    const auto* screen=ImGui::GetMainViewport();
    const float s=instance().scale;
    ImGui::SetNextWindowSize({std::min(650*s,screen->WorkSize.x-20),std::min(608*s,screen->WorkSize.y-20)});
    ImGui::SetNextWindowPos(screen->GetWorkCenter(),ImGuiCond_Always,{.5f,.5f});
    bool open=true;
    if (!ImGui::BeginPopupModal(title,&open,ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove)) return;
    const auto topic=[](const char* label,const char* text) {
        ImGui::Spacing();
        ImGui::TextColored(blue,"%s",label);
        wrapped(text);
    };
    if (ImGui::BeginTabBar("Shaker help",ImGuiTabBarFlags_DrawSelectedOverline)) {
        const auto page=[&](const char* label,bool first,auto content) {
            if (!ImGui::BeginTabItem(label,nullptr,requested && first ? ImGuiTabItemFlags_SetSelected : 0)) return;
            if (ImGui::BeginChild(label,{0,-ImGui::GetFrameHeightWithSpacing()})) {
                if (requested) ImGui::SetScrollY(0);
                content();
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        };
        page("Setup",!tuning,[&] {
            topic("1. Choose the output feeding your amplifier",
                "Start with the amplifier low. In Audio shakers, choose + Add output. For passive shakers such as Dayton or Aura, select Custom audio and the sound card feeding the amp. Add an SRS seat only once.");
            topic("2. Match the wiring",
                "Use a dedicated output when possible. For a shared subwoofer, enable Allow shared playback before selecting the device. Choose Subwoofer / LFE only if that channel feeds your shakers. Speakers on the same line will play the tones too.");
            topic("3. Check each channel",
                "With Elite closed, apply a routing preset or assign locations by hand. Leave unused channels Off. Click Identify channels and check the order by feel. Shakers sharing a single signal cannot be tuned separately.");
            topic("4. Start with one effect",
                "Open the tuning gear and pick a channel. In Frequencies, choose Typical gameplay and click Play next to Boost. To limit what a shaker receives in flight, use its effects menu under Channel routing.");
        });
        page("Tuning",tuning,[&] {
            topic("Pick a channel on the diagram",
                "All three tabs work together. Pick one channel or check ALL to edit assigned channels together. Overall strength limits the whole output to at most 60%.");
            topic("Activities control when and how much",
                "Expand Ship, SRV or On foot. Activity and group levels scale individual effects. For vehicle vibration only, set On foot to 0%. This leaves your controller settings alone.");
            topic("Frequencies control the feel",
                "Start with Flight tones. Drag an effect fully left to use the base tone. FSD travel can sweep to a second frequency over two seconds.");
            topic("Advanced tuning brings out faint effects",
                "Start with Linear. Try Balanced if several effects feel weak. Amplification boosts one effect. Raise Minimum active strength gradually if the shaker struggles to start. A muted effect stays silent.");
            topic("Preview and save",
                "Play shows simulated input before tuning. Save before previewing in Elite. If you see Apply, follow it with Save outputs.");
        });
        page("Troubleshooting",false,[&] {
            topic("Missing device or only two channels?",
                "The default device is hidden unless shared playback is enabled. For surround, select 5.1 or 7.1 in system sound settings and the sound card software, then Refresh outputs and select the device again.");
            topic("Test works but Play is unavailable?",
                "Test checks the connection. Play follows routing and tuning. Check Mute, the channel location, its effects menu and the activity, group and effect levels. Foot landings and incoming hits start off.");
            topic("Strong test pulse but weak gameplay?",
                "Compare the same effect at Full strength and Typical gameplay. If only the weaker signal needs help, try Balanced before raising the overall level. If effects blur together, reduce Engines or route fewer effects to that shaker.");
            topic("Meter moves but nothing happens?",
                "The meter shows what the mod requested. Check the system mixer, amplifier input, filters and wiring. For a missing output, enable Detailed device logging under Controller, then Refresh outputs and open the device logs.");
        });
        ImGui::EndTabBar();
    }
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void tuning_dialog(App& app) {
    auto& t = app.tuning;
    const bool game = t.mode == Tune::Game, hardware = t.mode == Tune::Hardware;
    const bool seat = t.mode == Tune::Seat, route = t.mode == Tune::Route, vr=t.mode==Tune::VR;
    const bool audio = seat && (app.current_output().model == edtrace::seat::ButtKicker || app.current_output().model == edtrace::seat::Custom);
    const char* name = game ? "Game effects" : audio ? "Audio shaker tuning" : seat ? "Seat tuning" : hardware ? "Hardware profiles" :
                       route ? "Device mix" : t.mode == Tune::VR ? "VR controller levels" : "Gamepad tuning";
    if (t.open) { ImGui::OpenPopup(name); t.open = false; }
    if (!ImGui::IsPopupOpen(name)) return;
    const auto* screen = ImGui::GetMainViewport();
    const float s = app.scale;
    const float h = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowSize({std::min((game ? 790 : 906)*s,screen->WorkSize.x-20),std::min((game||hardware ? 610 : seat || route || vr ? 644 : 504)*s,screen->WorkSize.y-20)});
    ImGui::SetNextWindowPos(screen->GetWorkCenter(),ImGuiCond_Always,{.5f,.5f});
    bool open = true;
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive,background);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg,ImVec4(.02f,.05f,.08f,.72f));
    const bool visible_dialog = ImGui::BeginPopupModal(name,&open,ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
    if (!visible_dialog) return;
    const auto top = ImGui::GetWindowPos();
    ImGui::GetWindowDrawList()->AddLine(top,{top.x+ImGui::GetWindowWidth(),top.y},ImGui::GetColorU32(amber),4*s);
    const bool vr_old = vr && app.details.status.receipt && parse_version(app.details.status.version)<parse_version("0.21.0");
    const bool writable = !vr_old && app.details.live && app.details.has_config && app.path == utf8(app.target.game);
    const bool staged = route || seat || vr;
    ImGui::PushStyleColor(ImGuiCol_Text,amber);
    wrapped(t.title);
    ImGui::PopStyleColor();
    if (vr_old) muted_wrapped("Update the mod to 0.21.0 or newer to save per-hand tuning.");
    else if (!writable && (!staged || vr)) muted_wrapped("Preview only. Choose a game folder and install the mod to save.");
    else if (vr) muted_wrapped(app.details.vr_haptics ?
        "Select L or R. Activity and group levels scale each effect. Save keeps both hands and all activities." :
        "VR haptics are off. Your levels will apply when you turn them back on.");
    else if (seat && t.bank) muted_wrapped("Select a channel to tune it across activities. Save before previewing in Elite.");
    else if (staged) muted_wrapped("Choose a motor or channel. Activity and group levels scale its effects. Save keeps all activities.");
    else if (game) muted_wrapped("Shared across outputs that support each effect. Search all groups by event or INI key.");
    else if (hardware) muted_wrapped("Each model shares one profile. Use the lowest comfortable force feedback limit.");
    else muted_wrapped("Trigger strength affects supported motors and fallback rumble.");
    if (route && t.route>=0) {
        const auto* gains=app.routes.rows[t.route].gain;
        if (std::any_of(gains+3,gains+8,[](int v){return v!=100;}))
            ImGui::Checkbox("Reset legacy effect levels to 100%",&t.reset_trims);
    }
    const bool compact = ImGui::GetContentRegionAvail().x < 560*s;
    bool reset_scroll = ImGui::IsWindowAppearing();
    if (game || hardware) {
        const std::string selected = t.search.empty() ? readable(t.group) : "All effects";
        const auto space = ImGui::GetContentRegionAvail().x;
        if (begin_combo("##section",selected.c_str())) {
            std::string last;
            for (const auto& f : t.fields) {
                if (f.group == last) continue;
                last = f.group;
                if (combo_option(readable(last),last == t.group)) {
                    t.group = last;
                    t.bank = 0;
                    t.search.clear();
                    reset_scroll = true;
                }
                if (last == t.group) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (game) {
            if (space > combo_width(selected.c_str()) + 194*s) ImGui::SameLine();
            ImGui::SetNextItemWidth(std::min(235*s,ImGui::GetContentRegionAvail().x));
            reset_scroll |= ImGui::InputTextWithHint("##search","Find an effect…",&t.search,ImGuiInputTextFlags_EscapeClearsAll);
        }
    }
    const bool stick = hardware && std::any_of(std::begin(edtrace::kFlightStickModels),
        std::end(edtrace::kFlightStickModels),[&](const auto& model) { return t.group == model.section; });
    if (stick && t.bank==2) muted_wrapped("Raise Minimum gradually if short pulses are hard to feel. Silent motors stay off.");
    const bool audio_profile=seat && edtrace::seat::IsAudio(t.profile.model);
    if (stick || audio_profile) {
        constexpr const char* hardware_tabs[]{"Gain","Mapping","Limits and smoothing"};
        constexpr const char* audio_tabs[]{"Activities","Frequencies","Advanced tuning"};
        const auto tabs=stick ? hardware_tabs : audio_tabs;
        for (int i=0;i<3;++i) {
            if (i) ImGui::SameLine();
            if (t.bank==i) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const bool selected=ImGui::Button(tabs[i]);
            if (t.bank==i) ImGui::PopStyleColor();
            if (selected) { t.bank=i; reset_scroll=true; }
        }
        if (audio_profile) {
            if (ImGui::GetContentRegionAvail().x>520*s) ImGui::SameLine();
            shaker_guide_link(true);
        }
    }
    const auto query = lower(t.search);
    const auto visible = [&](const Dial& f) {
        if (stick) {
            const int bank = f.key == "Enabled" || f.key.find("Gain") != f.key.npos ? 0 :
                             f.key.find("To") != f.key.npos ? 1 : 2;
            return f.group == t.group && t.bank == bank;
        }
        return query.empty() ? f.group.empty() || f.group == t.group :
            lower(f.label+" "+f.key+" "+f.section+" "+readable(f.section)).find(query) != std::string::npos;
    };
    const auto staged_output = [&] {
        auto next=t.profile;
        const auto& edit=t.motors.at("Seat");
        for (int a=0;a<3;++a) if (edit.saved.activity[a]!=edit.values.activity[a]) {
            next.motors.activity[a]=edit.values.activity[a];
            next.activity[a]=100;
            if (!a) next.ship=true;
            if (a==1) next.srv=true;
        }
        next.mix=t.motor_mix;
        return next;
    };
    const auto motor_entry = hardware ? t.motors.find(t.group) : t.motors.begin();
    const auto* model = hardware ? nullptr : edtrace::FlightStickForId(t.id);
    if (stick) for (const auto& candidate : edtrace::kFlightStickModels)
        if (t.group == candidate.section) model = &candidate;
    const bool has_map = motor_entry != t.motors.end();
    unsigned pad_zones = 0;
    if (has_map) {
        pad_zones = motor_layout(app,motor_entry->second,model);
        if (staged || !compact) ImGui::SameLine(0,18*s);
    }
    const float rows_height = std::max(2*h,ImGui::GetContentRegionAvail().y - h - 6*s);
    if (ImGui::BeginChild("Levels",{0,rows_height})) {
        if (reset_scroll) ImGui::SetScrollY(0);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(7*s,6*s));
        if (audio_profile && t.bank) {
            auto p=staged_output();
            audio_events(app,p,s);
            static_cast<edtrace::seat::AudioChannel&>(t.profile)=p;
            t.profile.channels=p.channels;
        } else if (staged) {
            activity_mix(app,has_map ? &motor_entry->second : nullptr);
        } else if (ImGui::BeginTable("Levels",2,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Effect",ImGuiTableColumnFlags_WidthStretch,compact ? 1.1f : .88f);
            ImGui::TableSetupColumn("Level",ImGuiTableColumnFlags_WidthStretch,1);
            bool found = false;
            for (auto& f : t.fields) {
                if (!visible(f)) continue;
                found = true;
                int zones = has_map ? 3 : 0;
                if (model) {
                    if (model->single()) zones = model->throttle() ? 1 : 2;
                    else if (hardware && f.key != "Enabled") {
                        const auto dest = f.key.find("To");
                        const auto motor = dest == f.key.npos ? f.key : f.key.substr(dest+2);
                        zones = motor.find("Base")==0 || motor.find("Left")==0 ? 1 : 2;
                    }
                } else if (has_map) {
                    zones = pad_zones;
                    if (f.key == "MainMotors") zones &= 1;
                    if (f.key == "TriggerMotors" && (zones & 2)) zones = 2;
                }
                dial_control(f,t.keys || !query.empty(),zones,t.highlight);
            }
            ImGui::EndTable();
            if (!found) muted_wrapped("No matches. Try shield, FSD or turret.");
        }
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
    if (!staged) {
        ImGui::Checkbox("INI keys",&t.keys);
        ImGui::SameLine();
        if (ImGui::Button("Defaults")) {
            for (auto& f : t.fields) if (visible(f)) f.value = f.factory;
            if (has_map && (!stick || t.bank==0)) motor_entry->second.values.activity[t.activity] = edtrace::MotorLevels::full;
        }
        ImGui::SetItemTooltip("Reset the visible settings to their defaults");
        ImGui::SameLine();
    }
    std::vector<TuningSetting> edits;
    for (const auto& [section,edit] : t.motors)
        for (int a=0; a<3; ++a) for (int m=0; m<edit.count; ++m)
            if (edit.saved.activity[a][m] != edit.values.activity[a][m])
                edits.push_back({section,motor_key(a,m),std::to_string(edit.values.activity[a][m])});
    const bool mix_changed=t.reset_trims || (staged && t.motor_mix!=t.saved_mix);
    const bool audio_changed=audio_profile && (!(t.profile==app.current_output()) || t.profile.channels!=app.current_output().channels);
    const auto changed = edits.size() + mix_changed + audio_changed + std::count_if(t.fields.begin(),t.fields.end(),[](const Dial& f){return f.saved != f.value;});
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button("Revert changes")) {
        t.reset_trims=false;
        if (staged) t.motor_mix=t.saved_mix;
        if (seat) t.profile=app.current_output();
        for (auto& f : t.fields) f.value = f.saved;
        for (auto& [section,edit] : t.motors) edit.values = edit.saved;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!compact) {
        ImGui::AlignTextToFramePadding();
        if (staged) ImGui::TextDisabled("%s",changed ? "Unsaved changes" : "No changes");
        else ImGui::TextDisabled("%d changed",static_cast<int>(changed));
        ImGui::SameLine();
    }
    const bool ready=staged && writable && (seat ? std::all_of(app.outputs.begin(),app.outputs.end(),
        [](const auto& out){return !out.id.empty() && !out.zones.empty();}) : vr || app.details.controller.has_value());
    const char* action=ready ? "Save" : "Apply";
    const float apply = ImGui::CalcTextSize(action).x+2*ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetContentRegionAvail().x > apply) ImGui::SetCursorPosX(ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x-apply);
    ImGui::BeginDisabled(!changed || ((!staged || vr) && !writable) || app.job.valid());
    if (primary(action)) {
        if (vr) {
            edits.clear();
            edtrace::MotorBanks<4> mix{};
            const char* keys[]{"Ship","Srv","OnFoot"};
            for (int a=0;a<3;++a) {
                const auto& levels=motor_entry->second.values.activity[a];
                const bool shared=levels[0]==levels[1];
                edits.push_back({"VR",keys[a],std::to_string(shared ? levels[0] : 100)});
                std::copy_n(t.motor_mix[a].begin(),4,mix[a].begin());
                for (int m=0;m<2;++m) mix[a][m].level=shared ? 100 : levels[m];
            }
            edits.push_back({"VR","HandMix",edtrace::EncodeMix(mix)});
        } else if (seat) {
            app.current_output() = staged_output();
            if (ready) store_outputs(app);
            else app.status_line="Choose Save outputs to apply these levels in game.";
        } else if (route) {
            if (t.route<0 && add_route(app,app.routes,t.id)) t.route=app.routes.Find(t.id);
            if (t.route<0) {
                app.warning=true;
                app.status_line="This device cannot be added to the current mix.";
            } else {
                auto& row=app.routes.rows[t.route];
                row.effects={};
                row.owns_levels=true;
                row.motors={};
                if (t.reset_trims) std::fill_n(row.gain+3,5,100);
                for (int a=0;a<3;++a) {
                    row.gain[a]=100;
                    for (int m=0;m<(has_map ? motor_entry->second.count : 1);++m) {
                        row.motors[a][m]=t.motor_mix[a][m];
                        if (has_map) row.motors[a][m].level=motor_entry->second.values.activity[a][m];
                    }
                }
                app.multi=true;
                if (ready) store_controller(app);
                else app.status_line = "Device mix updated. Save selection to write your routes.";
            }
        } else {
            for (const auto& f : t.fields)
                if (f.value != f.saved)
                    edits.push_back({f.section,f.key,f.high == 2 ? hands[f.value] : std::to_string(f.value)});
        }
        if ((!staged || vr) && !edits.empty()) {
            app.run("Saving tuning…",[game=app.target.game,edits=std::move(edits)]() -> Finish {
                save_tuning(game,edits);
                const auto tag=edtrace::seat::LiveLevels::Tag(read(game/"nhoe.ini",1024*1024));
                return [tag](App& a) {
                    a.status_line="Tuning saved.";
                    a.saved(tag);
                };
            });
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    const bool block_escape = t.subpopup_open;
    t.subpopup_open = ImGui::IsPopupOpen("Motor level") || !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive() && !block_escape && !t.subpopup_open && t.search.empty())
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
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

void xbox_access_button(App& app) {
    if (!app.xbox_blocked || !ImGui::Button("Enable trigger motors")) return;
    app.run("Approve the system prompt to enable trigger motors…", []() -> Finish {
        allow_xbox_access();
        return [](App& a) {
            a.hid = hid_notice();
            a.xbox_blocked = false;
            a.controllers_scanned = false;
            a.status_line = "Trigger motors enabled.";
        };
    });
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
    heading("Audio shakers");
    shaker_guide_link();
    muted_wrapped("Match channels to your wiring, tune effects and troubleshoot weak feedback.");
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
    ImGui::BeginDisabled(app.candidates.empty());
    if (app.candidates.empty()) label = "No game detected";
    if (begin_combo("##detected", label.c_str())) {
        for (std::size_t i = 0; i < app.candidates.size(); ++i) {
            const auto& candidate = app.candidates[i];
            const bool legacy = lower(utf8(candidate.game.filename())) == "elite-dangerous-64";
            const auto description = candidate.source + " | " + (legacy ? "Legacy (unsupported) | " : "") +
                                     utf8(candidate.game);
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(legacy);
            if (combo_option(description, candidate.game == app.target.game)) {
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
    ImGui::BeginDisabled(app.update_check.valid());
    const bool channel_changed = ImGui::Checkbox("Include preview releases", &app.previews);
    if (ImGui::GetContentRegionAvail().x >= 475 * app.scale) ImGui::SameLine();
    if (ImGui::Button("Check GitHub for updates") || channel_changed) app.check_releases();
    ImGui::EndDisabled();
    if (app.update_check.valid()) muted_wrapped("Checking GitHub…");
    else if (!app.check_error.empty()) muted_wrapped(app.check_error);
    else if (app.installer_release || app.newer_mod()) {
        if (ImGui::Button("Review update")) app.show_update = true;
    } else muted_wrapped("No newer release found on this channel.");
}

std::string seat_digest(const std::wstring& path) { return digest_file(path); }

constexpr const char* seat_models[]{"Off","Next Level Racing HF8 / HF8 Pro","Razer Freyja",
    "SRS ShakeKit","SRS U-Shake6","ButtKicker Gamer PLUS / PRO","Custom audio / Dayton / Aura","Gametrix JetPad (SimShaker)"};
constexpr const char* voice_names[]{"Engines","Weapons","Mining & equipment","Hull & collisions","SRV motion",
    "SRV turret","Foot landings","Incoming hits","Boost","FSD travel","Shield hits"};

const char* channel_name(char code) {
    switch (code) {
        case 'L': return "Front left";
        case 'R': return "Front right";
        case 'C': return "Center";
        case 'W': return "Subwoofer / LFE";
        case 'B': return "Rear left";
        case 'D': return "Rear right";
        case 'M': return "Rear center";
        case 'S': return "Side left";
        case 'T': return "Side right";
        case 'F': return "Left of center";
        case 'G': return "Right of center";
        case 'O': return "Mono";
        default: return "Unlabeled";
    }
}

int audio_model(const edtrace::seat::Device& device) {
    using namespace edtrace::seat;
    auto name = lower(utf8(device.name));
    name.erase(std::remove_if(name.begin(),name.end(),[](unsigned char c){return c<'0' || (c>'9' && c<'a') || c>'z';}),name.end());
    if (name.find("buttkickergamer")!=name.npos || name.find("buttkickerplus")!=name.npos ||
        name.find("buttkickerpro")!=name.npos || name=="buttkicker") return ButtKicker;
    if (name.find("ushake6")!=name.npos) return UShake6;
    if (name.find("shakekit")!=name.npos) return ShakeKit;
    return Custom;
}

void set_locations(edtrace::seat::Profile& p, std::string locations) {
    const auto previous=p.zones;
    locations.resize(p.zones.size(),'0');
    p.locations=std::move(locations);
    for (size_t i=0;i<p.zones.size();++i) {
        p.zones[i]="XPBAPPBBPP"[p.locations[i]-'0'];
        if (p.zones[i]=='X') p.channels[i].reset();
    }
    update_seat_groups(p,previous);
}

void audio_presets(edtrace::seat::Profile& p, const std::string& display_layout) {
    const auto count=p.zones.size();
    const auto lfe=display_layout.find('W');
    if (!begin_combo("##preset","Apply a preset")) return;
    auto preset=[&](const char* name,std::string locations) {
        if (locations.size()<=count && combo_option(name,false)) {
            if (p.layout.empty() && display_layout.size() == count) p.layout = display_layout;
            set_locations(p,std::move(locations));
            p.events=edtrace::seat::Profile{}.events;
            p.damage=false;
        }
    };
    preset("All off", "");
    if (count==display_layout.size() && count>=4) {
        for (int model : {edtrace::seat::ShakeKit,edtrace::seat::UShake6}) {
            auto locations=edtrace::seat::SrsLocations(model,display_layout);
            if (std::count_if(locations.begin(),locations.end(),[](char c){return c!='0';}) ==
                (model==edtrace::seat::ShakeKit ? 4 : 6)) preset(seat_models[model],locations);
        }
    }
    preset("Single shaker", "1");
    preset("Stereo left / right", "45");
    preset("Seat pan / back", "12");
    if (lfe<count) preset("Subwoofer / LFE only",std::string(lfe,'0')+"3");
    if (count>=4) {
        const auto fl=display_layout.find('L');
        const auto fr=display_layout.find('R');
        const auto left=display_layout.find('B')<count ? display_layout.find('B') : display_layout.find('S');
        const auto right=display_layout.find('D')<count ? display_layout.find('D') : display_layout.find('T');
        if (left<count && right<count && fl<count && fr<count) {
            std::string corners(count,'0');
            corners[fl]='8'; corners[fr]='9';
            corners[left]='6'; corners[right]='7';
            preset("Four corners",corners);
        } else if (count==4) preset("Four corners","8967");
    }
    if (count>=4) preset("Full surround",std::string(count,'3'));
    ImGui::EndCombo();
}

void flight_tones(edtrace::seat::AudioChannel& p) {
    p.tones={30,55,46,35,38,56,28,65,40,25,65};
    p.sweep=55;
}

template<class Edit>
void audio_response(edtrace::seat::AudioResponse& r,float scale,const Edit& edit) {
    constexpr const char* curves[]{"Linear","Balanced","Enhanced","Custom"};
    if (begin_combo("Response curve",curves[r.curve])) {
        for (int i=0;i<4;++i) if (combo_option(curves[i],i==r.curve)) {
            r.curve=i;
            edit([&](auto& c){
                c.response.curve=i;
                if (i!=3) c.response.custom=edtrace::seat::AudioResponse{}.custom;
            });
        }
        ImGui::EndCombo();
    }
    if (ImGui::GetContentRegionAvail().x>390*scale) ImGui::SameLine();
    if (ImGui::Button("Reset advanced tuning")) {
        r={};
        edit([](auto& c){ c.response={}; });
    }
    if (r.curve==3) {
        ImGui::SetNextItemWidth(165*scale);
        if (ImGui::SliderInt("Weak signal gain",&r.custom,100,400,"%d%%",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
            edit([&](auto& c){ c.response.custom=r.custom; });
    }
    ImGui::SetNextItemWidth(165*scale);
    if (ImGui::SliderInt("Minimum active strength",&r.minimum,0,30,"%d%%",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
        edit([&](auto& c){ c.response.minimum=r.minimum; });
    ImGui::SetItemTooltip("Percentage of the selected strength. Fades below 2%% input taper to silence.");
    const float w=ImGui::GetContentRegionAvail().x, h=64*scale;
    const auto pos=ImGui::GetCursorScreenPos();
    auto* draw=ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos,{pos.x+w,pos.y+h},ImGui::GetColorU32(background),4*scale);
    draw->AddLine({pos.x,pos.y+h},{pos.x+w,pos.y},ImGui::GetColorU32(line),2*scale);
    auto base=r;
    base.amplification.fill(100);
    for (int i=0;i<=100;++i)
        draw->PathLineTo({pos.x+w*i*.01f,pos.y+h*(1-base.Apply(i*.01f,0))});
    draw->PathStroke(ImGui::GetColorU32(blue),0,2*scale);
    ImGui::Dummy({w,h});
    ImGui::TextColored(blue,"10%% input gives %.1f%% of selected strength",base.Apply(.1f,0)*100);
    muted_wrapped("The graph shows the curve and minimum without effect amplification or activity levels.");
}

void audio_events(App& app,edtrace::seat::Profile& p,float scale) {
    using namespace edtrace::seat;
    auto& t=app.tuning;
    if (!t.motor_mask) return;
    auto selected=p.Channel(t.motor);
    const auto edit=[&](auto change) {
        for (int m=0;m<8;++m) if ((t.motor_mask&(1u<<m)) && (t.all || m==t.motor)) {
            auto next=p.Channel(m);
            change(next);
            if (next==static_cast<const AudioChannel&>(p)) p.channels[m].reset();
            else p.channels[m]=next;
        }
        // Keep uniform tuning on the device, including single-shaker outputs.
        const auto& common=p.Channel(t.motor);
        for (int m=0;m<8;++m)
            if ((t.motor_mask&(1u<<m)) && !(p.Channel(m)==common)) return;
        static_cast<AudioChannel&>(p)=common;
        p.channels={};
    };
    const bool advanced=t.bank==2;
    if (advanced) audio_response(selected.response,scale,edit);
    else {
        muted_wrapped("Drag a tone fully left to follow the base tone.");
        ImGui::SetNextItemWidth(160*scale);
        if (ImGui::SliderInt("Base tone",&selected.hz,25,80,"%d Hz",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
            edit([&](auto& c){ c.hz=selected.hz; });
        if (ImGui::Button("Use base for every effect")) edit([](auto& c){ c.tones={}; c.sweep=0; });
        ImGui::SameLine();
        if (ImGui::Button("Flight tones")) edit(flight_tones);
        selected=p.Channel(t.motor);
    }
    auto& preview=app.tuning.preview;
    constexpr const char* examples[]{"Full strength","Typical gameplay","Weak signal"};
    if (begin_combo("Preview input",examples[preview])) {
        for (int i=0;i<3;++i) if (combo_option(examples[i],preview==i)) preview=i;
        ImGui::EndCombo();
    }
    const bool solo=!t.all && (t.motor_mask & (t.motor_mask-1));
    muted_wrapped(solo ? "Play previews this effect on the selected channel only." :
                         "Play previews this effect on all assigned channels that receive it.");
    if (!ImGui::BeginTable("Frequencies",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Effect",ImGuiTableColumnFlags_WidthStretch,1.2f);
    ImGui::TableSetupColumn(advanced ? "Amplification" : "Tone",ImGuiTableColumnFlags_WidthStretch,1.f);
    ImGui::TableSetupColumn("Preview",ImGuiTableColumnFlags_WidthFixed,ImGui::CalcTextSize("Play 100%").x+2*ImGui::GetStyle().FramePadding.x);
    ImGui::TableHeadersRow();
    for (int i : {0,8,9,1,2,3,10,4,5,6,7}) {
        ImGui::PushID(i);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        wrapped(voice_names[i]);
        ImGui::TableNextColumn();
        int tone=selected.tones[i] ? selected.tones[i] : 24;
        ImGui::SetNextItemWidth(-1);
        if (advanced) {
            int& amp=selected.response.amplification[i];
            if (ImGui::SliderInt("##amp",&amp,100,300,"%d%%",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
                edit([&](auto& c){ c.response.amplification[i]=amp; });
        } else if (ImGui::SliderInt("##tone",&tone,24,80,tone==24 ? ("Base "+std::to_string(selected.hz)+" Hz").c_str() : "%d Hz",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
            edit([&](auto& c){ c.tones[i]=tone==24 ? 0 : tone; });
        if (!advanced && i==9) {
            int end=selected.sweep ? selected.sweep : 24;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderInt("##sweep",&end,24,80,end==24 ? "No sweep" : "To %d Hz",ImGuiSliderFlags_AlwaysClamp) || ImGui::IsItemClicked())
                edit([&](auto& c){ c.sweep=end==24 ? 0 : end; });
            ImGui::SetItemTooltip("Sweep to this frequency over two seconds while FSD travel is active.");
        }
        ImGui::TableNextColumn();
        const int sample=i+preview*voices;
        const int request=sample+(solo ? preview_count : 0);
        const auto label="Play "+std::to_string(PreviewPercent(sample))+"%";
        ImGui::BeginDisabled(app.job.valid() || p.id.empty() || !p.Peak(PreviewRequest(request,t.motor),PreviewMode(request)));
        if (ImGui::Button(label.c_str())) motor_sample(app,{},t.motor,100,p,request);
        ImGui::SetItemTooltip("Preview using the current channel settings. Save first while playing Elite.");
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void seat_section(App& app,bool audio_tab) {
    using namespace edtrace::seat;
    const float s=app.scale;
    const auto visible=[&](int model){ return audio_tab ? IsAudio(model) : model<=UShake6 || model==JetPad; };
    heading(audio_tab ? "Audio shakers" : "Haptic seats");
    if (audio_tab) {
        ImGui::SameLine(0,18*s);
        shaker_guide_link();
    }
    muted_wrapped(audio_tab ? "Mix game events into selected playback channels. SRS seats share their settings with Haptic seats."
                            : "Choose a seat to preview its motors. SRS seats also appear under Audio shakers.");
    ImGui::BeginDisabled(app.job.valid());
    ImGui::BeginDisabled(app.outputs.size() >= kMaxOutputs);
    if (ImGui::Button("+ Add output")) ImGui::OpenPopup("Choose hardware");
    if (app.outputs.size() >= kMaxOutputs) ImGui::SetItemTooltip("Up to %zu simultaneous outputs are supported.", kMaxOutputs);
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("Choose hardware")) {
        for (int i=HF8; i<=JetPad; ++i) {
            if (!visible(i)) continue;
#ifndef _WIN32
            if (i==Freyja) continue;
#endif
            if (combo_option(seat_models[i],false)) {
                app.output=app.outputs.size();
                auto& p=app.outputs.emplace_back();
                p.model=i;
                if (IsAudio(i)) { p.gain=5; flight_tones(p); }
                update_seat_groups(p);
                app.seats_scanned=false;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool valid=std::all_of(app.outputs.begin(),app.outputs.end(),[](const Profile& p){return !p.id.empty() && !p.zones.empty();});
    const bool live_target=app.details.live && app.path==utf8(app.target.game);
    const bool writable=live_target && app.details.has_config;
    const std::string encoded_outputs = valid ? EncodeOutputs(app.outputs) : std::string{};
    const std::string minimum = valid ? seat_minimum_version(encoded_outputs,app.details.status.shaker_response) : std::string{};
    const bool needs_upgrade = !minimum.empty() &&
        (!app.details.status.receipt || parse_version(app.details.status.version) < parse_version(minimum));
    ImGui::BeginDisabled(!valid || !live_target);
    if (primary("Save outputs")) {
        store_outputs(app);
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(encoded_outputs==EncodeOutputs(app.details.outputs) && !app.pending_seat);
    if (ImGui::Button("Revert changes")) {
        app.outputs=app.details.outputs;
        app.pending_seat.reset();
        app.output=0;
        app.seats_scanned=false;
    }
    ImGui::EndDisabled();
    if (ImGui::GetContentRegionAvail().x>295*s) {
        ImGui::SameLine();
        ImGui::TextDisabled("%zu %s across both tabs",app.outputs.size(),app.outputs.size()==1 ? "output" : "outputs");
    }
    if (!valid) muted_wrapped("Choose a device for each output or remove unused rows before saving.");
    else if (!live_target) muted_wrapped("Confirm the game folder in Installation to save outputs.");
    else if (needs_upgrade) muted_wrapped("Save now to apply these outputs when you install version " + minimum + " or newer.");
    else if (!writable) muted_wrapped("These outputs will be saved when you install the mod.");
    else if (encoded_outputs!=EncodeOutputs(app.details.outputs)) ImGui::TextColored(amber,"Unsaved changes on the output tabs");
    else muted_wrapped("Save levels while playing. Close Elite and its launcher to change devices or channel routing.");
    size_t first=app.outputs.size();
    for (size_t i=0;i<app.outputs.size();++i) {
        auto& row=app.outputs[i];
        if (!visible(row.model)) continue;
        if (first==app.outputs.size()) first=i;
        if (app.output>=app.outputs.size() || !visible(app.outputs[app.output].model)) {
            app.output=first;
            app.seats_scanned=false;
        }
        ImGui::PushID(static_cast<int>(i));
        ImGui::Checkbox("Mute",&row.muted);
        ImGui::SameLine();
        const auto found=app.output_names.find(row.id);
        const std::string title=found==app.output_names.end() ? seat_models[row.model] : found->second;
        const std::string label=std::to_string(i+1)+"    "+std::to_string(row.gain)+"%     "+title;
        ImGui::PushStyleColor(ImGuiCol_Header,ImVec4(.14f,.27f,.36f,1.f));
        if (ImGui::Selectable(label.c_str(),app.output==i,0,{0,ImGui::GetFrameHeight()})) {
            app.output=i;
            app.seats_scanned=false;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",title.c_str());
        ImGui::PopStyleColor();
        if (audio_tab && !row.id.empty()) {
            unsigned mask=0;
            for (size_t c=0;c<row.zones.size();++c) if (row.zones[c]!='X') mask|=row.events[c];
            std::string assigned;
            for (int v=0;v<voices;++v) if (mask&(1u<<v)) assigned+=(assigned.empty() ? "" : ", ")+std::string(voice_names[v]);
            wrapped(assigned.empty() ? "No effects assigned" : mask==all_events ? "All effects assigned" : assigned);
        }
        for (const auto& level:app.levels.outputs) if (!row.id.empty() && level.id==LiveLevels::Tag(row.id)) {
            std::string label=level.connected ? "Live" : "Offline";
            for (int v=0;v<voices;++v) if (level.effects&(1u<<v)) label+="  "+std::string(voice_names[v]);
            ImGui::ProgressBar(level.connected ? std::min(1.f,level.peak/1000.f) : 0.f,{-1,18*s},label.c_str());
            ImGui::SetItemTooltip("Requested peak over five game polls. Endpoint %u",level.id);
            break;
        }
        ImGui::PopID();
    }
    if (first==app.outputs.size()) {
        ImGui::Spacing();
        muted_wrapped(audio_tab ? "Add an output to assign a subwoofer, stereo pair or multichannel rig." :
                               "Add an output to configure a connected seat.");
        ImGui::EndDisabled();
        return;
    }
    ImGui::Separator();
    auto& p=app.outputs[app.output];
    const bool audio=IsAudio(p.model);
    const bool jet=p.model==JetPad;
    const bool shaker=p.model==ButtKicker || p.model==Custom;
    ImGui::PushID(static_cast<int>(app.output));
    if (ImGui::Button("Remove output")) {
        app.outputs.erase(app.outputs.begin()+app.output);
        if (app.output >= app.outputs.size()) app.output = app.outputs.empty() ? 0 : app.outputs.size() - 1;
        app.seats_scanned=false;
        ImGui::PopID();
        ImGui::EndDisabled();
        return;
    }
    ImGui::SameLine();
    const bool refresh=ImGui::Button("Refresh outputs");
    if (audio) {
        if (ImGui::Checkbox("Allow shared playback, including the default device",&p.shared)) {
            if (!p.id.empty()) {
                const auto positions=srs_positions(p,output_layout(app,p));
                if (!positions.empty()) remap_srs_levels(p,positions,srs_preview(p.model));
                else { p.motors={}; p.mix={}; p.channels={}; p.damage=false; }
            }
            p.id.clear(); p.zones.clear(); p.layout.clear(); p.locations.clear();
            if (p.shared) p.gain=5;
            app.seats_scanned=false;
        }
        if (p.shared) muted_wrapped("Speakers and headphones can play these tones. Start low and enable only the intended channels. Game audio is unchanged.");
        else muted_wrapped("Use a dedicated output. The system default is hidden. Start with the amplifier low.");
    } else if (p.model==HF8) muted_wrapped("Use wired USB and PC mode. Close HFS and SimHub before testing.");
    else if (jet) muted_wrapped("Use USB mode and close SimShaker and SimHub. Eight motors share six zones. Each seat pan pair moves together.");
    else muted_wrapped("Freyja requires Windows, Razer Synapse and the SimHub 9.13.13 Sensa provider.");
    if ((refresh || !app.seats_scanned) && !app.job.valid()) {
        app.seats.clear();
        app.seats_scanned=true;
        app.run("Checking outputs…",[model=p.model,shared=p.shared,versions=app.device_versions()]() -> Finish {
            AudioScan scan;
            auto found=Devices(model,seat_digest,shared,&scan);
            if (IsAudio(model)) {
                const bool detailed=detailed_device_logging();
                log_audio("audio-scan available="+std::to_string(found.size())+" shared="+std::to_string(shared)+
                          (scan.error.empty() ? "" : " error="+scan.error),versions);
                for (const auto& e:scan.entries) {
                    if (!detailed && e.details.find(" rejected=")==std::string::npos) continue;
                    auto name=detailed ? utf8(e.name) : std::string{};
                    std::replace_if(name.begin(),name.end(),[](unsigned char c){return c<32;},' ');
                    log_audio("audio-output"+e.details+(detailed ? " name="+name.substr(0,256) : ""),versions);
                }
            }
            return [found=std::move(found),error=std::move(scan.error)](App& a) mutable {
                a.seats=std::move(found);
                for (const auto& d:a.seats) a.output_names[d.id]=utf8(d.name);
                if (!error.empty()) { a.warning=true; a.status_line=error; return; }
                a.status_line=a.seats.empty() ? "No compatible output found. Check your connection and refresh." : "Output scan complete.";
            };
        });
    }
    const auto match=std::find_if(app.seats.begin(),app.seats.end(),[&](const auto& d){return p.Matches(d);});
    bool selected=match!=app.seats.end();
    int detected=audio && selected ? audio_model(*match) : Custom;
    std::string display_layout = !p.layout.empty() ? p.layout : (selected ? match->layout : std::string{});
    std::string preview=selected ? utf8(match->name) : p.id.empty() ? "Choose an output" : "Offline or layout changed";
    if (begin_combo("##device",preview.c_str())) {
        for (const auto& d:app.seats) {
            const bool taken=std::any_of(app.outputs.begin(),app.outputs.end(),[&](const auto& other){return &other!=&p && other.id==d.id;});
            const int suggested=audio ? audio_model(d) : Custom;
            const auto hint=suggested==Custom ? std::string{} : suggested==p.model ? "  ·  Recommended" :
                std::string("  ·  Suggested profile: ")+seat_models[suggested];
            const auto label=utf8(d.name)+hint+"  ·  "+std::to_string(d.channels)+(jet ? " zones" : " ch")+(d.primary ? "  ·  Default" : "")+(taken ? "  ·  In use" : "")+"##"+d.id;
            ImGui::BeginDisabled(taken);
            if (combo_option(label,p.Matches(d)) && !p.Matches(d)) {
                const bool reordered=audio && reorder_channels(p,d);
                if (!reordered) {
                    const bool replacing=!p.id.empty();
                    if (replacing) { p.motors={}; p.mix={}; p.channels={}; p.damage=false; }
                    else if (p.model==ShakeKit || p.model==UShake6)
                        remap_srs_levels(p,srs_preview(p.model),SrsLocations(p.model,d.layout));
                    p.id=d.id; p.layout=d.layout; p.locations.clear();
                    p.events=Profile{}.events;
                    p.zones=p.model==HF8 ? "PPPPBBBB" : (p.model==Freyja || jet) ? "PPBBBB" :
                        !p.shared && p.model==ButtKicker ? "PXXXXXXX" : "XXXXXXXX";
                    p.zones.resize(d.channels);
                    if (!p.shared && (p.model==ShakeKit || p.model==UShake6))
                        set_locations(p,SrsLocations(p.model,p.layout));
                    else if (replacing) update_seat_groups(p);
                    if (seat_mask(p)!=3) p.damage=false;
                }
                display_layout=p.layout;
                detected=suggested;
                selected=true;
                app.status_line=reordered ? "Kept channel settings by speaker position. Test before saving." : p.shared
                    ? "All channels start off for safety. Pick a preset or assign channels below, and test at low strength."
                    : audio ? "Check channel assignments and test at low strength before saving." : "Seat selected.";
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    if (detected!=Custom && detected!=p.model && visible(detected) && !p.shared) {
        const auto label=std::string("Use ")+seat_models[detected]+" profile";
        if (ImGui::GetItemRectMax().x+ImGui::CalcTextSize(label.c_str()).x+40*s <
            ImGui::GetWindowPos().x+ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
        if (ImGui::Button(label.c_str())) {
            p.model=detected;
            if (p.layout.empty() && display_layout.size()==p.zones.size()) p.layout=display_layout;
            set_locations(p,detected==ButtKicker ? "1" : SrsLocations(p.model,display_layout));
            if (seat_mask(p)==1) p.damage=false;
        }
        ImGui::SetItemTooltip("Replace channel locations with the suggested layout for this output.");
    }
    if (audio && selected && !p.zones.empty() && (p.model==ShakeKit || p.model==UShake6)) {
        const auto mapped=SrsLocations(p.model,display_layout);
        if (std::count_if(mapped.begin(),mapped.end(),[](char c){return c!='0';}) < (p.model==ShakeKit ? 4 : 6)) {
            ImGui::PushStyleColor(ImGuiCol_Text,amber);
            wrapped(std::string(seat_models[p.model])+(display_layout.size()<=2 ?
                " needs surround sound. Check the selected device or enable 5.1 and refresh." :
                " is missing speaker positions. Check the layout or map each channel manually."));
            ImGui::PopStyleColor();
        } else if (!p.shared && p.locations.empty())
            muted_wrapped("Check older channel assignments. Apply the matching SRS preset below to restore the recommended layout.");
    }
    ImGui::BeginDisabled(shaker && (p.id.empty() || p.zones.empty()));
    if (gear("Tune motor levels and effects",shaker ? "Shaker tuning" : jet ? "Zone tuning" : "Motor tuning"))
        open_tuning(app,Tune::Seat,seat_models[p.model]);
    ImGui::EndDisabled();
    if (ImGui::GetContentRegionAvail().x>520*s) ImGui::SameLine();
    ImGui::SetNextItemWidth(std::min(245*s,ImGui::GetContentRegionAvail().x-ImGui::CalcTextSize("Overall strength").x-12*s));
    ImGui::SliderInt("Overall strength",&p.gain,1,60,"%d%%",ImGuiSliderFlags_AlwaysClamp);
    if (!p.zones.empty()) {
        ImGui::SeparatorText(audio ? "Channel routing" : jet ? "Zone assignment" : "Motor assignment");
        if (audio) {
            audio_presets(p, display_layout);
            bool enabled=false;
            for (size_t i=0;i<p.zones.size();++i)
                enabled |= p.zones[i]!='X';
            if (ImGui::GetContentRegionAvail().x>620*s) ImGui::SameLine();
            ImGui::BeginDisabled(!enabled || !selected || p.muted || app.job.valid());
            if (ImGui::Button("Identify channels")) {
                app.run("Starting channel check…",[p,versions=app.device_versions(),&current=app.identifying]() -> Finish {
                    int previous=0;
                    for (size_t i=0;i<p.zones.size();++i) {
                        if (p.zones[i]=='X') continue;
                        require_game_stopped(GameCheck::TestPulse);
                        const int channel=static_cast<int>(i)+1;
                        if (!current.compare_exchange_strong(previous,channel)) break;
                        previous=channel;
                        auto test=p;
                        test.gain=std::min(p.gain,5);
                        const bool ok=Output{}.Test(test,static_cast<int>(i),seat_digest);
                        log_audio(std::string(ok ? "audio-test-sent" : "audio-test-failed")+" channel="+std::to_string(channel),versions);
                        if (!ok) throw std::runtime_error("Channel "+std::to_string(channel)+" unavailable. Refresh outputs and check the layout.");
                        for (int step=0;step<8 && current>0;++step) std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    }
                    const bool stopped=current<0;
                    return [stopped](App& a){a.status_line=stopped ? "Channel check stopped." : "Channel check complete.";};
                });
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Pulse assigned channels in order at up to 5%% strength. Disabled channels stay silent.");
            if (p.zones.find_first_not_of('X')==p.zones.npos)
                muted_wrapped("All channels are off. Assign a location to enable a channel.");
            else muted_wrapped("Amber follows the seat pan. Blue follows the back. Both zones receive vehicle effects.");
        }
        const char* roles[]{"Off","Seat pan","Back","Both","Left seat","Right seat","Left back","Right back","Left footwell","Right footwell"};
        constexpr const char* hf[]{"Right thigh","Left thigh","Right seat","Left seat","Right back","Left back","Right shoulder","Left shoulder"};
        constexpr const char* rz[]{"Right leg","Left leg","Right waist","Left waist","Right shoulder","Left shoulder"};
        const bool wide=ImGui::GetContentRegionAvail().x>650*s;
        const bool table=wide && ImGui::BeginTable("Output map",audio ? 4 : 3,ImGuiTableFlags_RowBg);
        const float pad_x = 2 * ImGui::GetStyle().FramePadding.x;
        if (table) {
            ImGui::TableSetupColumn(audio ? "Playback channel" : jet ? "Zone" : "Motor",ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Location",ImGuiTableColumnFlags_WidthFixed,combo_width(audio ? "Right footwell" : "Seat pan")+6*s);
            if (audio) {
                ImGui::TableSetupColumn("Effects",ImGuiTableColumnFlags_WidthFixed,std::max(110*s,ImGui::CalcTextSize("All effects").x+pad_x+8*s));
            }
            ImGui::TableSetupColumn("Pulse",ImGuiTableColumnFlags_WidthFixed,std::max(78*s,ImGui::CalcTextSize("Test").x+pad_x+8*s));
            ImGui::TableHeadersRow();
        }
        for (int i=0;i<static_cast<int>(p.zones.size());++i) {
            ImGui::PushID(i);
            if (table) ImGui::TableNextColumn();
            const auto pos=ImGui::GetCursorScreenPos();
            const auto z=p.zones[i];
            auto* draw=ImGui::GetWindowDrawList();
            for (int j=0;j<2;++j) {
                const bool on=z=='A'||z==(j ? 'B':'P');
                draw->AddCircleFilled({pos.x+(5+j*12)*s,pos.y+ImGui::GetFrameHeight()*.5f},4*s,
                                      ImGui::GetColorU32(on ? j ? blue : amber : line));
            }
            ImGui::Dummy({25*s,ImGui::GetFrameHeight()});
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            const char layout_code = i < static_cast<int>(display_layout.size()) ? display_layout[i] : 'Z';
            const char* label=audio ? channel_name(layout_code) :
                p.model==HF8 ? hf[i] : jet ? jet_zones[i] : i<6 ? rz[i] : "Motor";
            if (audio && app.identifying==i+1) ImGui::TextColored(amber,"%d   %s",i+1,label);
            else ImGui::Text("%d   %s",i+1,label);
            if (table) ImGui::TableNextColumn();
            const bool has_locations = audio && p.locations.size() == p.zones.size() &&
                                       p.locations[i] >= '0' && p.locations[i] <= '9';
            const auto fallback_role = std::string_view("XPBA").find(z);
            int role = has_locations ? (p.locations[i] - '0') :
                       (fallback_role == std::string_view::npos ? 0 : static_cast<int>(fallback_role));
            ImGui::SetNextItemWidth(combo_width(audio ? "Right footwell" : "Seat pan"));
            if (ImGui::Combo("##location",&role,roles,audio ? 10 : 4)) {
                const auto previous=seat_mask(p);
                const auto old_zones=p.zones;
                p.zones[i]="XPBAPPBBPP"[role];
                if (!role) p.channels[i].reset();
                update_seat_groups(p,old_zones);
                if (audio) {
                    if (p.layout.empty() && display_layout.size() == p.zones.size()) p.layout = display_layout;
                    if (p.locations.size() != p.zones.size()) {
                        p.locations.clear();
                        for (char zone : p.zones) {
                            const auto idx = std::string_view("XPBA").find(zone);
                            p.locations += static_cast<char>('0' + (idx == std::string_view::npos ? 0 : idx));
                        }
                    }
                    p.locations[i]=static_cast<char>('0'+role);
                }
                if (previous!=1 && seat_mask(p)==1) p.damage=false;
            }
            if (audio) {
                if (table) ImGui::TableNextColumn(); else ImGui::SameLine();
                if (ImGui::Button(p.events[i]==all_events ? "All effects" : p.events[i] ? "Filtered" : "None"))
                    ImGui::OpenPopup("Effects");
                if (ImGui::BeginPopup("Effects")) {
                    ImGui::TextColored(blue,"Channel %d",i+1);
                    if (ImGui::Button("All")) p.events[i]=all_events;
                    ImGui::SameLine();
                    if (ImGui::Button("None")) p.events[i]=0;
                    for (int j=0;j<voices;++j) {
                        bool enabled=p.events[i] & (1<<j);
                        if (ImGui::Checkbox(voice_names[j],&enabled)) p.events[i]^=1<<j;
                    }
                    ImGui::EndPopup();
                }
            }
            if (table) ImGui::TableNextColumn(); else ImGui::SameLine();
            ImGui::BeginDisabled(!selected || p.muted || p.zones[i]=='X');
            if (ImGui::Button("Test")) {
                auto test=p;
                if (audio) test.gain=std::min(p.gain,5);
                app.run("Sending a short pulse…",[profile=test,i]() -> Finish {
                    require_game_stopped(GameCheck::TestPulse);
                    if (!Output{}.Test(profile,i,seat_digest))
                        throw std::runtime_error("Output unavailable. Check the connection and refresh.");
                    return [](App& a) { a.status_line="Test pulse sent. Check where you felt it before saving."; };
                });
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (table) ImGui::EndTable();
    }
    ImGui::PopID();
    ImGui::EndDisabled();
}

std::map<std::string,std::string> remember_controllers(const std::vector<edtrace::ControllerChoice>& found) {
    std::map<std::string,std::string> names;
    try {
        const auto file=config_directory()/"controller-names.json";
        const auto saved=Json::parse(read_if_exists(file,1024*1024).value_or("{}"),nullptr,false);
        if (saved.is_object()) for (const auto& [id,name]:saved.items())
            if (name.is_string() && !name.get_ref<const std::string&>().empty()) names[id]=name.get<std::string>();
        bool changed=false;
        for (const auto& c:found) {
            if (c.name.empty() || edtrace::FlightStickForId(c.id)) continue;
            auto& name=names[lower(c.id)];
            if (name!=c.name) { name=c.name; changed=true; }
        }
        if (changed) {
            fs::create_directories(file.parent_path());
            atomic_write(file,Json(names).dump(),false,true,true);
        }
    } catch (const std::exception&) {
        // An unavailable name cache must not prevent device discovery.
    }
    return names;
}

void controller_section(App& app) {
    heading("Controller output");
    const auto* profile = &app.controller_id;
#ifndef _WIN32
    if (!edtrace::IsLinuxControllerId(*profile) || !edtrace::FlightStickForId(*profile)) {
        profile = nullptr;
        for (const auto& c : app.controllers)
            if (edtrace::FlightStickForId(c.id)) { profile = &c.id; break; }
    }
#endif
    if (profile) {
        if (ImGui::GetContentRegionAvail().x > 380*app.scale) ImGui::SameLine();
        ImGui::BeginDisabled(app.job.valid());
        if (ImGui::Button("Hardware profiles"))
            open_tuning(app,Tune::Hardware,"Shared by model  ·  Flight controls and force feedback",*profile);
        ImGui::EndDisabled();
    }
    ImGui::PushID("VR");
    ImGui::BeginDisabled(app.job.valid());
    const bool writable=app.details.live && app.details.has_config && app.path==utf8(app.target.game);
    const bool vr_upgrade=!app.details.status.receipt || parse_version(app.details.status.version)<parse_version("0.20.0");
    ImGui::BeginDisabled(!writable || vr_upgrade);
    bool enabled=app.details.vr_haptics;
    if (ImGui::Checkbox("Enable VR haptics",&enabled)) {
        app.run("Saving VR haptics…",[game=app.target.game,enabled]() -> Finish {
            save_tuning(game,{{"VR","EnableHaptics",enabled ? "1" : "0"}});
            const auto tag=edtrace::seat::LiveLevels::Tag(read(game/"nhoe.ini",1024*1024));
            return [enabled,tag](App& a) {
                a.details.vr_haptics=enabled;
                a.status_line=enabled ? "VR haptics enabled." : "VR haptics muted.";
                a.saved(tag);
            };
        });
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (gear("Tune VR hands, triggers and effects")) open_tuning(app,Tune::VR,"VR controllers  ·  Hands and triggers");
    ImGui::EndDisabled();
    ImGui::PopID();
    muted_wrapped(!writable || vr_upgrade ? "Select a game folder with NHOE 0.20.0 or newer to control VR haptics." :
        "Saves immediately for both hands in OpenXR, SteamVR and Meta. Other outputs stay unchanged.");
    auto refresh = [&] {
        app.controllers_scanned = true;
        app.detailed_logging = detailed_device_logging();
        app.run("Detecting connected game controllers…",
                [file = app.package, hash = app.package_hash, versions = app.device_versions(), target = app.target]() -> Finish {
            auto slots = steam_virtual_slots(find_diagnostics(target), target.game);
            std::vector<edtrace::ControllerChoice> found;
            std::string scan_error;
            try { found = controllers(file, hash, versions); }
            catch (const std::exception& e) { scan_error = e.what(); }
            auto names=remember_controllers(found);
            return [found = std::move(found), names = std::move(names), notice = hid_notice(), blocked = xbox_access_blocked(),
                    slots = std::move(slots), scan_error](App& a) mutable {
                a.hid = notice;
                a.xbox_blocked = blocked;
                a.controllers = std::move(found);
                a.controller_names = std::move(names);
                a.steam_slots = std::move(slots);
                if (!scan_error.empty()) {
                    a.warning = true;
                    a.status_line = scan_error;
                } else if (a.controllers.empty() && !a.steam_slots.empty()) {
                    a.status_line = "Elite sees Steam Input. No direct outputs available for installer testing.";
                } else if (a.controllers.empty()) {
                    a.status_line = "Connect a controller with vibration support, then choose Refresh.";
                } else {
                    a.status_line = "Choose Test to send a short vibration to a connected device.";
                }
            };
        });
    };
    if (!app.job.valid() && !app.controllers_scanned) refresh();

    const auto label = [&](const edtrace::ControllerChoice& choice) {
        const auto kind_tag = [](const edtrace::ControllerChoice& c) -> int {
            if (c.motors & edtrace::kControllerMotorFfb) {
                if (edtrace::IsDirectInputFfbId(c.id)) return 1;
                if (edtrace::IsGameInputFfbId(c.id)) return 2;
                return 3;
            }
            return c.motors ? 4 : 0;
        };
        const int my_tag = kind_tag(choice);
        auto name = choice.name;
        const auto same = [&](const auto& c) { return c.name == choice.name && kind_tag(c) == my_tag; };
        if (std::count_if(app.controllers.begin(), app.controllers.end(), same) > 1) {
            const auto it = std::find_if(app.controllers.begin(), app.controllers.end(), [&](const auto& c) { return c.id == choice.id; });
            name += " #" + std::to_string(1 + std::count_if(app.controllers.begin(), it, same));
        }
        if (choice.motors & edtrace::kControllerMotorFfb) {
            if (edtrace::IsDirectInputFfbId(choice.id)) return name + " (DirectInput FFB)";
            if (edtrace::IsGameInputFfbId(choice.id)) return name + " (GameInput FFB)";
            return name + " (Force Feedback)";
        }
        if (!choice.motors) return name;
        unsigned count = 0;
        for (unsigned motor : {1u, 2u, 4u, 8u}) count += (choice.motors & motor) != 0;
        return name + " (" + std::to_string(count) + (count == 1 ? " motor)" : " motors)");
    };
    const auto find_choice = [&] {
        return std::find_if(app.controllers.begin(), app.controllers.end(), [&](const auto& choice) {
            return choice.id == app.controller_id;
        });
    };
    const auto selected = find_choice();
    const auto offline_label = [&](const std::string& id) -> std::string {
        if (const auto* model=edtrace::FlightStickForId(id)) return "Offline - " + std::string(model->name);
        const auto saved=app.controller_names.find(lower(id));
        if (saved!=app.controller_names.end()) return "Offline - " + saved->second;
        return id.size()>14 ? "Offline - " + id.substr(0,8) + "..." + id.substr(id.size()-6) : "Saved controller (unavailable)";
    };
    constexpr char automatic[] = "Automatic (primary gamepad)";
    const auto current = app.controller_id == "auto" ? automatic :
        (selected != app.controllers.end() ? label(*selected) : offline_label(app.controller_id));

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
    if (ImGui::RadioButton("One device", !app.multi)) app.multi = false;
    if (ImGui::GetContentRegionAvail().x >= 390 * app.scale) ImGui::SameLine();
    if (ImGui::RadioButton("Multiple devices (experimental)", app.multi)) {
        app.multi = true;
        if (!app.routes.count) add_route(app,app.routes,app.controller_id);
    }
    const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetContentRegionAvail().x >= 510 * app.scale) ImGui::SameLine(right - 90 * app.scale);
    if (ImGui::Button("Refresh")) refresh();
    if (app.multi) {
        ImGui::BeginDisabled(!app.pending_controller && app.details.controller==app.routes.Encode());
        if (ImGui::Button("Revert changes")) {
            app.controller_id=app.details.controller.value_or("auto");
            app.multi=app.routes.Parse(app.controller_id);
            if (app.multi) app.controller_id="auto";
            app.pending_controller.reset();
            app.pending_viper_group=false;
        }
        ImGui::EndDisabled();
    }
    if (!app.steam_slots.empty()) {
        ImGui::TextColored(blue,"Steam Input in Elite  ·  Virtual slots at last refresh");
        wrapped(app.steam_slots);
        muted_wrapped("Automatic follows slot 0. Virtual slots are shown for reference and cannot be tested separately here.");
    }
    if (app.hid) muted_wrapped(*app.hid);
#ifndef _WIN32
    xbox_access_button(app);
#endif
    if (ImGui::Checkbox("Detailed device logging (24 hours)", &app.detailed_logging)) {
        auto diagnostics = find_diagnostics(app.target);
#ifndef _WIN32
        if (diagnostics.empty() && !app.target.prefix.empty()) {
            const auto users = app.target.prefix / "drive_c/users";
            const auto find_temp = [&](const fs::path& user_dir) -> fs::path {
                std::error_code ec;
                for (const auto* temp : {"Temp", "AppData/Local/Temp"}) {
                    if (fs::is_directory(user_dir / temp, ec)) return user_dir / temp / "EDRumbleRestoration";
                }
                return {};
            };
            for (const auto* known : {"steamuser", "crossover"}) {
                if (const auto found = find_temp(users / known); !found.empty()) { diagnostics = found; break; }
            }
            if (diagnostics.empty()) {
                std::error_code ec;
                fs::directory_iterator it(users, fs::directory_options::skip_permission_denied, ec), end;
                for (; !ec && it != end; it.increment(ec)) {
                    if (!it->is_directory(ec)) continue;
                    const auto name = lower(utf8(it->path().filename()));
                    if (name == "steamuser" || name == "crossover" || name == "public") continue;
                    if (const auto found = find_temp(it->path()); !found.empty()) { diagnostics = found; break; }
                }
            }
        }
#endif
        if (!set_detailed_device_logging(app.detailed_logging, diagnostics)) {
            app.detailed_logging = detailed_device_logging();
            app.status_line = "Could not change device logging. Check access to the temporary folder.";
        } else if (app.detailed_logging) {
            refresh();
#ifndef _WIN32
            if (diagnostics.empty())
                app.status_line = "Installer device logging enabled. Select a Proton game folder to enable runtime logs too.";
#endif
        }
    }
    if (ImGui::GetContentRegionAvail().x > 500 * app.scale) ImGui::SameLine(0, 24 * app.scale);
    if (ImGui::TextLink("Open device logs")) {
#ifdef _WIN32
        const auto logs = find_diagnostics(app.target);
#else
        const auto logs = cache_directory();
#endif
        if (!fs::is_directory(logs)) app.status_line = "Refresh the controller list to create device logs.";
        else path_action(app, logs);
    }
#ifndef _WIN32
    if (const auto runtime_logs = find_diagnostics(app.target); fs::is_directory(runtime_logs)) {
        ImGui::SameLine(0, 18 * app.scale);
        if (ImGui::TextLink("Open runtime logs")) path_action(app, runtime_logs);
    }
#endif
    if (app.detailed_logging)
        muted_wrapped("Share installer-devices.log for detection, controller-routing.log for routing, or feedback-timing.log for effect timing and stops.");
    if (app.multi) {
        auto& routes = app.routes;
        if (ImGui::Button("Select all compatible")) {
            for (const auto& c : app.controllers)
                if (edtrace::FlightStickForId(c.id)) add_route(app,routes,c.id);
            for (const auto& c : app.controllers)
                if (edtrace::SteamMotorMask(c.id) == 3) add_route(app,routes,c.id);
            for (const auto& c : app.controllers) add_route(app,routes,c.id);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) routes = {};
        const bool wide=ImGui::GetContentRegionAvail().x>=550*app.scale;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8 * app.scale, 5 * app.scale));
        const bool table = wide && ImGui::BeginTable("Device mix", 3, ImGuiTableFlags_RowBg);
        if (table) {
            ImGui::TableSetupColumn("Device", ImGuiTableColumnFlags_WidthStretch, 3.2f);
            ImGui::TableSetupColumn("Overall strength",ImGuiTableColumnFlags_WidthStretch,1.5f);
            ImGui::TableSetupColumn("Output", ImGuiTableColumnFlags_WidthFixed, 103 * app.scale);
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
                } else if (add_route(app,routes,id)) index = routes.Find(id);
                else {
                    app.warning = true;
                    const bool other_system = routes.count &&
                        edtrace::IsLinuxControllerId(routes.rows[0].id) != edtrace::IsLinuxControllerId(id);
                    app.status_line = other_system ? "This mix was saved on another operating system. Choose Clear, then select your devices." :
                        "Check for a duplicate output, a second FFB device on the same API, or the 16-device limit.";
                }
            }
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            wrapped(name);
            if (!online) ImGui::SetItemTooltip("%s",id.c_str());
            if (const auto* model = edtrace::FlightStickForId(id); model && online) {
                if (model->winwing()) muted_wrapped("Disable SimAppPro vibration before use.");
                if (model->pxn()) muted_wrapped("Turn on the vibration switch if fitted.");
            }
            if (table) ImGui::TableNextColumn();
            if (index>=0) {
                ImGui::SetNextItemWidth(table ? -1 : ImGui::GetContentRegionAvail().x*.5f);
                ImGui::SliderInt(table ? "##level" : "Overall strength",&routes.rows[index].master,0,100,"%d%%",ImGuiSliderFlags_AlwaysClamp);
            }
            if (table) ImGui::TableNextColumn();
            if (index >= 0 && gear("Tune this device mix"))
                open_tuning(app,Tune::Route,name,id,index);
            if (online && index >= 0) ImGui::SameLine();
            if (online && ImGui::Button("Test")) test(id);
            ImGui::PopID();
        };
        for (const auto& c : app.controllers)
            if (c.id != edtrace::kWinwingAll.id)
                device(c.id, label(c), true);
        for (unsigned i = 0; i < routes.count;) {
            const std::string id(routes.rows[i].id);
            if (std::none_of(app.controllers.begin(), app.controllers.end(), [&](const auto& c) { return c.id == id; })) {
                device(id, offline_label(id), false);
                if (routes.Find(id) < 0) continue;
            }
            ++i;
        }
        if (table) ImGui::EndTable();
        ImGui::PopStyleVar();
        if (!routes.count) muted_wrapped("Select devices to set their vibration levels.");
        {
            ImGui::BeginDisabled(!routes.count);
            const bool linux_pads_only = routes.count && edtrace::IsLinuxControllerId(routes.rows[0].id) &&
                std::none_of(routes.rows, routes.rows + routes.count, [](const auto& row) { return edtrace::FlightStickForId(row.id); });
            const auto reset_levels=[](edtrace::FeedbackRoute& row) {
                row.owns_levels=true;
                for (auto& bank:row.motors) for (auto& motor:bank) motor.level=100;
            };
            if (ImGui::Button("Flight / walking")) {
                for (unsigned i = 0; i < routes.count; ++i) {
                    auto& row = routes.rows[i];
                    const bool pad = linux_pads_only ? i != 0 : !edtrace::FlightStickForId(row.id) &&
                        (edtrace::SteamMotorMask(row.id) || edtrace::IsLinuxControllerId(row.id) || edtrace::IsGameInputRumbleId(row.id));
                    reset_levels(row);
                    row.gain[0] = pad ? 0 : 100;
                    row.gain[1] = row.gain[2] = pad ? 100 : 0;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("All activities"))
                for (unsigned i = 0; i < routes.count; ++i) {
                    reset_levels(routes.rows[i]);
                    std::fill_n(routes.rows[i].gain, 3, 100);
                }
            ImGui::EndDisabled();
            if (linux_pads_only ||
                (!routes.count && !app.controllers.empty() && edtrace::IsLinuxControllerId(app.controllers.front().id)))
                muted_wrapped("Flight / walking assigns the first selected device to flight and the others to SRV and on-foot play.");
            else muted_wrapped("Flight / walking waits for Elite to report your activity. Pads handle SRV and on-foot play.");
        }
        muted_wrapped("Use the gear to tune each motor by activity and effect.");
        ImGui::Separator();
    }
    if (!app.multi) {
        muted_wrapped("Choose Automatic for your primary gamepad or select a specific device.");
        if (begin_combo("##controller", current.c_str())) {
            if (combo_option(automatic, app.controller_id == "auto")) app.controller_id = "auto";
            for (const auto& choice : app.controllers) {
                ImGui::PushID(choice.id.c_str());
                if (combo_option(label(choice), app.controller_id == choice.id)) app.controller_id = choice.id;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::GetItemRectMax().x + ImGui::GetFrameHeightWithSpacing() < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
            ImGui::SameLine();
        bool invalid_id = app.controller_id == "invalid";
#ifndef _WIN32
        invalid_id |= app.controller_id != "auto" && !edtrace::IsLinuxControllerId(app.controller_id);
#endif
        ImGui::BeginDisabled(invalid_id);
        if (gear("Hardware settings")) {
            const auto& id = app.controller_id;
            if (edtrace::FlightStickForId(id) || edtrace::IsFfbControllerId(id))
                open_tuning(app,Tune::Hardware,"Shared by model  ·  Flight controls and force feedback",id);
            else open_tuning(app,Tune::Pad,current,id);
        }
        ImGui::EndDisabled();
        if (!invalid_id && app.controller_id!="auto" && app.controller_id!=edtrace::kWinwingAll.id &&
            (!app.routes.count || (app.routes.count==1 && app.routes.Find(app.controller_id)>=0))) {
            if (ImGui::Button("Tune by activity")) {
                open_tuning(app,Tune::Route,current,app.controller_id,app.routes.Find(app.controller_id));
            }
            ImGui::SetItemTooltip("Open the device mixer. One selected device can use the same motor profiles as multiple devices.");
        }
        available = find_choice() != app.controllers.end();
#ifdef _WIN32
        const bool has_rumble = std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) {
            return edtrace::IsGameInputRumbleId(c.id) && (c.motors & 3u) != 0;
        });
        const bool can_test = available || (app.controller_id == "auto" && has_rumble);
#else
        const bool can_test = available || (app.controller_id == "auto" &&
            std::count_if(app.controllers.begin(), app.controllers.end(), [](const auto& c) { return !edtrace::FlightStickForId(c.id) && !edtrace::SteamMotorMask(c.id); }) == 1);
#endif
#ifdef _WIN32
        if (const auto* model = edtrace::FlightStickForId(app.controller_id)) {
            if (model->winwing()) muted_wrapped("Disable SimAppPro vibration before testing or playing.");
            if (model->pxn()) muted_wrapped("Turn on the stick's vibration switch if fitted.");
        }
#endif
        ImGui::BeginDisabled(!can_test);
        if (ImGui::Button("Test vibration")) test(app.controller_id);
        ImGui::EndDisabled();
        if (ImGui::GetContentRegionAvail().x >= 415 * app.scale) ImGui::SameLine();
    }
    if (!app.multi && edtrace::SteamMotorMask(app.controller_id))
        muted_wrapped(edtrace::SteamMotorMask(app.controller_id)==15
            ? "Trigger cues pulse the trackpads. Choose Native HID for grip rumble only."
            : "Grip rumble only. For a controller paired to Steam Frame instead of this PC, try Automatic.");
    const auto [minimum, needs_upgrade, viper] = device_requirement(app);
    ImGui::BeginDisabled(!app.details.live || app.path != utf8(app.target.game) ||
                         (app.multi ? !app.routes.count : app.controller_id != "auto" && !available));
    if (primary("Save selection")) {
        store_controller(app);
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
    else muted_wrapped("Save levels while playing. Close Elite and its launcher to change devices.");
#ifdef _WIN32
    if (app.multi) muted_wrapped("This replaces the force feedback mirror. Use one force feedback device per API.");
    else muted_wrapped("Force feedback defaults to a 30% limit. Adjust it in Hardware profiles.");
    if (!app.multi) {
        ImGui::Spacing();
        heading("Setup guides");
    }
    guide_link(app, "Turtle Beach VelocityOne setup", "TURTLE-BEACH.md");
    if (ImGui::GetContentRegionAvail().x > 520 * app.scale) ImGui::SameLine(0, 24 * app.scale);
    guide_link(app, "Thrustmaster flight stick setup", "THRUSTMASTER.md");
#else
    if (!app.multi) muted_wrapped("Automatic follows XInput slot 0. Save a physical controller to drive it directly through "
                  "SDL2 alongside Steam Input.");
    ImGui::Spacing();
    controller_guide_link(app);
#endif
}

void replace_installer(App& app, std::string bytes, const std::string& version) {
    if (app.system != SystemPackage::Unmanaged) {
        app.run(app.system == SystemPackage::Arch ? "Building the Arch package before requesting approval…" :
                "Approve the installer upgrade in the system prompt…", [bytes=std::move(bytes),version]() -> Finish {
            restart_installer(bytes,version);
            return [](App&) {};
        });
    } else restart_installer(bytes,version);
}

void run_install(App& app, bool repair, bool online = false) {
    InstallOptions options{};
    options.chain_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Chain;
    options.replace_foreign = !repair && app.details.status.foreign && app.foreign_action == ForeignAction::Replace;
    options.reset_config = !online && app.reset;
    options.repair = repair;
    options.controller_device = app.pending_controller;
    options.viper_group = app.pending_controller && app.pending_viper_group;
    options.seat_profile = app.pending_seat;
    if (!repair && !options.chain_foreign && app.details.status.proxy != "chain" &&
        app.details.status.chain_target.empty() &&
        (app.chain_dll_dirty || (app.reset && !app.chain_dll.empty() && app.chain_dll != "invalid"))) {
        options.chain_dll = app.chain_dll;
    }
    const auto mod = online && app.newer_mod() && app.details.status.receipt ? app.release : std::nullopt;
    const auto installer = online && app.can_update_installer ? app.installer_release : std::nullopt;
    app.run(online ? "Downloading and verifying the update…" :
            repair ? "Repairing files from the verified package…" : "Verifying and installing the package…",
            [target = app.target, source = VerifiedPackage{app.package,app.package_hash}, options = std::move(options),
             openxr = app.openxr, mod, installer]() mutable -> Finish {
        if (mod) {
            require_game_stopped();
            source = download_release(*mod);
        }
        auto bytes = installer ? download_installer(*installer) : std::string{};
        if (installer && !mod) {
            return [bytes = std::move(bytes), installer](App& a) mutable {
                replace_installer(a,std::move(bytes),installer->version);
            };
        }
        const auto package = load_payload(source.path, source.archive_hash);
        const auto backup = install(target.game, package, options);
        std::string message = "Version " + package.version + (options.repair ? " repaired." : " installed.");
        if (!backup.empty()) {
            message += (options.reset_config ? " Settings reset. Your previous nhoe.ini is saved as " :
                        " Your settings are in the new nhoe.ini. The previous file is saved as ") + backup + ".";
        }
        bool integration_warning = false;
        if (openxr) {
            try {
                set_openxr(target.game, true);
            } catch (const std::exception& error) {
                message += " " + std::string(error.what());
                integration_warning = true;
            }
        }
#ifndef _WIN32
        // An installer update brings its own rule or offers the button after restarting.
        if (!installer && xbox_access_blocked()) {
            try {
                allow_xbox_access();
                message += " Trigger motors enabled.";
            } catch (const std::exception& error) {
                message += " " + std::string(error.what());
                integration_warning = true;
            }
        }
#endif
        auto readback = game_details(target);
        return [target, readback = std::move(readback), message, integration_warning,
                mod, source, installer, bytes = std::move(bytes)](App& a) mutable {
            a.finish_selection(target, std::move(readback));
            if (mod) {
                a.package = source.path;
                a.package_version = mod->version;
                a.package_hash = source.archive_hash;
            }
            a.hid = hid_notice();
            a.xbox_blocked = xbox_access_blocked();
            a.controllers_scanned = false;
            a.reset = false;
            a.status_line = message;
            a.warning = integration_warning;
            if (installer && !integration_warning) replace_installer(a,std::move(bytes), installer->version);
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
            const auto& accounts = app.details.accounts;
            const auto* selected = app.account < 0 ? "Choose a Steam account" : accounts.at(app.account).label.c_str();
            if (begin_combo("##account", selected)) {
                for (std::size_t i = 0; i < accounts.size(); ++i) {
                    if (combo_option(accounts[i].label, app.account == static_cast<int>(i))) {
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
            return [readback = std::move(readback), enabled](App& a) mutable {
                a.refresh_details(std::move(readback));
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
            if (begin_combo("##chain_dll", combo_label.c_str())) {
                if (combo_option("None (system DirectInput)", is_none)) {
                    app.chain_dll = "none";
                    app.chain_dll_dirty = true;
                }
                for (const auto& candidate : status.detected_chain_dlls) {
                    if (combo_option(candidate, app.chain_dll == candidate)) {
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
                        return [readback = std::move(readback)](App& a) mutable {
                            a.refresh_details(std::move(readback));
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
            ImGui::Checkbox("Reset nhoe.ini to default settings", &app.reset);
            muted_wrapped("Updates keep your settings. Your previous file is saved in nhoe-backups either way.");
            if (status.config_outdated && !app.reset) {
                ImGui::PushStyleColor(ImGuiCol_Text, amber);
                wrapped("Your nhoe.ini is from an older release. Update it to get the current options. Your settings carry over.");
                ImGui::PopStyleColor();
            }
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
        install_label = newer ? "Update mod" : older ? "Install selected package" :
                        status.config_outdated && !app.reset ? "Update settings file" : "Reinstall mod";
    }
    const bool restart = app.installer_release && app.can_update_installer;
    const bool online = status.receipt && !status.foreign && !app.reset &&
        (app.package.empty() || app.package_version == status.version) && (app.newer_mod() || restart);
    if (online) install_label = !app.newer_mod() ? "Update installer" : restart ? "Update mod and installer" : "Update mod";
    const bool foreign_ready = !status.foreign ||
        (app.foreign_action == ForeignAction::Chain && status.can_chain_foreign) ||
        (app.foreign_action == ForeignAction::Replace && status.can_replace_foreign);
    ImGui::BeginDisabled(!app.details.live || (!online && app.package_version.empty()) || !foreign_ready);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(19 * app.scale, 10 * app.scale));
    if (primary(install_label)) {
        if (online) app.show_update = true;
        else run_install(app, false);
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
                return [readback = std::move(readback)](App& a) mutable {
                    a.refresh_details(std::move(readback));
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
    ImGui::BeginDisabled(app.job.valid());
    xbox_access_button(app);
    ImGui::EndDisabled();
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
    tuning_dialog(app);
    const auto* screen = ImGui::GetMainViewport();
    if (app.show_update) {
        app.show_update = false;
        ImGui::OpenPopup("Update available");
    }
    ImGui::SetNextWindowPos(screen->GetWorkCenter(), ImGuiCond_Always, ImVec2(.5f,.5f));
    ImGui::SetNextWindowSize({std::min(480*app.scale,screen->WorkSize.x-24),0});
    if (ImGui::BeginPopupModal("Update available", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto& status = app.details.status;
        const bool mod = status.receipt && app.newer_mod();
        const bool restart = app.installer_release && app.can_update_installer;
        const bool ready = app.details.live && app.path == utf8(app.target.game) && !status.foreign && !status.recovery_pending;
        const auto version_row = [&](const char* label, const char* version, const std::optional<Release>& next) {
            ImGui::TextUnformatted(label);
            ImGui::SameLine(118*app.scale);
            if (next) ImGui::TextColored(blue,"%s  to  %s",version,next->version.c_str());
            else ImGui::TextDisabled("%s",version);
        };
        if (app.installer_release) version_row("Installer",NHOE_INSTALLER_VERSION,app.installer_release);
        if (status.receipt) version_row("Installed mod",status.version.c_str(),mod ? app.release : std::nullopt);
        if (mod && !ready) wrapped("Resolve the game folder or installation issue on the Installation tab first.");
        else if (mod) wrapped("Close Elite and its launcher. Saved settings are kept.");
        if (restart) {
            if (app.system == SystemPackage::Debian) wrapped("Ubuntu or Debian will ask for permission to upgrade the installer.");
            if (app.system == SystemPackage::Arch) wrapped("The installer will build the verified Arch recipe with makepkg, then ask for permission to upgrade edup-nhoe-bin with pacman.");
            wrapped("The installer will restart. Save any unsaved changes first.");
        }
        if (app.installer_release && !restart) {
            muted_wrapped("This copy cannot replace itself. Update the installer through your package manager or download a writable copy.");
            if (ImGui::Button("View release")) {
                try { open_url(("https://github.com/Fenris159/EDUP-NHOE/releases/tag/v"+app.installer_release->version).c_str()); }
                catch (const std::exception& e) { app.warning=true; app.status_line=e.what(); }
            }
        }
        ImGui::Spacing();
        if (restart || mod) {
            ImGui::BeginDisabled(mod && !ready);
            if (primary(!restart ? "Update mod" : mod ? "Update both and restart" : "Update installer and restart")) {
                run_install(app,false,true);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        } else if (app.newer_mod()) {
            if (primary(("Download mod ZIP " + app.release->version).c_str())) {
                app.run("Downloading and verifying the release…", [release = *app.release]() -> Finish {
                    const auto zip = download_release(release);
                    return [release,zip](App& a) {
                        a.package = zip.path;
                        a.package_version = release.version;
                        a.package_hash = zip.archive_hash;
                        a.status_line = "Release verified and selected for installation.";
                    };
                });
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("Later") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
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
    if (app.update_check.valid()) app.update_check.wait();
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
        app.check_releases();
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
    const float game_width = ImGui::CalcTextSize("Game effects").x+2*ImGui::GetStyle().FramePadding.x;
    const auto right = ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x;
    const bool wide_header = ImGui::GetContentRegionAvail().x > 700 * app.scale;
    if (wide_header) {
        ImGui::SameLine(0, 18 * app.scale);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 9 * app.scale);
    }
    if (wide_header) ImGui::TextDisabled("Haptics installer " NHOE_INSTALLER_VERSION " for Elite Dangerous");
    if (right - game_width > ImGui::GetItemRectMax().x + 6*app.scale) ImGui::SameLine(right-game_width);
    ImGui::BeginDisabled(app.job.valid());
    if (ImGui::Button("Game effects")) open_tuning(app,Tune::Game,"Global  ·  Elite Dangerous");
    ImGui::EndDisabled();
    if (!wide_header) ImGui::TextDisabled("Haptics installer " NHOE_INSTALLER_VERSION " for Elite Dangerous");
    ImGui::Spacing();
    const auto line_height = ImGui::GetTextLineHeight();
    const int identifying=app.identifying;
    const auto* update = app.installer_release ? &*app.installer_release : app.newer_mod() ? &*app.release : nullptr;
    const std::string notice = update ? "Update available  " + update->version : "";
    const float notice_width = update ? ImGui::CalcTextSize(notice.c_str()).x + 2*ImGui::GetStyle().FramePadding.x : 0;
    const float status_width = ImGui::GetContentRegionAvail().x - (update ? notice_width + ImGui::GetStyle().ItemSpacing.x : 0);
    const auto status_height = identifying ? ImGui::GetFrameHeight() : std::clamp(ImGui::CalcTextSize(app.status_line.c_str(), nullptr, false,
        status_width).y, update ? ImGui::GetFrameHeight() : line_height, 3 * line_height);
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
                seat_section(app,false);
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Audio shakers")) {
            if (ImGui::BeginChild("Audio controls", tab_body, ImGuiChildFlags_AlwaysUseWindowPadding)) {
                seat_section(app,true);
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
    if (ImGui::BeginChild("Installer status", ImVec2(status_width, 0))) {
        if (update && !identifying && status_height == ImGui::GetFrameHeight()) ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, app.warning ? amber : blue);
        if (identifying>0) {
            if (ImGui::Button("Stop")) app.identifying=-1;
            ImGui::SameLine();
            ImGui::Text("Checking channel %d",identifying);
        } else wrapped(identifying<0 ? "Stopping channel check…" : app.status_line);
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    if (update) {
        ImGui::SameLine();
        ImGui::BeginDisabled(app.job.valid());
        ImGui::PushStyleColor(ImGuiCol_Text,amber);
        if (ImGui::Button(notice.c_str())) app.show_update = true;
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }
    dialogs(app);
    ImGui::PopFont();
    ImGui::End();
}

} // namespace nhoe
