#include "installer.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <tlhelp32.h>
#else
#include <fcntl.h>
#include <openssl/evp.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nhoe {
namespace {

[[noreturn]] void file_error(const char* operation, const fs::path& path) {
#ifdef _WIN32
    const std::error_code error(static_cast<int>(GetLastError()), std::system_category());
#else
    const std::error_code error(errno, std::generic_category());
#endif
    throw fs::filesystem_error(operation, path, error);
}

#ifdef _WIN32
fs::path known_folder(REFKNOWNFOLDERID id) {
    wchar_t* value = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &value))) {
        throw std::runtime_error("Cannot locate this user's folders.");
    }
    fs::path path(value);
    CoTaskMemFree(value);
    return path;
}
#endif

class Hash {
public:
    Hash() {
#ifdef _WIN32
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
            throw std::runtime_error("Cannot start SHA-256.");
        }
        if (BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
            throw std::runtime_error("Cannot start SHA-256.");
        }
#else
        if (!context_ || EVP_DigestInit_ex(context_.get(), EVP_sha256(), nullptr) != 1) {
            throw std::runtime_error("Cannot start SHA-256.");
        }
#endif
    }

    ~Hash() {
#ifdef _WIN32
        BCryptDestroyHash(hash_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
#endif
    }

    void add(std::string_view data) {
#ifdef _WIN32
        const auto* bytes = reinterpret_cast<const unsigned char*>(data.data());
        if (data.size() > UINT32_MAX ||
            BCryptHashData(hash_, const_cast<unsigned char*>(bytes), static_cast<ULONG>(data.size()), 0) < 0) {
#else
        if (EVP_DigestUpdate(context_.get(), data.data(), data.size()) != 1) {
#endif
            throw std::runtime_error("Cannot compute SHA-256.");
        }
    }

    std::array<unsigned char, 32> finish_bytes() {
        std::array<unsigned char, 32> output{};
#ifdef _WIN32
        const auto ok = BCryptFinishHash(hash_, output.data(), static_cast<ULONG>(output.size()), 0) >= 0;
#else
        const auto ok = EVP_DigestFinal_ex(context_.get(), output.data(), nullptr) == 1;
#endif
        if (!ok) {
            throw std::runtime_error("Cannot complete SHA-256.");
        }
        return output;
    }

    std::string finish() {
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        result.reserve(64);
        for (auto value : finish_bytes()) {
            result.push_back(hex[value >> 4]);
            result.push_back(hex[value & 15]);
        }
        return result;
    }

private:
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
#else
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context_{EVP_MD_CTX_new(), EVP_MD_CTX_free};
#endif
};

bool linked(const fs::path& path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(fs::symlink_status(path));
#endif
}

#ifndef _WIN32
bool running_pid(const fs::path& path) {
    std::ifstream stream(path);
    std::string pid;
    stream >> pid;
    if (pid.empty() || pid == "0" || pid.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    const auto proc = fs::path("/proc") / pid;
    std::error_code error;
    if (!fs::is_directory(proc, error)) {
        return false;
    }
    std::ifstream comm(proc / "comm");
    std::string name;
    if (std::getline(comm, name) && (name == "steam" || name == "steamwebhelper")) {
        return true;
    }
    const auto executable = fs::read_symlink(proc / "exe", error);
    const auto exe_name = executable.filename().string();
    return !error && (exe_name == "steam" || exe_name == "steamwebhelper");
}

template<class Predicate>
std::string find_process(Predicate matches, bool inspect_wine_command = false) {
    for (const auto& entry : fs::directory_iterator("/proc")) {
        const auto pid = utf8(entry.path().filename());
        if (pid.empty() || pid.find_first_not_of("0123456789") != std::string::npos) {
            continue;
        }
        std::ifstream comm(entry.path() / "comm");
        std::string name;
        if (std::getline(comm, name) && matches(name)) {
            return name;
        }

        std::error_code error;
        const auto executable = fs::read_symlink(entry.path() / "exe", error);
        if (!error && matches(executable.filename().string())) {
            return executable.filename().string();
        }
        if (!inspect_wine_command) {
            continue;
        }
        std::ifstream command_line(entry.path() / "cmdline", std::ios::binary);
        std::string arg;
        const auto extract_exe = [](const std::string& argument) {
            auto token = argument;
            const auto exe = lower(token).find(".exe");
            if (exe != token.npos &&
                (exe + 4 == token.size() || token[exe + 4] == ' ' || token[exe + 4] == '\t' || token[exe + 4] == '"')) {
                token.resize(exe + 4);
            }
            const auto slash = token.find_last_of("/\\");
            return token.substr(slash == token.npos ? 0 : slash + 1);
        };
        for (unsigned index = 0; index < 8 && std::getline(command_line, arg, '\0'); ++index) {
            auto base = extract_exe(arg);
            if (matches(base)) {
                return base;
            }
            if (base != "wine" && base != "wine64" && base != "wine-preloader" && base != "wine64-preloader") {
                break;
            }
        }
    }
    return {};
}
#endif

} // namespace

std::string utf8(const fs::path& path) {
    return path.generic_u8string();
}

std::string lower(std::string value) {
    for (auto& c : value) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c + ('a' - 'A'));
        }
    }
    return value;
}

fs::path environment(const char* name) {
#ifdef _WIN32
    const auto wide = fs::path(name).wstring();
    const auto count = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
    if (!count) {
        return {};
    }
    std::wstring value(count, L'\0');
    const auto written = GetEnvironmentVariableW(wide.c_str(), value.data(), count);
    if (!written || written >= count) {
        return {};
    }
    value.resize(written);
    return fs::path(value);
#else
    const auto* value = std::getenv(name);
    return value ? fs::path(value) : fs::path{};
#endif
}

fs::path home() {
#ifdef _WIN32
    return known_folder(FOLDERID_Profile);
#else
    const auto path = environment("HOME");
    if (!path.is_absolute()) {
        throw std::runtime_error("Set HOME to this user's absolute home folder.");
    }
    return path;
#endif
}

fs::path config_directory() {
#ifdef _WIN32
    return known_folder(FOLDERID_LocalAppData) / "EDUP-NHOE";
#else
    const auto path = environment("XDG_CONFIG_HOME");
    return (path.is_absolute() ? path : home() / ".config") / "edup-nhoe";
#endif
}

fs::path cache_directory() {
#ifdef _WIN32
    return config_directory() / "cache";
#else
    const auto path = environment("XDG_CACHE_HOME");
    return (path.is_absolute() ? path : home() / ".cache") / "edup-nhoe";
#endif
}

std::string read(const fs::path& path, std::size_t limit) {
    const auto size = fs::file_size(path);
    if (size > limit) {
        throw std::runtime_error("File exceeds the size limit: " + utf8(path));
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream || !stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad()) {
        throw std::runtime_error("Cannot read a complete file: " + utf8(path));
    }
    return bytes;
}

std::optional<std::string> read_if_exists(const fs::path& path, std::size_t limit) {
    if (!path_exists(path)) {
        return {};
    }
    if (!plain_file(path)) {
        throw std::runtime_error("Expected a regular file: " + utf8(path));
    }
    return read(path, limit);
}

std::string digest(std::string_view bytes) {
    Hash hash;
    hash.add(bytes);
    return hash.finish();
}

std::array<unsigned char, 32> digest_bytes(std::string_view bytes) {
    Hash hash;
    hash.add(bytes);
    return hash.finish_bytes();
}

std::string digest_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Cannot open for verification: " + utf8(path));
    }
    Hash hash;
    std::array<char, 128 * 1024> block{};
    while (stream) {
        stream.read(block.data(), block.size());
        hash.add({block.data(), static_cast<std::size_t>(stream.gcount())});
    }
    if (stream.bad() || !stream.eof()) {
        throw std::runtime_error("Cannot verify file: " + utf8(path));
    }
    return hash.finish();
}

bool is_digest(std::string_view hash) {
    return hash.size() == 64 && hash.find_first_not_of("0123456789abcdef") == hash.npos;
}

bool plain_file(const fs::path& path) {
    return fs::is_regular_file(fs::symlink_status(path)) && !linked(path);
}

bool path_exists(const fs::path& path) {
    return fs::exists(fs::symlink_status(path)) || linked(path);
}

fs::path contained(const fs::path& root, std::string_view relative) {
    if (relative.empty() || relative.find_first_of("\\:") != relative.npos ||
        relative.find('\0') != relative.npos) {
        throw std::runtime_error("Invalid relative file path.");
    }
    const auto local = fs::u8path(relative);
    if (local.has_root_path()) {
        throw std::runtime_error("Expected a relative file path.");
    }
    auto result = root;
    for (const auto& segment : local) {
        if (segment.empty() || segment == "." || segment == "..") {
            throw std::runtime_error("Invalid relative file path.");
        }
        result /= segment;
        if (linked(result)) {
            throw std::runtime_error("A symbolic link or junction blocks this operation: " + utf8(result));
        }
    }
    return result;
}

void sync_directory(const fs::path& path) {
#ifndef _WIN32
    const auto fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd == -1) {
        file_error("Open directory", path);
    }
    const auto result = ::fsync(fd);
    const auto saved_errno = errno;
    ::close(fd);
    if (result != 0 && saved_errno != EINVAL && saved_errno != EOPNOTSUPP) {
        errno = saved_errno;
        file_error("Flush directory", path);
    }
#else
    (void)path;
#endif
}

void atomic_write(const fs::path& path, std::string_view bytes, bool executable, bool preserve_mode, bool owner_only) {
    if (path_exists(path) && !plain_file(path)) {
        throw std::runtime_error("Expected a regular file: " + utf8(path));
    }

#ifdef _WIN32
    (void)executable;
    (void)preserve_mode;
    (void)owner_only;
    std::random_device random;
    auto temporary = path.parent_path() / (".edup-write-" + std::to_string(random()) +
                                           "-" + std::to_string(random()));
    HANDLE fd = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (fd == INVALID_HANDLE_VALUE) {
        file_error("Create temporary file", temporary);
    }
    try {
        while (!bytes.empty()) {
            const auto count = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(fd, bytes.data(), count, &written, nullptr) || written != count) {
                file_error("Write temporary file", temporary);
            }
            bytes.remove_prefix(count);
        }
        if (!FlushFileBuffers(fd)) {
            file_error("Flush temporary file", temporary);
        }
        CloseHandle(fd);
        fd = INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            file_error("Replace file", path);
        }
    } catch (...) {
        if (fd != INVALID_HANDLE_VALUE) {
            CloseHandle(fd);
        }
        DeleteFileW(temporary.c_str());
        throw;
    }
#else
    auto pattern = utf8(path.parent_path() / ".edup-write-XXXXXX");
    auto fd = ::mkstemp(pattern.data());
    if (fd == -1) {
        file_error("Create temporary file", path);
    }
    const fs::path temporary(pattern);
    try {
        struct stat metadata{};
        mode_t mode = executable ? 0755 : 0644;
        if (preserve_mode && ::stat(path.c_str(), &metadata) == 0) {
            mode = metadata.st_mode & 0777;
        }
        if (owner_only) {
            mode &= 0700;
        }
        if (::fchmod(fd, mode) != 0) {
            file_error("Set file permissions", temporary);
        }
        while (!bytes.empty()) {
            const auto written = ::write(fd, bytes.data(), bytes.size());
            if (written < 0 && errno == EINTR) {
                continue;
            }
            if (written <= 0) {
                file_error("Write temporary file", temporary);
            }
            bytes.remove_prefix(static_cast<std::size_t>(written));
        }
        if (::fsync(fd) != 0) {
            file_error("Flush temporary file", temporary);
        }
        const auto closed = ::close(fd);
        fd = -1;
        if (closed != 0) {
            file_error("Close temporary file", temporary);
        }
        fs::rename(temporary, path);
        sync_directory(path.parent_path());
    } catch (...) {
        if (fd != -1) {
            ::close(fd);
        }
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw;
    }
#endif
}

void remove_file(const fs::path& path) {
    if (!path_exists(path)) {
        return;
    }
    if (!plain_file(path)) {
        throw std::runtime_error("Expected a regular file: " + utf8(path));
    }
    fs::remove(path);
    sync_directory(path.parent_path());
}

Lock::Lock(const fs::path& path) {
#ifdef _WIN32
    handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE) {
        file_error("Cannot lock the installation", path);
    }
#else
    handle_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (handle_ == -1) {
        file_error("Cannot open the installation lock", path);
    }
    struct stat metadata{};
    if (::fstat(handle_, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_nlink != 1 ||
        ::flock(handle_, LOCK_EX | LOCK_NB) != 0) {
        ::close(handle_);
        throw std::runtime_error("Cannot lock the installation. Close any other installer window.");
    }
#endif
}

Lock::~Lock() {
#ifdef _WIN32
    CloseHandle(handle_);
#else
    ::close(handle_);
#endif
}

std::string running_game(GameCheck check) {
    const auto recognized_game_process = [check](std::string name) {
        name = lower(name);
        return name == "elitedangerous64.exe" || name == "ed-vr-haptics" || name == "ed-vr-haptics.exe" ||
               (check == GameCheck::FileChange && (name == "edlaunch.exe" || name == "min-ed-launcher"));
    };
#ifdef _WIN32
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("Cannot check whether Elite is running.");
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::string result;
    if (!Process32FirstW(snapshot, &entry)) {
        CloseHandle(snapshot);
        throw std::runtime_error("Cannot check whether Elite is running.");
    }
    do {
        const auto name = utf8(fs::path(entry.szExeFile));
        if (recognized_game_process(name)) {
            result = name;
            break;
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return result;
#else
    return find_process(recognized_game_process, true);
#endif
}

bool steam_running(const fs::path& root) {
#ifdef _WIN32
    (void)root;
    throw std::runtime_error("Steam Launch Options integration is available on Linux.");
#else
    return running_pid(root / "steam.pid") || running_pid(home() / ".steam/steam.pid") ||
           !find_process([](const std::string& name) {
               return name == "steam" || name == "steamwebhelper";
           }).empty();
#endif
}

void require_game_stopped(GameCheck check) {
    const auto process = running_game(check);
    if (!process.empty()) {
        throw std::runtime_error("Close " + process + " and try again.");
    }
}

fs::path executable_path() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!count || count == path.size()) {
        throw std::runtime_error("Cannot locate the installer executable.");
    }
    path.resize(count);
    return fs::path(path);
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}

std::string bundled_zip() {
#ifdef _WIN32
    const auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(101), RT_RCDATA);
    if (!resource) {
        throw std::runtime_error("This build has no bundled package. Select a release ZIP.");
    }
    const auto size = SizeofResource(nullptr, resource);
    const auto* data = static_cast<const char*>(LockResource(LoadResource(nullptr, resource)));
    if (!data || size == 0 || size > package_limit) {
        throw std::runtime_error("Cannot read the bundled package.");
    }
    return {data, size};
#else
    const auto binary = executable_path().parent_path();
    for (const auto& name : {binary / "../share/edup-nhoe/payload.zip", binary / "payload.zip"}) {
        if (fs::is_regular_file(name)) {
            return read(name);
        }
    }
    throw std::runtime_error("This build has no bundled package. Select a release ZIP.");
#endif
}

} // namespace nhoe
