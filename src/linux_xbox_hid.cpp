#include "edtrace/linux_xbox_hid.hpp"
#include "edtrace/gameinput_compat_policy.hpp"
#include "edtrace/xbox_rumble_queue.hpp"

#include <cerrno>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace edtrace {
namespace {
namespace fs = std::filesystem;

struct Endpoint {
  std::string path, id, address, name;
  unsigned product = 0;
};

std::string AddressId(std::string_view address) {
  if (address.size() != 17) return {};
  std::string identity = "address:";
  for (std::size_t i = 0; i < address.size(); ++i) {
    const char c = ControllerLower(address[i]);
    if (i % 3 == 2) {
      if (c != ':') return {};
      continue;
    }
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return {};
    identity += c;
  }
  if (identity == "address:000000000000" || identity == "address:ffffffffffff") return {};
  return EncodeControllerId(kLinuxControllerPrefix, identity);
}

std::vector<Endpoint> Endpoints(std::string_view wanted = {}) {
  std::vector<Endpoint> result;
  std::error_code error;
  for (const auto& entry : fs::directory_iterator("/sys/class/hidraw", error)) {
    std::ifstream properties(entry.path() / "device/uevent");
    std::string driver, hardware, label, address, line;
    while (std::getline(properties, line)) {
      if (line.rfind("DRIVER=", 0) == 0) driver = line.substr(7);
      if (line.rfind("HID_ID=", 0) == 0) hardware = line.substr(7);
      if (line.rfind("HID_NAME=", 0) == 0) label = line.substr(9);
      if (line.rfind("HID_UNIQ=", 0) == 0) address = line.substr(9);
    }
    constexpr std::string_view prefix = "0005:0000045E:0000";
    if (driver != "xpadneo" || hardware.size() != prefix.size() + 4 ||
        hardware.compare(0, prefix.size(), prefix) != 0) continue;
    unsigned product = 0;
    const auto end = hardware.data() + hardware.size();
    const auto parsed = std::from_chars(hardware.data() + prefix.size(), end, product, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !IsXboxBluetoothProduct(product)) continue;
    auto id = AddressId(address);
    if (id.empty() || (!wanted.empty() && id != wanted)) continue;
    result.push_back({"/dev/" + entry.path().filename().string(), std::move(id), std::move(address),
        label.empty() ? "Xbox Bluetooth controller" : std::move(label), product});
  }
  return result;
}

bool VerifiedDescriptor(int fd, unsigned product) {
  int size = 0;
  hidraw_report_descriptor descriptor{};
  if (ioctl(fd, HIDIOCGRDESCSIZE, &size) < 0 || size <= 0 ||
      static_cast<unsigned>(size) > sizeof(descriptor.value)) return false;
  descriptor.size = static_cast<unsigned>(size);
  if (ioctl(fd, HIDIOCGRDESC, &descriptor) < 0) return false;

  // Steam Runtime 3 ships libcrypto 1.1. Newer hosts generally ship 3.
  using Hash = unsigned char* (*)(const unsigned char*, std::size_t, unsigned char*);
  static const auto hash = [] {
    for (const char* name : {"libcrypto.so.3", "libcrypto.so.1.1"}) {
      if (void* library = dlopen(name, RTLD_NOW | RTLD_LOCAL)) {
        if (auto* symbol = dlsym(library, "SHA256")) return reinterpret_cast<Hash>(symbol);
        dlclose(library);
      }
    }
    return static_cast<Hash>(nullptr);
  }();
  std::array<unsigned char, 32> digest{};
  return hash && hash(descriptor.value, descriptor.size, digest.data()) &&
         MatchesXboxBluetoothDescriptor(product, descriptor.size, digest);
}

int OpenVerified(const Endpoint& endpoint) {
  const int fd = open(endpoint.path.c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) return -1;
  hidraw_devinfo info{};
  char address[64]{};
  if (ioctl(fd, HIDIOCGRAWINFO, &info) >= 0 && info.bustype == 5 &&
      static_cast<std::uint16_t>(info.vendor) == kEliteSeries2Vendor &&
      static_cast<std::uint16_t>(info.product) == endpoint.product &&
      ioctl(fd, HIDIOCGRAWUNIQ(sizeof(address) - 1), address) > 0 &&
      AddressId(address) == endpoint.id && VerifiedDescriptor(fd, endpoint.product)) return fd;
  close(fd);
  return -1;
}

std::uint64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}
}

std::vector<ControllerChoice> LinuxXboxControllers() {
  const auto endpoints = Endpoints();
  std::vector<ControllerChoice> devices;
  for (const auto& endpoint : endpoints) {
    if (std::count_if(endpoints.begin(), endpoints.end(), [&](const auto& other) {
          return other.id == endpoint.id;
        }) != 1) continue;
    const int fd = OpenVerified(endpoint);
    if (fd < 0) continue;
    close(fd);
    devices.push_back({endpoint.id, endpoint.name, 15});
  }
  return devices;
}

LinuxXboxHid::~LinuxXboxHid() {
  if (fd_ >= 0) {
    Apply({}, 0, true);
    close(fd_);
  }
}

bool LinuxXboxHid::Open(std::string_view id) {
  const auto endpoints = Endpoints(id);
  if (endpoints.size() != 1) return false;
  fd_ = OpenVerified(endpoints.front());
  if (fd_ < 0) return false;
  path_ = endpoints.front().path;
  return true;
}

bool LinuxXboxHid::Connected() const {
  struct stat opened{}, current{};
  return fd_ >= 0 && fstat(fd_, &opened) == 0 && stat(path_.c_str(), &current) == 0 &&
         opened.st_dev == current.st_dev && opened.st_ino == current.st_ino && opened.st_rdev == current.st_rdev;
}

bool LinuxXboxHid::Apply(HapticFrame frame, unsigned milliseconds, bool force) {
  if (fd_ < 0) return false;
  const auto amplitude = [](float value) { return static_cast<unsigned char>(HapticUnit(value) * 100.f + 0.5f); };
  const auto duration = static_cast<unsigned char>(std::min(255u, (milliseconds + 9u) / 10u));
  XboxRumbleReport report{{3, 15, amplitude(frame.left), amplitude(frame.right),
                           amplitude(frame.low), amplitude(frame.high), duration, 0, 0}};
  if ((!report[2] && !report[3] && !report[4] && !report[5]) || !report[6]) report = kXboxRumbleStop;
  const auto now = Now();
  if (!force && report == previous_ && (!report[6] || now - last_write_ < std::max<unsigned>(50u, milliseconds / 2)))
    return true;
  if (!force && previous_[6] && now - last_write_ < (report[6] ? 50u : 8u)) return true;
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    const ssize_t written = write(fd_, report.data(), report.size());
    if (written == static_cast<ssize_t>(report.size())) {
      previous_ = report;
      last_write_ = now;
      return true;
    }
    if (written < 0 && errno == EINTR) continue;
    if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
    return false;
  }
  return true;
}
}
