#include "edtrace/sdl_controller.hpp"
#include "ui.hpp"
#include "xbox_udev_rules.hpp"

#include "imgui.h"
#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_sdlrenderer2.h"

#include <SDL.h>
#include <gio/gio.h>
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <spawn.h>
#include <stdexcept>
#include <thread>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace nhoe {
namespace {

struct PortalSelection {
    GMainLoop* loop = nullptr;
    std::optional<fs::path> selected;
    bool timed_out = false;
};

void portal_response(GDBusConnection*, const char*, const char*, const char*, const char*,
                     GVariant* response, gpointer data) {
    auto& choice = *static_cast<PortalSelection*>(data);
    guint32 code = 0;
    GVariant* results = nullptr;
    g_variant_get(response, "(u@a{sv})", &code, &results);
    if (code == 0) {
        GVariant* uris = g_variant_lookup_value(results, "uris", G_VARIANT_TYPE_STRING_ARRAY);
        if (uris && g_variant_n_children(uris) == 1) {
            const char* uri = nullptr;
            g_variant_get_child(uris, 0, "&s", &uri);
            gchar* host = nullptr;
            gchar* filename = g_filename_from_uri(uri, &host, nullptr);
            if (filename && (!host || g_ascii_strcasecmp(host, "localhost") == 0)) {
                choice.selected = fs::path(filename);
            }
            g_free(host);
            g_free(filename);
        }
        if (uris) {
            g_variant_unref(uris);
        }
    } else if (code == 1) {
        choice.selected = fs::path{};
    }
    g_variant_unref(results);
    g_main_loop_quit(choice.loop);
}

std::optional<fs::path> portal_picker(bool folder, const fs::path& initial) {
    constexpr auto service = "org.freedesktop.portal.Desktop";
    constexpr auto desktop = "/org/freedesktop/portal/desktop";
    constexpr auto request = "org.freedesktop.portal.Request";
    const std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> bus(
        g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr), g_object_unref);
    if (!bus) {
        return {};
    }
    const std::string token = "nhoe_" + std::to_string(g_random_int());
    const auto* unique_name = g_dbus_connection_get_unique_name(bus.get());
    if (!unique_name || unique_name[0] != ':') {
        return {};
    }
    std::string sender(unique_name + 1);
    std::replace(sender.begin(), sender.end(), '.', '_');
    const std::string path = std::string(desktop) + "/request/" + sender + "/" + token;
    const std::unique_ptr<GMainLoop, decltype(&g_main_loop_unref)> loop(
        g_main_loop_new(nullptr, FALSE), g_main_loop_unref);
    PortalSelection selection{loop.get(), {}, false};
    const auto subscription = g_dbus_connection_signal_subscribe(bus.get(), service, request, "Response",
        path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, portal_response, &selection, nullptr);

    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
    g_variant_builder_add(&options, "{sv}", "directory", g_variant_new_boolean(folder));
    g_variant_builder_add(&options, "{sv}", "current_folder", g_variant_new_bytestring(initial.c_str()));
    const std::unique_ptr<GVariant, decltype(&g_variant_unref)> result(g_dbus_connection_call_sync(
        bus.get(), service, desktop, "org.freedesktop.portal.FileChooser", "OpenFile",
        g_variant_new("(ssa{sv})", "", folder ? "Choose the Elite Dangerous folder" : "Choose a release ZIP", &options),
        G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr), g_variant_unref);
    if (result) {
        const char* handle = nullptr;
        g_variant_get(result.get(), "(&o)", &handle);
        if (path == handle) {
            const auto timeout = g_timeout_add_seconds(300, [](gpointer data) -> gboolean {
                auto& choice = *static_cast<PortalSelection*>(data);
                choice.timed_out = true;
                g_main_loop_quit(choice.loop);
                return G_SOURCE_REMOVE;
            }, &selection);
            g_main_loop_run(loop.get());
            if (!selection.timed_out) {
                g_source_remove(timeout);
            }
        }
        if (path != handle || selection.timed_out) {
            g_dbus_connection_call(bus.get(), service, handle, request, "Close", nullptr, nullptr,
                                   G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr, nullptr);
        }
    }
    g_dbus_connection_signal_unsubscribe(bus.get(), subscription);
    return selection.selected;
}

int launch(std::vector<std::string>& args, pid_t& process, const posix_spawn_file_actions_t* actions = nullptr) {
    std::vector<char*> argv;
    for (auto& value : args) {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);
    const auto* host_library_path = std::getenv("EDUP_NHOE_HOST_LIBRARY_PATH");
    if (!host_library_path) {
        return posix_spawnp(&process, argv.front(), actions, nullptr, argv.data(), environ);
    }

    std::vector<char*> child_environment;
    for (auto current = environ; *current; ++current) {
        const std::string_view variable(*current);
        if (variable.substr(0, 16) != "LD_LIBRARY_PATH=" &&
            variable.substr(0, 28) != "EDUP_NHOE_HOST_LIBRARY_PATH=") {
            child_environment.push_back(*current);
        }
    }
    std::string library_path = "LD_LIBRARY_PATH=" + std::string(host_library_path);
    if (*host_library_path) {
        child_environment.push_back(library_path.data());
    }
    child_environment.push_back(nullptr);
    return posix_spawnp(&process, argv.front(), actions, nullptr, argv.data(), child_environment.data());
}

std::optional<fs::path> picker(std::vector<std::string> command) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        throw std::runtime_error("Cannot open the folder picker. Enter the path in the game field.");
    }
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        throw std::runtime_error("Cannot open the folder picker. Enter the path in the game field.");
    }
    pid_t process = 0;
    const auto redirect = posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    const auto close_read = posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    const auto close_write = posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
    const auto started = redirect == 0 && close_read == 0 && close_write == 0 ?
                         launch(command, process, &actions) : EIO;
    posix_spawn_file_actions_destroy(&actions);
    close(pipe_fds[1]);
    if (started != 0) {
        close(pipe_fds[0]);
        return std::nullopt;
    }

    std::string selected;
    char buffer[4096];
    for (;;) {
        const auto count = ::read(pipe_fds[0], buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        if (selected.size() < 32768) {
            selected.append(buffer, static_cast<std::size_t>(count));
        }
    }
    close(pipe_fds[0]);
    int result = 0;
    pid_t waited = -1;
    do {
        waited = waitpid(process, &result, 0);
    } while (waited == -1 && errno == EINTR);
    if (waited != process || !WIFEXITED(result) || WEXITSTATUS(result) > 1) {
        return std::nullopt;
    }
    if (WEXITSTATUS(result) != 0 || selected.empty() || selected.size() >= 32768) {
        return fs::path{};
    }
    if (selected.back() == '\n') {
        selected.pop_back();
    }
    return fs::path(selected);
}

} // namespace

fs::path choose_path(bool folder, const fs::path& initial) {
    const auto start = initial.is_absolute() ? initial : home();
    if (const auto chosen = portal_picker(folder, start)) {
        return *chosen;
    }
    std::vector<std::string> zenity = {"zenity", "--file-selection", "--title",
        folder ? "Choose the Elite Dangerous folder" : "Choose a release ZIP", "--filename=" + utf8(start) + "/"};
    if (folder) {
        zenity.emplace_back("--directory");
    } else {
        zenity.emplace_back("--file-filter=Release ZIPs | *.zip");
    }
    if (const auto chosen = picker(zenity)) {
        return *chosen;
    }
    std::vector<std::string> kdialog = {"kdialog", folder ? "--getexistingdirectory" : "--getopenfilename",
                                        utf8(start)};
    if (!folder) {
        kdialog.emplace_back("*.zip|Release ZIPs");
    }
    if (const auto chosen = picker(kdialog)) {
        return *chosen;
    }
    throw std::runtime_error(folder ? "This desktop has no folder picker. Enter the folder into the game field."
                                    : "This desktop has no file picker. Use install --from-zip in the terminal.");
}

static void open_on_desktop(const std::string& target, const char* error) {
    std::vector<std::string> command = {"xdg-open", target};
    pid_t child = 0;
    if (launch(command, child) != 0) {
        throw std::runtime_error(error);
    }
    // The opener may keep running as long as an editor window is open.
    std::thread([child] {
        while (waitpid(child, nullptr, 0) == -1 && errno == EINTR) {}
    }).detach();
}

void open_path(const fs::path& path) {
    open_on_desktop(utf8(fs::absolute(path)), "Cannot open this file or folder in the desktop.");
}

void open_url(const char* url) {
    open_on_desktop(url, "Cannot open the guide in your browser.");
}

bool portable_installer() {
    const auto writable = [](const fs::path& path) {
        struct stat info{};
        return lstat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
               info.st_uid == geteuid() && info.st_nlink == 1 && access(path.c_str(), R_OK | W_OK) == 0 &&
               access(path.parent_path().c_str(), W_OK | X_OK) == 0;
    };
    const auto image = running_appimage();
    if (!image.empty()) return writable(image) && access(image.c_str(), X_OK) == 0;
    const auto exe = executable_path();
    const auto prefix = exe.parent_path().parent_path();
    return prefix != "/usr" && prefix != "/usr/local" && exe == prefix / "bin/edup-nhoe-installer" &&
           writable(exe) && writable(prefix / "share/edup-nhoe/payload.zip");
}

static bool package_command(std::vector<std::string> args, const std::string& expected = {}) {
    std::vector<const char*> argv;
    for (const auto& arg : args) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    std::unique_ptr<GSubprocess, decltype(&g_object_unref)> process(g_subprocess_newv(
        argv.data(), expected.empty() ? G_SUBPROCESS_FLAGS_NONE : G_SUBPROCESS_FLAGS_STDOUT_PIPE, nullptr),
        g_object_unref);
    if (!process) return false;
    if (expected.empty()) return g_subprocess_wait_check(process.get(), nullptr, nullptr);
    gchar* output = nullptr;
    const bool ok = g_subprocess_communicate_utf8(process.get(), nullptr, nullptr, &output, nullptr, nullptr)
                    && g_subprocess_get_successful(process.get()) && output && output == expected;
    g_free(output);
    return ok;
}

bool arch_installer_owned() {
    return package_command({"/usr/bin/pacman", "-Qqo", "/usr/bin/edup-nhoe-installer"}, "edup-nhoe-bin\n");
}

void allow_xbox_access() {
    // The rule travels as an argument so root never reads a file the user can change.
    constexpr auto script =
        "umask 022 && mkdir -p /etc/udev/rules.d && "
        "printf %s \"$1\" > /etc/udev/rules.d/74-edup-nhoe-xbox.rules && "
        "udevadm control --reload && udevadm trigger --settle --action=change --subsystem-match=hidraw";
    if (!package_command({"/usr/bin/pkexec", "/bin/sh", "-c", script, "sh", xbox_udev_rules}) || xbox_access_blocked())
        throw std::runtime_error("Trigger motors are still off. Choose Enable trigger motors to retry, "
                                 "or follow the Linux HID access guide.");
}

static void upgrade_package(SystemPackage package, const std::string& bytes, std::string version) {
    std::unique_ptr<gchar, decltype(&g_free)> tmp(g_dir_make_tmp("edup-nhoe-XXXXXX", nullptr), g_free);
    if (!tmp) throw std::runtime_error("Cannot stage the installer update.");
    const fs::path dir(tmp.get());
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{dir};
    const auto preview = version.find("-preview.");
    if (package == SystemPackage::Arch) {
        if (!arch_installer_owned())
            throw std::runtime_error("Only the edup-nhoe-bin package can be upgraded here.");
        if (preview != version.npos) version.replace(preview, 9, "preview");
        const auto recipe = dir / "release.tar.gz";
        const auto built = dir / ("edup-nhoe-bin-" + version + "-1-x86_64.pkg.tar.zst");
        const auto expected = "edup-nhoe-bin " + version + "-1\n";
        atomic_write(recipe, bytes, false, false, true);
        if (!package_command({"/usr/bin/tar", "-xzf", recipe.string(), "-C", dir.string(), "PKGBUILD"}) ||
            !package_command({"/usr/bin/env", "PKGDEST=" + dir.string(), "SRCDEST=" + dir.string(),
                              "BUILDDIR=" + dir.string(), "PKGEXT=.pkg.tar.zst", "/usr/bin/makepkg",
                              "--dir", dir.string(), "--nosign"}) ||
            !plain_file(built) || !package_command({"/usr/bin/pacman", "-Qp", built.string()}, expected))
            throw std::runtime_error("Cannot build or verify edup-nhoe-bin. Check your Arch build tools and connection.");
        if (package_command({"/usr/bin/pkexec", "/usr/bin/pacman", "-U", "--noconfirm", built.string()}) &&
            package_command({"/usr/bin/pacman", "-Q", "edup-nhoe-bin"}, expected)) return;
    } else {
        const auto deb = dir / "edup-nhoe-installer.deb";
        atomic_write(deb, bytes, false, false, true);
        if (preview != version.npos) version.replace(preview, 9, "~preview");
        const auto matches = [&](const char* tool, const std::string& target) {
            return package_command({tool, "--show", "--showformat=${Package} ${Version} ${Architecture}", target},
                                   "edup-nhoe-installer " + version + " amd64");
        };
        if (!matches("/usr/bin/dpkg-deb", deb.string()))
            throw std::runtime_error("The Debian package does not match the installer release.");
        if (package_command({"/usr/bin/pkexec", "/usr/bin/apt-get", "--only-upgrade", "--no-remove",
                             "-y", "install", deb.string()}) &&
            matches("/usr/bin/dpkg-query", "edup-nhoe-installer")) return;
    }
    throw std::runtime_error("Installer upgrade cancelled or failed. Retry the update or use your package manager.");
}

void restart_installer(const std::string& bytes, const std::string& version) {
    const auto image = running_appimage();
    const auto exe = image.empty() ? executable_path() : image;
    if (const auto package = system_package(); package != SystemPackage::Unmanaged) {
        upgrade_package(package,bytes,version);
        std::vector<std::string> command{exe.string()};
        pid_t child{};
        if (launch(command,child)) throw std::runtime_error("Installer updated. Reopen it from the applications menu.");
        SDL_Event quit{};
        quit.type = SDL_QUIT;
        SDL_PushEvent(&quit);
        return;
    }
    if (!portable_installer())
        throw std::runtime_error("Use a portable installer you own or update through your package manager.");

    const auto previous = read(exe);
    std::string binary, payload, old_payload;
    if (!image.empty()) {
        if (previous.size() < 11 || bytes.size() < 11 ||
            previous.substr(8, 3) != "AI\x02" || bytes.substr(8, 3) != "AI\x02")
            throw std::runtime_error("Expected a Linux AppImage.");
    } else {
        // Update only the executable and bundled ZIP in a user-extracted release.
        std::unique_ptr<gchar, decltype(&g_free)> tmp(g_dir_make_tmp("edup-nhoe-XXXXXX", nullptr), g_free);
        if (!tmp) throw std::runtime_error("Cannot stage the installer update.");
        const fs::path root(tmp.get());
        struct Cleanup {
            fs::path dir;
            ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
        } cleanup{root};
        atomic_write(root / "release.tar.gz", bytes);
        std::vector<std::string> unpack{"tar", "-xzf", (root / "release.tar.gz").string(),
            "-C", root.string(), "usr/bin/edup-nhoe-installer", "usr/share/edup-nhoe/payload.zip"};
        pid_t pid{};
        int status{};
        if (launch(unpack, pid)) throw std::runtime_error("Cannot start tar to unpack the Linux installer.");
        pid_t waited;
        do { waited = waitpid(pid, &status, 0); } while (waited == -1 && errno == EINTR);
        if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("Cannot unpack the Linux installer.");
        binary = read(contained(root, "usr/bin/edup-nhoe-installer"));
        payload = read(contained(root, "usr/share/edup-nhoe/payload.zip"));
        if (verify_payload(payload).version != version)
            throw std::runtime_error("The bundled mod does not match the installer release.");
        old_payload = bundled_zip();
    }

    const auto zip = exe.parent_path().parent_path() / "share/edup-nhoe/payload.zip";
    std::vector<std::string> command{exe.string()};
    constexpr long fuse_magic = 0x65735546; // Older Linux headers omit FUSE_SUPER_MAGIC.
    struct statfs mount{};
    if (!image.empty() && !std::getenv("APPIMAGE_EXTRACT_AND_RUN") &&
        statfs(environment("APPDIR").c_str(), &mount) == 0 && mount.f_type != fuse_magic)
        command.emplace_back("--appimage-extract-and-run");
    if (image.empty()) atomic_write(zip, payload, false, true);
    try {
        atomic_write(exe, image.empty() ? binary : bytes, true, true);
        pid_t child{};
        if (launch(command, child)) {
            atomic_write(exe, previous, true, true);
            throw std::runtime_error("Cannot restart the updated installer.");
        }
    } catch (...) {
        if (image.empty()) atomic_write(zip, old_payload, false, true);
        throw;
    }
    SDL_Event quit{};
    quit.type = SDL_QUIT;
    SDL_PushEvent(&quit);
}

int run_gui() {
    edtrace::PrepareLinuxControllerDiscovery();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        throw std::runtime_error(SDL_GetError());
    }
    struct Shutdown {
        ~Shutdown() { SDL_Quit(); }
    } shutdown;
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    const auto flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    float dpi = 0;
    float scale = 1;
    if (SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr) == 0) {
        scale = std::clamp(dpi / 96.0f, 1.0f, 2.0f);
    }
    int width = static_cast<int>(1050 * scale);
    int height = static_cast<int>(720 * scale);
    SDL_Rect bounds{};
    if (SDL_GetDisplayUsableBounds(0, &bounds) == 0 && bounds.w > 0 && bounds.h > 0) {
        width = std::min(width, std::max(490, bounds.w * 9 / 10));
        height = std::min(height, std::max(380, bounds.h * 9 / 10));
    }
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("EDUP-NHOE Installer", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                         width, height, flags), SDL_DestroyWindow);
    if (!window) {
        throw std::runtime_error(SDL_GetError());
    }
    SDL_SetWindowMinimumSize(window.get(), 490, 380);
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
        SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC), SDL_DestroyRenderer);
    if (!renderer) {
        renderer.reset(SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    }
    if (!renderer) {
        throw std::runtime_error(SDL_GetError());
    }
    int win_w = 0, win_h = 0, out_w = 0, out_h = 0;
    SDL_GetWindowSize(window.get(), &win_w, &win_h);
    SDL_GetRendererOutputSize(renderer.get(), &out_w, &out_h);
    const float fb_scale = (win_w > 0 && out_w > win_w) ? static_cast<float>(out_w) / static_cast<float>(win_w) : 1.0f;
    const float ui_scale = std::clamp(scale / fb_scale, 1.0f, 2.0f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    configure_ui(ui_scale);
    ImGui_ImplSDL2_InitForSDLRenderer(window.get(), renderer.get());
    ImGui_ImplSDLRenderer2_Init(renderer.get());
    bool done = false;
    while (!done) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT ||
                (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE)) {
                done = true;
            }
        }
        if (done) {
            break;
        }
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        render_ui();
        ImGui::Render();
        const auto& io = ImGui::GetIO();
        SDL_RenderSetScale(renderer.get(), io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer.get(), 16, 26, 37, 255);
        SDL_RenderClear(renderer.get());
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer.get());
        SDL_RenderPresent(renderer.get());
        SDL_Delay(12);
    }
    shutdown_ui();
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    return 0;
}

} // namespace nhoe
