#include "installer.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#include <unistd.h>
#endif

namespace nhoe {
SystemPackage system_package() {
#ifndef _WIN32
    if (executable_path() == "/usr/bin/edup-nhoe-installer" && access("/usr/bin/pkexec", X_OK) == 0) {
        if (plain_file("/var/lib/dpkg/info/edup-nhoe-installer.list") && access("/usr/bin/apt-get", X_OK) == 0)
            return SystemPackage::Debian;
        if (access("/usr/bin/pacman", X_OK) == 0 && access("/usr/bin/makepkg", X_OK) == 0 &&
            access("/usr/bin/fakeroot", X_OK) == 0)
            return SystemPackage::Arch;
    }
#endif
    return SystemPackage::Unmanaged;
}
#ifndef _WIN32
fs::path running_appimage() {
    const auto image = environment("APPIMAGE");
    const auto root = environment("APPDIR");
    std::error_code ec;
    if (image.is_absolute() && root.is_absolute() &&
        fs::equivalent(root / "usr/bin/edup-nhoe-installer", executable_path(), ec)) return image;
    return {};
}
#endif

namespace {

constexpr std::string_view api = "https://api.github.com/repos/Fenris159/EDUP-NHOE/releases?per_page=100";
constexpr std::string_view downloads = "https://github.com/Fenris159/EDUP-NHOE/releases/download/";
constexpr char user_agent[] = "EDUP-NHOE-Installer";

struct Url {
    std::string host, target;
};

Url allowed_url(std::string_view url, bool asset, bool redirect) {
    constexpr auto scheme = std::string_view("https://");
    if (url.substr(0, scheme.size()) != scheme || url.size() > 16 * 1024 ||
        url.find_first_of("\r\n\t \\#") != url.npos || url.find('\0') != url.npos) {
        throw std::runtime_error("GitHub returned an invalid HTTPS address.");
    }
    url.remove_prefix(scheme.size());
    const auto slash = url.find('/');
    const auto host = url.substr(0, slash);
    const auto target = slash == url.npos ? std::string_view{} : url.substr(slash);
    const bool beginning = asset ? host == "github.com" &&
        target.compare(0, sizeof("/Fenris159/EDUP-NHOE/releases/download/") - 1,
                       "/Fenris159/EDUP-NHOE/releases/download/") == 0 :
        host == "api.github.com" && target == "/repos/Fenris159/EDUP-NHOE/releases?per_page=100";
    const bool cdn = asset && redirect &&
        (host == "release-assets.githubusercontent.com" || host == "objects.githubusercontent.com" ||
         host == "github-releases.githubusercontent.com");
    if ((!beginning && !cdn) || target.empty()) {
        throw std::runtime_error("GitHub returned a download address outside the release allowlist.");
    }
    return {std::string(host), std::string(target)};
}

struct Response {
    long code = 0;
    std::string body, location;
};

#ifdef _WIN32
struct CloseHttp {
    void operator()(void* handle) const { WinHttpCloseHandle(handle); }
};
using Http = std::unique_ptr<void, CloseHttp>;

Http require(HINTERNET handle) {
    if (!handle) {
        throw std::runtime_error("Cannot connect to GitHub. Check the network and try again.");
    }
    return Http(handle);
}

std::wstring http_wide(std::string_view value) {
    const auto length = static_cast<int>(value.size());
    const auto size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), length, nullptr, 0);
    if (size <= 0) {
        throw std::runtime_error("GitHub returned an invalid HTTPS address.");
    }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), length, result.data(), size) != size) {
        throw std::runtime_error("Cannot read the GitHub HTTPS address.");
    }
    return result;
}

std::string http_utf8(std::wstring_view value) {
    const auto length = static_cast<int>(value.size());
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        throw std::runtime_error("GitHub returned an invalid download redirect.");
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), length, result.data(), size, nullptr, nullptr) != size) {
        throw std::runtime_error("Cannot read the GitHub download redirect.");
    }
    return result;
}

Response request(std::string_view, const Url& url, std::size_t limit) {
    const auto session = require(WinHttpOpen(L"EDUP-NHOE-Installer", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    const auto host = http_wide(url.host);
    const auto target = http_wide(url.target);
    if (!WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 15000)) {
        throw std::runtime_error("Cannot configure the GitHub request timeouts.");
    }
    const auto connection = require(WinHttpConnect(session.get(), host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    const auto query = require(WinHttpOpenRequest(connection.get(), L"GET", target.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    DWORD options = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
    if (!WinHttpSetOption(query.get(), WINHTTP_OPTION_DISABLE_FEATURE, &options, sizeof(options)) ||
        !WinHttpSendRequest(query.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(query.get(), nullptr)) {
        throw std::runtime_error("GitHub did not respond. The bundled package is available offline.");
    }

    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(query.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        throw std::runtime_error("Cannot read the GitHub response status.");
    }
    Response result;
    result.code = status;
    if (status >= 300 && status < 400) {
        size = 0;
        WinHttpQueryHeaders(query.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                            nullptr, &size, WINHTTP_NO_HEADER_INDEX);
        if (size < sizeof(wchar_t) || size > 32 * 1024) {
            throw std::runtime_error("GitHub returned an invalid redirect.");
        }
        std::wstring location(size / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryHeaders(query.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                 location.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
            throw std::runtime_error("Cannot read the GitHub download redirect.");
        }
        location.resize(wcsnlen(location.c_str(), location.size()));
        result.location = http_utf8(location);
        return result;
    }

    char block[32 * 1024];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    if (status == 200) {
        for (;;) {
            DWORD count = 0;
            if (std::chrono::steady_clock::now() >= deadline ||
                !WinHttpReadData(query.get(), block, sizeof(block), &count)) {
                throw std::runtime_error("The GitHub download timed out or stopped early.");
            }
            if (count == 0) {
                break;
            }
            if (count > limit - result.body.size()) {
                throw std::runtime_error("The GitHub download exceeds the size limit.");
            }
            result.body.append(block, count);
        }
    }
    return result;
}
#else
struct Transfer {
    Response result;
    std::size_t limit = 0;
    bool oversized = false;
};

std::size_t receive_body(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    auto& transfer = *static_cast<Transfer*>(context);
    const auto length = size * count;
    if (length > transfer.limit - transfer.result.body.size()) {
        transfer.oversized = true;
        return 0;
    }
    try {
        transfer.result.body.append(data, length);
        return length;
    } catch (...) {
        return 0;
    }
}

std::size_t receive_header(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    auto& transfer = *static_cast<Transfer*>(context);
    const std::string_view header(data, size * count);
    try {
        if (header.substr(0, 5) == "HTTP/") {
            transfer.result.location.clear();
        } else if (header.size() >= 9 && lower(std::string(header.substr(0, 9))) == "location:") {
            const auto first = header.find_first_not_of(" \t", 9);
            const auto last = header.find_last_not_of(" \t\r\n");
            if (first == header.npos || last < first || last - first + 1 > 16 * 1024) {
                return 0;
            }
            transfer.result.location = header.substr(first, last - first + 1);
        }
        return header.size();
    } catch (...) {
        return 0;
    }
}

Response request(std::string_view address, const Url&, std::size_t limit) {
    class CurlGlobal {
    public:
        CurlGlobal() {
            if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
                throw std::runtime_error("Cannot initialize HTTPS.");
            }
        }
        ~CurlGlobal() { curl_global_cleanup(); }
    };
    static const CurlGlobal initialized;
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) {
        throw std::runtime_error("Cannot start the GitHub request.");
    }

    Transfer transfer{{}, limit, false};
    const std::string url(address);
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, user_agent);
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(limit));
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive_body);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERFUNCTION, receive_header);
    curl_easy_setopt(curl.get(), CURLOPT_HEADERDATA, &transfer);
    bool ca_set = false;
    if (const auto custom_ca = environment("SSL_CERT_FILE"); !custom_ca.empty()) {
        std::error_code ec;
        if (fs::is_regular_file(custom_ca, ec)) {
            const auto ca_path = utf8(custom_ca);
            curl_easy_setopt(curl.get(), CURLOPT_CAINFO, ca_path.c_str());
            ca_set = true;
        }
    }
    if (!ca_set) {
        for (const auto* certificate : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                                        "/etc/ssl/ca-bundle.pem", "/var/lib/ca-certificates/ca-bundle.pem",
                                        "/etc/ssl/cert.pem", "/etc/ssl/certs/ca-bundle.crt"}) {
            std::error_code ec;
            if (fs::is_regular_file(certificate, ec)) {
                curl_easy_setopt(curl.get(), CURLOPT_CAINFO, certificate);
                break;
            }
        }
    }
    const auto status = curl_easy_perform(curl.get());
    if (transfer.oversized || status == CURLE_FILESIZE_EXCEEDED) {
        throw std::runtime_error("The GitHub download exceeds the size limit.");
    }
    if (status != CURLE_OK) {
        throw std::runtime_error(std::string("Cannot reach GitHub. ") + curl_easy_strerror(status));
    }
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &transfer.result.code);
    return std::move(transfer.result);
}
#endif

std::string get(std::string address, std::size_t size, bool asset) {
    for (int count = 0; count <= 4; ++count) {
        const auto response = request(address, allowed_url(address, asset, count != 0), size);
        if (response.code == 200) {
            return response.body;
        }
        if (response.code == 301 || response.code == 302 || response.code == 303 ||
            response.code == 307 || response.code == 308) {
            if (!asset || response.location.empty()) {
                throw std::runtime_error("GitHub returned an unexpected redirect.");
            }
            address = response.location;
        } else {
            throw std::runtime_error("GitHub returned HTTP " + std::to_string(response.code) +
                                     ". You can still install the bundled package.");
        }
    }
    throw std::runtime_error("GitHub redirected the download too many times.");
}

std::string installer_name(std::string_view version) {
#ifdef _WIN32
    const char* suffix = "-win64.exe";
#else
    const auto package = system_package();
    if (package == SystemPackage::Debian) {
        std::string label(version);
        const auto preview = label.find("-preview.");
        if (preview != label.npos) label.replace(preview, 9, ".preview");
        return "edup-nhoe-installer_" + label + "_amd64.deb";
    }
    const char* suffix = package == SystemPackage::Arch ? "-aur.tar.gz" :
                         running_appimage().empty() ? "-linux-x86_64.tar.gz" : "-x86_64.AppImage";
#endif
    return "EDUP-NHOE-Installer-" + std::string(version) + suffix;
}

std::string asset_name(std::string_view version) {
    return "EDUP-NHOE-" + std::string(version) + "-" + std::string(platform) + ".zip";
}

std::string asset_address(std::string_view version, std::string_view name) {
    return std::string(downloads) + "v" + std::string(version) + "/" + std::string(name);
}

} // namespace

std::optional<Release> select_release(std::string_view response, std::string_view baseline, bool previews,
                                      bool installer) {
    const auto releases = Json::parse(response);
    if (!releases.is_array()) {
        throw std::runtime_error("GitHub returned an unexpected releases list.");
    }
    auto floor = parse_version(baseline);
    std::optional<Release> result;
    for (const auto& entry : releases) {
        try {
            if (!entry.is_object() || entry.value("draft", true) || (!previews && entry.value("prerelease", true))) {
                continue;
            }
            const auto tag = entry.value("tag_name", "");
            if (tag.empty() || tag.front() != 'v') {
                continue;
            }
            const auto version = tag.substr(1);
            const auto candidate = parse_version(version);
            if (!(floor < candidate) || (!previews && candidate.preview)) {
                continue;
            }
            const auto name = installer ? installer_name(version) : asset_name(version);
            const auto url = asset_address(version, name);
            const auto checksum_url = url + ".sha256";
            std::string sha256;
            bool package_found = false;
            bool checksum_found = false;
            for (const auto& asset : entry.at("assets")) {
                const auto size = asset.at("size").get<std::uint64_t>();
                if (asset.value("state", "") != "uploaded" || size == 0) {
                    continue;
                }
                const auto asset_url = asset.value("browser_download_url", "");
                const auto asset_name = asset.value("name", "");
                if (asset_name == name && size <= package_limit && asset_url == url) {
                    package_found = true;
                    if (installer && asset.contains("digest") && !asset.at("digest").is_null()) {
                        const auto hash = asset.at("digest").get<std::string>();
                        if (hash.substr(0, 7) != "sha256:" || !is_digest(hash.substr(7))) continue;
                        sha256 = hash.substr(7);
                    }
                }
                checksum_found |= asset_name == name + ".sha256" && size <= 4096 && asset_url == checksum_url;
            }
            if (package_found && checksum_found && (!installer || !sha256.empty())) {
                floor = candidate;
                result = Release{version, name, url, checksum_url, sha256};
            }
        } catch (const std::runtime_error&) {
            // Other tags can use unrelated version conventions.
        } catch (const Json::exception&) {
            // An incomplete release entry cannot supply a verified package.
        }
    }
    return result;
}

std::optional<Release> check_updates(std::string_view baseline, bool previews, std::optional<Release>* installer) {
    const auto response = get(std::string(api), 4 * 1024 * 1024, false);
    if (installer) *installer = select_release(response, NHOE_INSTALLER_VERSION, previews, true);
    return select_release(response, baseline, previews);
}

static std::string release_checksum(const Release& release, const std::string& name) {
    parse_version(release.version);
    const auto url = asset_address(release.version, name);
    if (release.asset != name || release.url != url || release.checksum_url != url + ".sha256") {
        throw std::runtime_error("The release package address is invalid.");
    }

    const auto checksum = get(release.checksum_url, 4096, true);
    const auto expected = checksum.substr(0, 64);
    if (!is_digest(expected) || (checksum != expected + "  " + name + "\n" &&
                                checksum != expected + "  " + name + "\r\n")) {
        throw std::runtime_error("GitHub supplied an invalid package checksum.");
    }
    return expected;
}

std::string download_installer(const Release& release) {
    if (!(parse_version(NHOE_INSTALLER_VERSION) < parse_version(release.version)))
        throw std::runtime_error("The installer is already current.");
    const auto expected = release_checksum(release, installer_name(release.version));
    if (expected != release.sha256) throw std::runtime_error("The installer checksums disagree.");
    auto bytes = get(release.url, package_limit, true);
    if (digest(bytes) != expected) throw std::runtime_error("The installer download failed verification.");
    return bytes;
}

VerifiedPackage download_release(const Release& release) {
    const auto name = asset_name(release.version);
    const auto expected = release_checksum(release, name);
    const auto root = cache_directory();
    fs::create_directories(root);
    const auto local = contained(fs::canonical(root), name);
    if (const auto cached = read_if_exists(local); cached && digest(*cached) == expected) {
        const auto package = verify_payload(*cached);
        if (package.version == release.version) {
            return {local, expected};
        }
    }

    const auto bytes = get(release.url, package_limit, true);
    if (digest(bytes) != expected || verify_payload(bytes).version != release.version) {
        throw std::runtime_error("The downloaded package fails release verification.");
    }
    atomic_write(local, bytes);
    return {local, expected};
}

} // namespace nhoe
