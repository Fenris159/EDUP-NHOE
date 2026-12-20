#include "ui.hpp"
#include "controller.hpp"
#include "edtrace/feedback_routes.hpp"
#include "edtrace/proxy_chain.hpp"
#include "installer_fonts.hpp"
#include "tuning_defaults.hpp"
#include "edtrace/ffb_mapping.hpp"
#include <cmath>
#include <sstream>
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

enum class Tune { Game, Hardware, Pad, Seat, Route };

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
    std::map<std::string, MotorEdit> motors;
    std::string id;
    int activity = 0, motor = 0, highlight = 0;
    bool all = false;
    Tune mode{};
    bool open = false, keys = false, subpopup_open = false;
    int route = -1, bank = 0;
    std::string title, group, search;
    std::vector<Dial> fields;
};

struct App {
    Tuning tuning;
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
    bool detailed_logging = detailed_device_logging();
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
        if (!seat.zones.empty() &&
            (seat.model == edtrace::seat::ButtKicker || seat.model == edtrace::seat::Custom) &&
            seat.zones.front() == 'A' && seat.zones.find_first_not_of('X', 1) == std::string::npos) {
            seat.zones.front() = 'P';
        }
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

std::string motor_key(int activity, int motor) {
    constexpr const char* prefixes[]{"ShipMotor","SrvMotor","OnFootMotor"};
    return prefixes[activity]+std::to_string(motor+1);
}

std::string seat_zones(const edtrace::seat::Profile& p) {
    using namespace edtrace::seat;
    if ((p.model == ButtKicker || p.model == Custom) && !p.zones.empty() && p.zones.front() == 'A' &&
        p.zones.find_first_not_of('X',1) == std::string::npos) {
        std::string normalized = p.zones;
        normalized.front() = 'P';
        return normalized;
    }
    if (!p.zones.empty()) return p.zones;
    if (p.model == HF8) return "PPPPBBBB";
    if (p.model == Freyja) return "PPBBBB";
    if (p.model == ShakeKit) return "PPBB";
    if (p.model == UShake6) return "PPPPBB";
    return "P";
}

int seat_mask(const edtrace::seat::Profile& p) {
    int mask = 0;
    for (char zone : seat_zones(p))
        mask |= zone=='P' ? 1 : zone=='B' ? 2 : zone=='A' ? 3 : 0;
    return mask;
}

void open_tuning(App& app, Tune mode, std::string title, std::string id = {}, int route = -1) {
    auto& t = app.tuning;
    t = {};
    t.mode = mode;
    t.title = std::move(title);
    t.route = route;
    t.id = id;
    auto& fields = t.fields;
    if (mode == Tune::Seat) {
        const auto& p = app.seat;
        const bool pan_only = seat_mask(p) == 1;
        t.motors["Seat"] = {p.motors,p.motors,static_cast<int>(seat_zones(p).size())};
        fields.push_back({"Seat","Profile","Overall strength",15,1,60,p.gain});
        if (p.model >= edtrace::seat::ShakeKit) fields.push_back({"Seat","Profile","Tone",40,25,80,p.hz});
        constexpr const char* names[]{"Engines, boost and FSD travel","Ship weapons","Mining and equipment","Hull and shields",
            "Suspension, thrusters and mining rig","Turret and missiles","Landings on the seat pan","Incoming hits on the back"};
        for (int i=0; i<8; ++i) {
            if (i == 7 && pan_only) {
                fields.push_back({"Seat","Profile","Incoming hits on the seat pan",0,0,100,p.damage ? p.strength[i] : 0,0,"On foot",1});
                continue;
            }
            fields.push_back({"Seat","Profile",names[i],edtrace::seat::Profile{}.strength[i],0,100,p.strength[i],
                              0,i<4 ? "Ship" : i<6 ? "SRV" : "On foot",i<6 ? 3 : i==6 ? 1 : 2});
        }
        fields.push_back({"Seat","Profile","Enable landings",0,0,1,p.landing,0,"On foot",1});
        if (!pan_only) fields.push_back({"Seat","Profile","Enable incoming hits",0,0,1,p.damage,0,"On foot",2});
        t.group = "Ship";
    } else if (mode == Tune::Route) {
        constexpr const char* names[]{"Ship","SRV","On foot","Native vibration","Movement","Weapons","Impacts","Other"};
        for (int i=0; i<8; ++i)
            fields.push_back({"Controller","DeviceId",names[i],100,0,100,app.routes.rows[route].gain[i],
                              0,i<3 ? "By activity" : "By effect"});
        t.group = "By activity";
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
                if (edtrace::ExtractControllerVidPid(id,vid,pid))
                    for (const auto& base : ffb.bases)
                        if (base.vendor == vid && base.product == pid) t.group = base.section;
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
                        [&](const auto& model) { return model.ursaMinorStick() && section == model.section; })) continue;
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
        std::vector<TuningSetting> settings;
        if (mode != Tune::Route)
            for (const auto& f : fields) settings.push_back({f.section,f.key,{}});
        for (const auto& [section,edit] : t.motors)
            for (int a=0; a<3; ++a) for (int m=0; m<edit.count; ++m)
                settings.push_back({section,motor_key(a,m),{}});
        if (app.details.has_config) {
            try { read_tuning(app.target.game,settings); }
            catch (const std::exception& e) { app.warning = true; app.status_line = e.what(); return; }
        }
        size_t i = 0;
        if (mode != Tune::Route)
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

bool gear(const char* hint) {
    const float h = ImGui::GetFrameHeight();
    const auto p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Button("##tune",{h,h});
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 center{p.x+h*.5f,p.y+h*.5f};
    const auto color = ImGui::GetColorU32(ImGui::IsItemHovered() ? amber : blue);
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

unsigned motor_layout(App& app, MotorEdit& edit, const edtrace::FlightStickModel* stick) {
    auto& t = app.tuning;
    const bool seat = t.mode == Tune::Seat;
    const bool throttle = stick && stick->winwing() && (!stick->single() || stick->viperThrottle());
    auto id = stick ? std::string(stick->id) : t.id;
#ifndef _WIN32
    if (stick && stick->ursaMinorStick()) id.insert(0, edtrace::kLinuxControllerPrefix);
#endif
    const auto& p = app.seat;
    const auto zones = seat_zones(p);
    const float s = app.scale;
    const float width = 212*s;
    ImGui::BeginGroup();
    if (!seat) {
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
    const auto pos = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    const auto at = [&](float x,float y) { return ImVec2{pos.x+x*s,pos.y+y*s}; };
    const auto edge = ImGui::GetColorU32(line);
    const auto box = [&](float x,float y,float w,float h,float radius) {
        draw->AddRect(at(x,y),at(x+w,y+h),edge,radius*s,0,2*s);
    };
    const float height = seat ? 210 : 164;
    draw->AddRectFilled(pos,at(212,height),ImGui::GetColorU32(background),8*s);
    if (seat) {
        box(47,7,118,100,19);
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
        if (seat) return zones[m]=='P' ? "Seat pan" : zones[m]=='B' ? "Back" : zones[m]=='A' ? "Both zones" : "Off";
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
        if (seat) {
            const bool hf = p.model == edtrace::seat::HF8;
            const int row = i/2;
            x = (i%2 == (hf ? 0 : 1)) ? 132 : 80;
            y = 180-row*50;
            if (p.model == edtrace::seat::Freyja && row) y -= 50;
            if (edit.count <= 2) {
                x = 106;
                y = i ? 56 : 155;
            } else if (edit.count <= 4) y = row ? 56 : 155;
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
        const auto center = at(x,y);
        ImGui::SetCursorScreenPos(at(x-17,y-17));
        ImGui::PushID(i);
        ImGui::BeginDisabled(!zone);
        const bool clicked = ImGui::InvisibleButton("##motor",{34*s,34*s},ImGuiButtonFlags_EnableNav);
        ImGui::EndDisabled();
        ImGui::PopID();
        if (clicked) {
            t.motor = i;
            t.all = false;
            ImGui::OpenPopup("Motor level");
        }
        const bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        const auto color = ImGui::GetColorU32(!zone ? line : zone == 1 ? amber : blue);
        if (hover || (zone & t.highlight) || (i == t.motor && ImGui::IsPopupOpen("Motor level")))
            draw->AddCircleFilled(center,19*s,edge);
        draw->AddCircle(center,15*s,color,32,2*s);
        if (zone == 3) {
            draw->PathArcTo(center,15*s,1.57f,4.71f,16);
            draw->PathStroke(ImGui::GetColorU32(amber),0,2*s);
        }
        const auto label = std::to_string(i+1);
        draw->AddText(at(x-5,y-9),color,label.c_str());
        if (zone && levels[i]!=100)
            draw->AddCircleFilled(at(x+11,y-11),4*s,ImGui::GetColorU32(amber));
        if (hover) ImGui::SetTooltip("%s  ·  %s  ·  %d%%",motor_name(i).c_str(),activities[t.activity],levels[i]);
    }
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy({width,height*s});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+width);
    ImGui::TextDisabled("Check ALL to apply motor changes to every category.");
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    t.highlight = 0;
    if (ImGui::BeginPopup("Motor level")) {
        const int m = t.motor;
        int& level = levels[m];
        ImGui::Text("Motor %d  ·  %s",m+1,motor_name(m).c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(blue,"%s",activities[t.activity]);
        ImGui::SameLine(156*s);
        bool change = ImGui::Checkbox("ALL",&t.all);
        ImGui::SetNextItemWidth(154*s);
        change |= ImGui::SliderInt("##strength",&level,0,100,"%d%%",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoInput);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70*s);
        if (ImGui::InputScalar("##strength_num",ImGuiDataType_S32,&level,nullptr,nullptr,"%d%%",ImGuiInputTextFlags_AutoSelectAll)) {
            level = std::clamp(level,0,100);
            change = true;
        }
        if (ImGui::Button("Reset")) { level = 100; change = true; }
        if (change && t.all) for (auto& row : edit.values.activity) row[m] = level;
        ImGui::SameLine();
#ifdef _WIN32
        const bool online = seat ? !p.id.empty() && !p.zones.empty()
                                 : (matches == 1 || (id == "auto" && matches > 0));
#else
        const bool online = seat ? !p.id.empty() && !p.zones.empty() : matches == 1;
#endif
        ImGui::BeginDisabled(!online || !level || app.job.valid());
        if (ImGui::Button("Test pulse")) {
            if (seat) {
                auto test = p;
                test.gain = std::max(1, (t.fields[0].value*level+50)/100);
                if (test.model >= edtrace::seat::ShakeKit) test.hz = t.fields[1].value;
                app.run("Testing motor…",[test,m]() -> Finish {
                    require_game_stopped(GameCheck::TestPulse);
                    if (!edtrace::seat::Output{}.Test(test,m,seat_digest))
                        throw std::runtime_error("Seat unavailable. Check the connection and refresh.");
                    return [](App& a) { a.status_line="Seat pulse sent."; };
                });
            } else {
                app.run("Testing motor…",[id,m,level,file=app.package,hash=app.package_hash,versions=app.device_versions()]() -> Finish {
                    auto result = test_controller(file,hash,id,versions,m,level*.01f);
                    return [result=std::move(result)](App& a) {
                        for (auto& choice : a.controllers)
                            if (choice.id == result.id) choice.motors = result.motors;
                        a.status_line="Motor pulse sent.";
                    };
                });
            }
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

void tuning_dialog(App& app) {
    auto& t = app.tuning;
    const bool game = t.mode == Tune::Game, hardware = t.mode == Tune::Hardware;
    const bool seat = t.mode == Tune::Seat, route = t.mode == Tune::Route;
    const char* name = game ? "Game effects" : seat ? "Seat tuning" : hardware ? "Hardware profiles" :
                       route ? "Device mix" : "Gamepad tuning";
    if (t.open) { ImGui::OpenPopup(name); t.open = false; }
    if (!ImGui::IsPopupOpen(name)) return;
    const auto* screen = ImGui::GetMainViewport();
    const float s = app.scale;
    const float h = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowSize({std::min((game ? 790 : 906)*s,screen->WorkSize.x-20),std::min((game||hardware ? 610 : seat || route ? 580 : 504)*s,screen->WorkSize.y-20)});
    ImGui::SetNextWindowPos(screen->GetWorkCenter(),ImGuiCond_Always,{.5f,.5f});
    bool open = true;
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive,background);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg,ImVec4(.02f,.05f,.08f,.72f));
    const bool visible_dialog = ImGui::BeginPopupModal(name,&open,ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
    if (!visible_dialog) return;
    const auto top = ImGui::GetWindowPos();
    ImGui::GetWindowDrawList()->AddLine(top,{top.x+ImGui::GetWindowWidth(),top.y},ImGui::GetColorU32(amber),4*s);
    const bool writable = app.details.live && app.details.has_config && app.path == utf8(app.target.game);
    const bool staged = route || (seat && (!writable || app.seat.id.empty() || app.seat.zones.empty()));
    ImGui::PushStyleColor(ImGuiCol_Text,amber);
    wrapped(t.title);
    ImGui::PopStyleColor();
    if (!writable && !staged) muted_wrapped("Preview only. Choose a game folder and install the mod to save.");
    else if (staged) muted_wrapped(route ? "Apply saves motor levels. Use Save selection for your device mix." :
                                          "Apply here, then choose an output and save your seat settings.");
    else if (game) muted_wrapped("Shared across outputs that support each effect. Search all groups by event or INI key.");
    else if (hardware) muted_wrapped("Each model shares one profile. Use the lowest comfortable force feedback limit.");
    else if (seat) muted_wrapped("Overall strength also sets the test pulse. Start low. The maximum is 60%.");
    else muted_wrapped("Applies to this selection on launch. Trigger strength affects supported motors and fallback rumble.");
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
    if (seat || route || stick) {
        constexpr const char* pages[][3]{{"Ship","SRV","On foot"},{"By activity","By effect",nullptr},
                                          {"Gain","Mapping","Limits and smoothing"}};
        const auto& tabs = pages[seat ? 0 : route ? 1 : 2];
        for (int i=0; i<3 && tabs[i]; ++i) {
            if (i) ImGui::SameLine();
            const bool active = stick ? t.bank == i : t.group == tabs[i];
            if (active) ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(tabs[i])) {
                if (stick) t.bank = i; else t.group = tabs[i];
                if (seat) t.activity = i;
                reset_scroll = true;
            }
            if (active) ImGui::PopStyleColor();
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
    const int active_zones = seat ? seat_mask(app.seat) : 0;
    const float rows_height = std::max(2*h,ImGui::GetContentRegionAvail().y - h - 6*s);
    const auto motor_entry = hardware ? t.motors.find(t.group) : t.motors.begin();
    const auto* model = hardware ? nullptr : edtrace::FlightStickForId(t.id);
    if (stick) for (const auto& candidate : edtrace::kFlightStickModels)
        if (t.group == candidate.section) model = &candidate;
    const bool has_map = motor_entry != t.motors.end();
    unsigned pad_zones = 0;
    if (has_map) {
        pad_zones = motor_layout(app,motor_entry->second,model);
        if (!compact) ImGui::SameLine(0,18*s);
    }
    if (ImGui::BeginChild("Levels",{0,rows_height})) {
        if (reset_scroll) ImGui::SetScrollY(0);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(7*s,6*s));
        if (ImGui::BeginTable("Levels",2,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("Effect",ImGuiTableColumnFlags_WidthStretch,compact ? 1.1f : .88f);
            ImGui::TableSetupColumn("Level",ImGuiTableColumnFlags_WidthStretch,1);
            bool found = false;
            for (auto& f : t.fields) {
                if (!visible(f)) continue;
                found = true;
                int zones = has_map ? 3 : 0;
                if (seat) {
                    zones = f.seat_zones & active_zones;
                    if (!zones && f.group == "On foot") {
                        ImGui::TableNextColumn();
                        muted_wrapped(f.label);
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled("%s  ·  %s", f.high == 1 ? "Off" : "0%",
                                            f.seat_zones == 1 ? "No seat pan assigned" : "No back assigned");
                        continue;
                    }
                } else if (model) {
                    if (model->single()) zones = model->viperThrottle() ? 1 : 2;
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
    ImGui::Checkbox("INI keys",&t.keys);
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) {
        for (auto& f : t.fields) if (visible(f) && (!seat || (f.seat_zones & active_zones))) f.value = f.factory;
        if (has_map) motor_entry->second.values.activity[t.activity] = edtrace::MotorLevels::full;
    }
    ImGui::SetItemTooltip("Reset the visible settings to their defaults");
    ImGui::SameLine();
    std::vector<TuningSetting> edits;
    for (const auto& [section,edit] : t.motors)
        for (int a=0; a<3; ++a) for (int m=0; m<edit.count; ++m)
            if (edit.saved.activity[a][m] != edit.values.activity[a][m])
                edits.push_back({section,motor_key(a,m),std::to_string(edit.values.activity[a][m])});
    const auto changed = edits.size() + std::count_if(t.fields.begin(),t.fields.end(),[](const Dial& f){return f.saved != f.value;});
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button("Undo")) {
        for (auto& f : t.fields) f.value = f.saved;
        for (auto& [section,edit] : t.motors) edit.values = edit.saved;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (!compact) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%d changed",static_cast<int>(changed));
        ImGui::SameLine();
    }
    const float apply = ImGui::CalcTextSize("Apply").x+2*ImGui::GetStyle().FramePadding.x;
    if (ImGui::GetContentRegionAvail().x > apply) ImGui::SetCursorPosX(ImGui::GetCursorPosX()+ImGui::GetContentRegionAvail().x-apply);
    ImGui::BeginDisabled(!changed || ((!staged || (route && !edits.empty())) && !writable) || app.job.valid());
    if (primary("Apply")) {
        const bool writes_file = seat ? !staged : (!route || !edits.empty());
        if (writes_file && !running_game().empty()) {
            app.warning = true;
            app.status_line = "Close Elite Dangerous before changing files.";
        } else {
            if (seat) {
                auto next = app.seat;
                size_t i = 0;
                next.motors = t.motors.at("Seat").values;
                next.gain = t.fields[i++].value;
                if (next.model >= edtrace::seat::ShakeKit) next.hz = t.fields[i++].value;
                for (size_t s_idx = 0; s_idx < next.strength.size(); ++s_idx) {
                    const auto& f = t.fields[i++];
                    if (s_idx == 7 && active_zones == 1) {
                        if (f.value > 0 || f.value != f.saved) next.strength[s_idx] = f.value;
                    } else {
                        next.strength[s_idx] = f.value;
                    }
                }
                next.landing = t.fields[i++].value;
                next.damage = active_zones == 1 ? t.fields[i - 2].value > 0 : t.fields[i].value != 0;
                if (staged) {
                    app.seat = next;
                } else {
                    app.run("Saving seat settings…",[game=app.target.game,next]() -> Finish {
                        save_seat(game,next.Encode());
                        return [next](App& a) { a.seat=next; a.details.seat=next; a.status_line="Seat settings saved for the next launch."; };
                    });
                }
            } else if (route) {
                for (size_t i=0; i<t.fields.size(); ++i) app.routes.rows[t.route].gain[i] = t.fields[i].value;
                app.status_line = "Device mix updated. Save selection to write your routes.";
            } else {
                for (const auto& f : t.fields)
                    if (f.value != f.saved)
                        edits.push_back({f.section,f.key,f.high == 2 ? hands[f.value] : std::to_string(f.value)});
            }
            if (!seat && !edits.empty()) {
                app.run("Saving tuning…",[game=app.target.game,edits=std::move(edits),route]() -> Finish {
                    save_tuning(game,edits);
                    return [route](App& a) { a.status_line = route ? "Motor levels saved. Use Save selection for your device mix." : "Tuning saved to nhoe.ini for the next launch."; };
                });
            }
            ImGui::CloseCurrentPopup();
        }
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
    int selected_model = p.model;
    if (begin_combo("Seat profile", models[p.model])) {
        for (int i=0; i<IM_ARRAYSIZE(models); ++i) {
#ifndef _WIN32
            if (i == Freyja) continue;
#endif
            if (combo_option(models[i], i == p.model)) selected_model = i;
        }
        ImGui::EndCombo();
    }
    if (p.model != selected_model) {
        p.model = selected_model;
        p.damage = false;
        p.motors = {};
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
        if (begin_combo("##seat-output", preview.c_str())) {
            for (const auto& d : app.seats) {
                const auto label = utf8(d.name) + "  ·  " + std::to_string(d.channels) + " ch##" + d.id;
                if (combo_option(label, d.id == p.id)) {
                    const auto previous = seat_mask(p);
                    if (!p.id.empty() && p.id != d.id) p.motors = {};
                    p.id = d.id;
                    p.zones = p.model == HF8 ? "PPPPBBBB" : p.model == Freyja ? "PPBBBB" :
                              p.model == ButtKicker || d.channels == 1 ? "PXXXXXXX" :
                              d.channels == 2 ? "PB" : d.channels == 4 ? "PPBB" : "PPPPBBBB";
                    p.zones.resize(d.channels);
                    if (previous != 1 && seat_mask(p) == 1) p.damage = false;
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
        if (gear("Tune seat strength and effects"))
            open_tuning(app,Tune::Seat,std::string("Seat only  ·  ")+models[p.model]);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Seat tuning  ·  %d%% strength",p.gain);
        ImGui::SeparatorText("Vehicle motion");
        ImGui::Checkbox("Ship motion and recoil", &p.ship);
        ImGui::SameLine();
        ImGui::Checkbox("SRV motion and recoil", &p.srv);
        muted_wrapped("Use seat tuning to enable on-foot landings or incoming hits. Footsteps, hand tools and handheld weapons stay silent.");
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
        muted_wrapped(seat_mask(p) == 1 ?
            "Start low when testing. Raise Incoming hits above 0% in On foot to feel hits on the seat pan." :
            "Start low when testing. Seat pan plays landings. Back plays incoming hits. Both plays either effect. Off mutes the channel in game.");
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
                ImGui::SetNextItemWidth(combo_width("Seat pan"));
                if (ImGui::Combo("##location", &role, roles, 4)) {
                    const auto previous = seat_mask(p);
                    p.zones[i] = codes[role];
                    if (previous != 1 && seat_mask(p) == 1) p.damage = false;
                }
                ImGui::SameLine();
                if (ImGui::Button("Test")) {
                    app.run("Sending a short seat pulse…", [profile=p,i]() -> Finish {
                        require_game_stopped(GameCheck::TestPulse);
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
    auto refresh = [&] {
        app.controllers_scanned = true;
        app.detailed_logging = detailed_device_logging();
        app.run("Detecting connected game controllers…",
                [file = app.package, hash = app.package_hash, versions = app.device_versions()]() -> Finish {
            auto found = controllers(file, hash, versions);
            return [found = std::move(found), notice = hid_notice()](App& a) mutable {
                a.hid = notice;
                a.controllers = std::move(found);
                if (a.controllers.empty()) {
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
    if (ImGui::RadioButton("One device", !app.multi)) app.multi = false;
    if (ImGui::GetContentRegionAvail().x >= 390 * app.scale) ImGui::SameLine();
    if (ImGui::RadioButton("Multiple devices (experimental)", app.multi)) {
        app.multi = true;
        if (!app.routes.count) app.routes.Add(app.controller_id);
    }
    const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetContentRegionAvail().x >= 510 * app.scale) ImGui::SameLine(right - 90 * app.scale);
    if (ImGui::Button("Refresh")) refresh();
    if (app.hid) muted_wrapped(*app.hid);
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
                if (edtrace::FlightStickForId(c.id)) routes.Add(c.id);
            for (const auto& c : app.controllers)
                if (edtrace::SteamMotorMask(c.id) == 3) routes.Add(c.id);
            for (const auto& c : app.controllers) routes.Add(c.id);
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) routes = {};
        if (ImGui::GetContentRegionAvail().x >= 550 * app.scale) ImGui::SameLine(right - 245 * app.scale);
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
            const bool linux_pads_only = routes.count && edtrace::IsLinuxControllerId(routes.rows[0].id) &&
                std::none_of(routes.rows, routes.rows + routes.count, [](const auto& row) { return edtrace::FlightStickForId(row.id); });
            if (ImGui::Button("Flight / walking")) {
                for (unsigned i = 0; i < routes.count; ++i) {
                    auto& row = routes.rows[i];
                    const bool pad = linux_pads_only ? i != 0 : !edtrace::FlightStickForId(row.id) &&
                        (edtrace::SteamMotorMask(row.id) || edtrace::IsLinuxControllerId(row.id) || edtrace::IsGameInputRumbleId(row.id));
                    row.gain[0] = pad ? 0 : 100;
                    row.gain[1] = row.gain[2] = pad ? 100 : 0;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("All activities"))
                for (unsigned i = 0; i < routes.count; ++i) std::fill_n(routes.rows[i].gain, 3, 100);
            ImGui::EndDisabled();
            if (linux_pads_only ||
                (!routes.count && !app.controllers.empty() && edtrace::IsLinuxControllerId(app.controllers.front().id)))
                muted_wrapped("Flight / walking assigns the first selected device to flight and the others to SRV and on-foot play.");
            else muted_wrapped("Flight / walking waits for Elite to report your activity. Pads handle SRV and on-foot play.");
        } else {
            muted_wrapped("Native adjusts Elite’s combined vibration. The other levels adjust effects added by the mod.");
        }
        muted_wrapped("Selected devices play together. Set a level to 0% to mute it.");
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
        if (gear("Tune selected output")) {
            const auto& id = app.controller_id;
            if (edtrace::FlightStickForId(id) || edtrace::IsFfbControllerId(id))
                open_tuning(app,Tune::Hardware,"Shared by model  ·  Flight controls and force feedback",id);
            else open_tuning(app,Tune::Pad,current,id);
        }
        ImGui::EndDisabled();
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
    const bool viper = app.multi ? app.routes.Find(edtrace::kViperThrottleId) >= 0 :
        app.controller_id == edtrace::kViperThrottleId || (app.controller_id == edtrace::kWinwingAll.id &&
        std::any_of(app.controllers.begin(), app.controllers.end(), [](const auto& c) { return c.id == edtrace::kViperThrottleId; }));
    const bool linux_routes = app.multi ? app.routes.count && edtrace::IsLinuxControllerId(app.routes.rows[0].id)
                                        : edtrace::IsLinuxControllerId(app.controller_id);
    const bool native_hid = app.multi ? app.routes.NeedsNativeHid() : edtrace::FeedbackRoutes::NeedsNativeHid(app.controller_id);
    const std::string minimum = native_hid ? "0.19.2" : linux_routes ? "0.19.1" : viper ? "0.18.1" : "0.18.0";
    const bool needs_upgrade = (native_hid || app.multi || edtrace::FlightStickForId(app.controller_id)) &&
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
    tuning_dialog(app);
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
