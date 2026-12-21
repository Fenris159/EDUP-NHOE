#include "edtrace/linux_ursa.hpp"
#include "linux_hid_write.hpp"
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace edtrace {
namespace {
// Require a joystick collection with one 13-byte data output on report 2.
bool MotorArray(const hidraw_report_descriptor& desc, const FlightStickModel& model) {
  unsigned page = 0, usage = 0, depth = 0, bits = 0, count = 0, id = 0;
  bool joystick = false, found = false;
  for (unsigned i = 0; i < desc.size;) {
    const unsigned tag = desc.value[i++];
    const unsigned bytes = (tag & 3) == 3 ? 4 : tag & 3;
    if (tag == 0xfe || i + bytes > desc.size) return false;
    unsigned value = 0;
    for (unsigned j = 0; j < bytes; ++j) value |= unsigned(desc.value[i++]) << (8*j);
    switch (tag & 0xfc) {
      case 0x04: page = value; break;
      case 0x08: usage = value; break;
      case 0x74: bits = value; break;
      case 0x84: id = value; break;
      case 0x94: count = value; break;
      case 0xa0:
        if (!depth++) joystick = page == 1 && usage == 4 && value == 1;
        break;
      case 0xc0:
        if (!depth) return false;
        --depth;
        break;
      case 0xa4: case 0xb4: return false; // Unsupported global push/pop.
      case 0x90:
        if (id != model.report_id) break;
        if (found || !depth || !joystick || (value & 1) ||
            bits != 8 || count != unsigned(model.report_size - 1)) return false;
        found = true;
        break;
    }
    if (!(tag & 0x0c)) usage = 0;
  }
  return found && !depth;
}

bool MotorReport(int fd, const FlightStickModel& model) {
  hidraw_devinfo info{};
  int size = 0;
  hidraw_report_descriptor desc{};
  if (ioctl(fd, HIDIOCGRAWINFO, &info) < 0 || info.bustype != BUS_USB ||
      !model.matches(static_cast<unsigned short>(info.vendor), static_cast<unsigned short>(info.product)) ||
      ioctl(fd, HIDIOCGRDESCSIZE, &size) < 0 || size <= 0 || size > HID_MAX_DESCRIPTOR_SIZE) return false;
  desc.size = size;
  if (ioctl(fd, HIDIOCGRDESC, &desc) < 0 || desc.size != static_cast<unsigned>(size)) return false;
  return MotorArray(desc, model);
}
}

// Ignore sibling interfaces before treating two nodes with the same PID as duplicate sticks.
bool LinuxUrsaMotorInterface(const std::filesystem::path& node, const FlightStickModel& model) {
  std::ifstream source(node / "device/report_descriptor", std::ios::binary);
  hidraw_report_descriptor desc{};
  source.read(reinterpret_cast<char*>(desc.value), sizeof(desc.value));
  desc.size = static_cast<unsigned>(source.gcount());
  if (desc.size) return MotorArray(desc, model);
  const int fd = open(("/dev/" + node.filename().string()).c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) return true; // Unknown interface: keep the permission warning and avoid guessing.
  const bool matches = MotorReport(fd, model);
  close(fd);
  return matches;
}

namespace {
struct Candidate {
  std::string path;
  unsigned matches = 0;
  bool seen = false;
};

auto Scan(const FlightStickModel* wanted = nullptr) {
  std::array<Candidate, std::size(kFlightStickModels)> devices{};
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/sys/class/hidraw", ec)) {
    std::ifstream properties(entry.path() / "device/uevent");
    std::string line;
    while (std::getline(properties, line)) {
      if (const auto* model = LinuxUrsaModel(line.c_str())) {
        if (wanted && model != wanted) break;
        auto& device = devices[model - kFlightStickModels];
        device.seen = true;
        if (!LinuxUrsaMotorInterface(entry.path(), *model)) break;
        device.path = "/dev/" + entry.path().filename().string();
        ++device.matches;
      }
    }
  }
  return devices;
}

int Open(const Candidate& device, const FlightStickModel& model, std::string* diagnostics = nullptr) {
  if (!device.seen) return -1;
  const int fd = device.matches == 1 ? open(device.path.c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW) : -1;
  if (fd >= 0 && MotorReport(fd, model)) return fd;
  if (diagnostics) {
    *diagnostics += std::string(" output={name=") + model.name + " status=" +
        (device.matches > 1 ? "ambiguous" : device.matches && fd < 0 ? "hidraw-open-failed" : "report-mismatch") + "}";
  }
  if (fd >= 0) close(fd);
  return -1;
}

bool Send(int fd, const FlightStickModel& model, unsigned char strength) {
  const unsigned char report[14]{model.report_id, static_cast<unsigned char>(model.part),
      static_cast<unsigned char>(model.part >> 8), 0, 0, 3, 0x49, model.motor_index, strength};
  return WriteHidReport(fd, report, sizeof(report), !strength);
}
}

void AppendLinuxUrsaSticks(std::vector<ControllerChoice>& choices, std::string& diagnostics) {
  const auto devices = Scan();
  for (const auto& model : kFlightStickModels) {
    const int fd = Open(devices[&model - kFlightStickModels], model, &diagnostics);
    if (fd < 0) continue;
    close(fd);
    choices.push_back({std::string(kLinuxControllerPrefix) + model.id, model.name, model.motors()});
  }
}

LinuxUrsaOutput::~LinuxUrsaOutput() { Close(); }

void LinuxUrsaOutput::Close() {
  if (fd_ < 0) return;
  if (level_) Send(fd_, *model_, 0);
  close(fd_);
  fd_ = -1;
  level_ = 0;
  ++epoch_;
}

unsigned LinuxUrsaOutput::Select(std::string_view id) {
  const auto* model = FlightStickForId(id);
  if (model && model->ursaMinorStick()) {
    const auto candidate = Scan(model)[model - kFlightStickModels];
    if (model == model_ && candidate.matches == 1 && candidate.path == path_ &&
        fd_ >= 0 && MotorReport(fd_, *model)) return MotorMask();
    Close();
    model_ = model;
    path_ = candidate.path;
    fd_ = Open(candidate, *model);
    if (fd_ >= 0) ++epoch_;
  } else Close();
  return MotorMask();
}

bool LinuxUrsaOutput::Apply(HapticFrame frame, unsigned milliseconds) {
  if (fd_ < 0) return false;
  const auto level = static_cast<unsigned char>(milliseconds && HapticUnit(frame.low)>0 ? std::max(1.f,HapticUnit(frame.low)*255) : 0);
  if (!level && !level_) return true;
  if (!Send(fd_, *model_, level)) { Close(); return false; }
  level_ = level;
  return true;
}
}
