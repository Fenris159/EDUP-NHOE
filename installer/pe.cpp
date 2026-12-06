#include "installer.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <limits>

namespace nhoe {
namespace {

struct Section {
    std::uint32_t address, raw_size, raw_offset;
    std::string name;
};

class Image {
public:
    explicit Image(const fs::path& path) : stream_(path, std::ios::binary), size_(fs::file_size(path)) {}

    std::string bytes(std::uint64_t offset, std::size_t length) {
        if (offset > size_ || length > size_ - offset ||
            offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
            return {};
        }
        std::string result(length, '\0');
        stream_.clear();
        stream_.seekg(static_cast<std::streamoff>(offset));
        if (!stream_.read(result.data(), static_cast<std::streamsize>(length))) {
            return {};
        }
        return result;
    }

    static std::uint32_t number(std::string_view bytes, std::size_t offset, unsigned width = 4) {
        if (offset > bytes.size() || width > bytes.size() - offset) {
            return 0;
        }
        std::uint32_t value = 0;
        for (unsigned i = 0; i < width; ++i) {
            value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + i])) << (i * 8);
        }
        return value;
    }

    std::string rva(std::uint64_t address, std::size_t length) {
        for (const auto& section : sections) {
            if (address >= section.address && address - section.address < section.raw_size) {
                const auto delta = address - section.address;
                return bytes(section.raw_offset + delta,
                             static_cast<std::size_t>(std::min<std::uint64_t>(length, section.raw_size - delta)));
            }
        }
        return {};
    }

    std::string name(std::uint64_t address) {
        const auto data = rva(address, 192);
        const auto end = data.find('\0');
        return end == data.npos ? std::string{} : data.substr(0, end);
    }

    std::vector<Section> sections;

private:
    std::ifstream stream_;
    std::uintmax_t size_;
};

bool has_export(Image& image, std::uint32_t address) {
    const auto exports = image.rva(address, 40);
    const auto count = Image::number(exports, 24);
    const auto names_address = Image::number(exports, 32);
    if (!names_address || count > 65536) {
        return false;
    }
    const auto names = image.rva(names_address, std::size_t(count) * 4);
    for (std::size_t offset = 0; offset + 4 <= names.size(); offset += 4) {
        if (image.name(Image::number(names, offset)) == "EdRumbleRestorationGetStatus") {
            return true;
        }
    }
    return false;
}

bool chain_import(Image& image, std::uint32_t address, std::uint32_t size) {
    const auto imports = image.rva(address, std::min(size, std::uint32_t(20 * 4096)));
    for (std::size_t offset = 0; offset + 20 <= imports.size(); offset += 20) {
        const auto name_address = Image::number(imports, offset + 12);
        if (!name_address) {
            break;
        }
        if (lower(image.name(name_address)) == "ed_rumble_dinput8_previous.dll") {
            return true;
        }
    }
    return false;
}

std::string wide_ascii(std::string_view text) {
    std::string result;
    for (auto c : text) {
        result.push_back(c);
        result.push_back('\0');
    }
    return result;
}

void identify_game(Image& image, PeInfo& result) {
    for (const auto& section : image.sections) {
        if (section.name != ".rsrc" || section.raw_size > 16 * 1024 * 1024) {
            continue;
        }
        const auto resource = image.bytes(section.raw_offset, section.raw_size);
        if (resource.empty()) {
            continue;
        }
        // Version resources include UTF-16 product/file labels and a fixed file version.
        auto lowered = resource;
        for (auto& c : lowered) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c + ('a' - 'A'));
            }
        }
        const auto version_info = lowered.find(wide_ascii("vs_version_info"));
        result.elite = lowered.find(wide_ascii("elitedangerous64.exe")) != lowered.npos ||
                       lowered.find(wide_ascii("elite dangerous")) != lowered.npos;
        if (version_info != lowered.npos) {
            auto offset = (version_info + wide_ascii("vs_version_info").size() + 2 + 3) & ~std::size_t(3);
            if (Image::number(resource, offset) == 0xfeef04bd) {
                result.major = Image::number(resource, offset + 16) >> 16;
            }
        }
        return;
    }
}

} // namespace

PeInfo inspect_pe(const fs::path& path) {
    Image image(path);
    const auto dos = image.bytes(0, 64);
    if (Image::number(dos, 0, 2) != 0x5a4d) {
        return {};
    }
    const std::uint64_t pe_offset = Image::number(dos, 60);
    const auto header = image.bytes(pe_offset, 24);
    const auto optional_size = Image::number(header, 20, 2);
    const auto count = Image::number(header, 6, 2);
    const auto optional = image.bytes(pe_offset + 24, optional_size);
    if (Image::number(header, 0) != 0x4550 || Image::number(header, 4, 2) != 0x8664 ||
        Image::number(optional, 0, 2) != 0x20b || optional.size() < 112 || count == 0 || count > 96) {
        return {};
    }
    const auto sections = image.bytes(pe_offset + 24 + optional_size, std::size_t(count) * 40);
    if (sections.empty()) {
        return {};
    }
    for (std::size_t offset = 0; offset < sections.size(); offset += 40) {
        auto name = sections.substr(offset, 8);
        name.erase(std::find(name.begin(), name.end(), '\0'), name.end());
        image.sections.push_back({Image::number(sections, offset + 12), Image::number(sections, offset + 16),
                                  Image::number(sections, offset + 20), std::move(name)});
    }

    PeInfo result{};
    result.x64 = true;
    result.dll = (Image::number(header, 22, 2) & 0x2000) != 0;
    if (result.dll) {
        const auto directories = Image::number(optional, 108);
        const auto exports = Image::number(optional, 112);
        const auto imports = Image::number(optional, 120);
        result.nhoe = directories >= 1 && exports && has_export(image, exports);
        result.chain = directories >= 2 && imports && chain_import(image, imports, Image::number(optional, 124));
    } else {
        identify_game(image, result);
    }
    return result;
}

} // namespace nhoe
