#include "installer.hpp"

#include <algorithm>
#include <charconv>
#include <miniz.h>
#include <set>
#include <stdexcept>
#include <tuple>

namespace nhoe {
namespace {

const std::string support = "ed-vr-haptics/";

unsigned version_number(std::string_view text) {
    unsigned number = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        (text.size() > 1 && text.front() == '0')) {
        throw std::runtime_error("Invalid release version.");
    }
    return number;
}

class Archive {
public:
    explicit Archive(std::string_view data) {
        if (data.empty() || data.size() > package_limit ||
            !mz_zip_reader_init_mem(&archive, data.data(), data.size(), 0)) {
            throw std::runtime_error("Cannot open this release ZIP.");
        }
    }

    ~Archive() {
        mz_zip_reader_end(&archive);
    }

    Archive(const Archive&) = delete;
    Archive& operator=(const Archive&) = delete;
    mz_zip_archive archive{};
};

const std::vector<std::string>& destinations() {
    static const std::vector<std::string> names = {
        "dinput8.dll", "GameInputRedist.dll", "GameInputRawInputProxy.exe", "nhoe.ini",
        support + "ed-vr-openxr.dll", support + "ed-vr-openxr.json",
        support + "resources/actions.json", support + "resources/bindings_generic.json",
        support + "resources/bindings_knuckles.json", support + "resources/bindings_oculus_touch.json",
        support + "resources/bindings_vive_controller.json", support + "resources/haptics.vrmanifest",
#ifdef _WIN32
        support + "ed-vr-haptics.exe", support + "openvr_api.dll"
#else
        support + "ed-vr-haptics", support + "libed-vr-openxr.so",
        support + "libopenvr_api.so", support + "launch-with-vr.sh"
#endif
    };
    return names;
}

std::set<std::string> archive_members(bool legacy) {
    std::set<std::string> names = {"manifest.json", "INSTALL.txt", "Existing-chain/dinput8.dll",
                                   "notices/GameInput.txt", "notices/MinHook.txt",
                                   "notices/OpenVR.txt", "notices/OpenXR.txt"};
    for (const auto& name : destinations()) {
        names.insert("Copy-to-game/" + name);
    }
    if (legacy) {
        names.erase("Copy-to-game/nhoe.ini");
        names.insert("Copy-to-game/ed-onfoot-haptics.ini");
    }
    return names;
}

} // namespace

bool Version::operator<(const Version& other) const {
    return std::make_tuple(major, minor, patch, !preview, preview) <
           std::make_tuple(other.major, other.minor, other.patch, !other.preview, other.preview);
}

Version parse_version(std::string_view value) {
    const auto dash = value.find('-');
    const auto numeric = value.substr(0, dash);
    const auto first_dot = numeric.find('.');
    const auto second_dot = first_dot == numeric.npos ? numeric.npos : numeric.find('.', first_dot + 1);
    if (second_dot == numeric.npos) {
        throw std::runtime_error("Expected a version such as 0.13.0-preview.1.");
    }
    Version result{version_number(numeric.substr(0, first_dot)),
                   version_number(numeric.substr(first_dot + 1, second_dot - first_dot - 1)),
                   version_number(numeric.substr(second_dot + 1)), {}};
    if (dash != value.npos) {
        const auto suffix = value.substr(dash);
        constexpr std::string_view prefix = "-preview.";
        if (suffix.substr(0, prefix.size()) != prefix) {
            throw std::runtime_error("Unknown release version suffix.");
        }
        result.preview = version_number(suffix.substr(prefix.size()));
    }
    return result;
}

std::vector<std::string> payload_destinations() {
    return destinations();
}

bool payload_destination(std::string_view path) {
    const auto& names = destinations();
    return path == "ed-onfoot-haptics.ini" || std::find(names.begin(), names.end(), path) != names.end();
}

bool executable_destination(std::string_view path) {
    return path == "ed-vr-haptics/ed-vr-haptics" || path == "ed-vr-haptics/launch-with-vr.sh";
}

Payload verify_payload(std::string_view bytes) {
    Archive zip(bytes);
    const auto current = archive_members(false);
    auto accepted = current;
    accepted.insert("Copy-to-game/ed-onfoot-haptics.ini");
    if (mz_zip_reader_get_num_files(&zip.archive) != current.size()) {
        throw std::runtime_error("This ZIP does not contain the expected files for " + std::string(platform) + ".");
    }
    std::size_t expanded = 0;
    std::map<std::string, std::string> contents;
    for (mz_uint index = 0; index < mz_zip_reader_get_num_files(&zip.archive); ++index) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip.archive, index, &stat) || !stat.m_is_supported ||
            stat.m_is_directory || stat.m_is_encrypted || stat.m_uncomp_size > package_limit - expanded) {
            throw std::runtime_error("Invalid or oversized ZIP member.");
        }
        const std::string name(stat.m_filename);
        if (mz_zip_reader_get_filename(&zip.archive, index, nullptr, 0) != name.size() + 1 ||
            accepted.erase(name) != 1 || stat.m_uncomp_size == 0) {
            throw std::runtime_error("Unexpected, duplicate or empty ZIP member.");
        }
        const auto posix_type = (stat.m_external_attr >> 16) & 0170000;
        if (posix_type != 0 && posix_type != 0100000) {
            throw std::runtime_error("The release ZIP contains a non-regular file.");
        }
        const auto size = static_cast<std::size_t>(stat.m_uncomp_size);
        expanded += size;
        std::string data(size, '\0');
        if (!mz_zip_reader_extract_to_mem(&zip.archive, index, data.data(), size, 0)) {
            throw std::runtime_error("Cannot verify ZIP member: " + name);
        }
        contents.emplace(name, std::move(data));
    }

    const bool legacy = contents.count("Copy-to-game/ed-onfoot-haptics.ini") != 0;
    const auto expected = archive_members(legacy);
    for (const auto& name : expected) {
        if (!contents.count(name)) {
            throw std::runtime_error("This release ZIP is missing " + name + ".");
        }
    }

    const auto manifest = Json::parse(contents.at("manifest.json"));
    if (manifest.at("schema") != 2 || manifest.at("profile") != "edup-nhoe" ||
        manifest.at("platform") != platform || manifest.at("preserve_existing") !=
        Json::array({legacy ? "ed-onfoot-haptics.ini" : "nhoe.ini", "ed-vr-haptics.ini"})) {
        throw std::runtime_error("This release ZIP does not match the installer or operating system.");
    }
    Payload result{manifest.at("version").get<std::string>(), manifest.value("source_commit", ""), digest(bytes), {}};
    result.shaker_response = manifest.value("shaker_response", false);
    const auto version = parse_version(result.version);
    const bool legacy_version = version < parse_version("0.13.0-preview.1");
    if (legacy && !legacy_version) {
        throw std::runtime_error("This release ZIP uses settings from an older installer format.");
    }
    const bool has_commit = result.source_commit.size() == 40 &&
        result.source_commit.find_first_not_of("0123456789abcdef") == std::string::npos;
    if ((!legacy_version || !legacy || !result.source_commit.empty()) && !has_commit) {
        throw std::runtime_error("The release ZIP has no valid source commit.");
    }
    const auto& hashes = manifest.at("supplied_files_sha256");
    if (!hashes.is_object() || hashes.size() != contents.size() - 1) {
        throw std::runtime_error("The release manifest has an unexpected list of files.");
    }
    for (auto& [name, data] : contents) {
        if (name == "manifest.json") {
            continue;
        }
        if (hashes.at(name) != digest(data)) {
            throw std::runtime_error("A file fails its release checksum: " + name);
        }
        constexpr std::string_view prefix = "Copy-to-game/";
        if (name.compare(0, prefix.size(), prefix) == 0) {
            result.files.emplace(name.substr(prefix.size()), std::move(data));
        } else if (name == "Existing-chain/dinput8.dll") {
            result.files.emplace(name, std::move(data));
        }
    }
    return result;
}

Payload load_payload(const fs::path& path, std::string_view expected_hash) {
    const auto bytes = path.empty() ? bundled_zip() : read(path);
    if (!expected_hash.empty() && digest(bytes) != expected_hash) {
        throw std::runtime_error("The selected package changed. Select it again before installing.");
    }
    return verify_payload(bytes);
}

} // namespace nhoe
