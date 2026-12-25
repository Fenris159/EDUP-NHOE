#include "edtrace/linux_ursa.hpp"
#include "linux_hid_write.hpp"
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

namespace edtrace {
namespace {
// Use the motor report length even when the device also has a longer display report.
unsigned MotorArray(const hidraw_report_descriptor& desc, const FlightStickModel& model, bool* replies = nullptr, unsigned char* output_id = nullptr) {
  unsigned page = 0, usage = 0, depth = 0, bits = 0, count = 0, id = 0;
  bool joystick = false;
  unsigned length = 0, minimum = 0, maximum = 0;
  for (unsigned i = 0; i < desc.size;) {
    const unsigned tag = desc.value[i++];
    const unsigned bytes = (tag & 3) == 3 ? 4 : tag & 3;
    if (tag == 0xfe || i + bytes > desc.size) return 0;
    unsigned value = 0;
    for (unsigned j = 0; j < bytes; ++j) value |= unsigned(desc.value[i++]) << (8*j);
    switch (tag & 0xfc) {
      case 0x04: page = value; break;
      case 0x08: usage = value; break;
      case 0x14: minimum = value; break;
      case 0x24: maximum = value; break;
      case 0x74: bits = value; break;
      case 0x84: id = value; break;
      case 0x94: count = value; break;
      case 0xa0:
        if (!depth++) joystick = value == 1 && model.acceptsUsage(page, usage);
        break;
      case 0xc0:
        if (!depth) return 0;
        --depth;
        break;
      case 0xa4: case 0xb4: return 0; // Unsupported global push/pop.
      case 0x80:
        if (replies && depth && joystick && id == 2 && !(value & 1) && bits == 8 && count >= 10) *replies = true;
        break;
      case 0x90:
        if (id != model.report_id && !(model.originalVelocityOne() && id == 1)) break;
        if (length || !depth || !joystick || (value & 1) || bits != 8) return 0;
        if (model.turtleBeach()) {
          if (page != 0xff || usage != 0x20 || minimum || maximum != 255 ||
              count != (model.originalVelocityOne() ? 40u : 62u)) return 0;
        } else if (!model.outputSize(count + 1)) return 0;
        length = count + 1;
        if (output_id) *output_id = static_cast<unsigned char>(id);
        break;
    }
    if (!(tag & 0x0c)) usage = 0;
  }
  return depth ? 0 : length;
}

unsigned short IdentifyGrip(int fd, unsigned bytes, bool replies, const char* name) {
  OrionGrip grip;
  const unsigned char request[64]{2, 1, 0, 0, 0, 1, 1};
  if (replies && WriteHidReport(fd, request, bytes, false)) {
    using namespace std::chrono;
    const auto end = steady_clock::now() + milliseconds(120);
    pollfd pending{fd, POLLIN, 0};
    for (unsigned i = 0; i < 256; ++i) {
      const auto remaining = duration_cast<milliseconds>(end - steady_clock::now()).count();
      if (remaining <= 0 || poll(&pending, 1, static_cast<int>(remaining)) <= 0) break;
      unsigned char report[64];
      const auto n = read(fd, report, sizeof(report));
      if (n <= 0) break;
      if (const auto found = grip.receive(report, n)) return found;
    }
  }
  return grip.replied ? 0 : OrionGripName(name);
}

unsigned MotorReport(int fd, const FlightStickModel& model, unsigned char* output_id = nullptr, unsigned short* detected = nullptr) {
  hidraw_devinfo info{};
  int size = 0;
  hidraw_report_descriptor desc{};
  if (ioctl(fd, HIDIOCGRAWINFO, &info) < 0 || info.bustype != BUS_USB ||
      info.vendor != model.vendor ||
      ioctl(fd, HIDIOCGRDESCSIZE, &size) < 0 || size <= 0 || size > HID_MAX_DESCRIPTOR_SIZE) return 0;
  desc.size = size;
  if (ioctl(fd, HIDIOCGRDESC, &desc) < 0 || desc.size != static_cast<unsigned>(size)) return 0;
  bool replies = false;
  const auto bytes = MotorArray(desc, model, &replies, output_id);
  if (model.vendor == 0x0079 || model.product == 0x083a) {
    char name[256]{};
    if (ioctl(fd, HIDIOCGRAWNAME(sizeof(name)-1), name) < 0) return 0;
    for (auto& c : name) c = ControllerLower(c);
    const std::string_view text(name);
    if (model.vendor == 0x0079 ? text.find("2113") == text.npos :
        text.find("f-16") == text.npos && text.find("f16") == text.npos && text.find("2106") == text.npos) return 0;
  }
  const auto product = static_cast<unsigned short>(info.product);
  if (!bytes || model.matches(model.vendor, product)) return bytes;
  if (!model.modular()) return 0;
  char name[256]{};
  ioctl(fd, HIDIOCGRAWNAME(sizeof(name)-1), name);
  if (!output_id && !detected) return bytes;
  const auto part = IdentifyGrip(fd, bytes, replies, name);
  if (detected) *detected = part;
  return part == model.part ? bytes : 0;
}
}

// Ignore sibling interfaces before treating two nodes with the same PID as duplicate sticks.
bool LinuxUrsaMotorInterface(const std::filesystem::path& node, const FlightStickModel& model) {
  if (model.pxn()) {
    std::ifstream interface(node / "device/../bInterfaceNumber");
    unsigned number;
    if ((interface >> std::hex >> number) ? number != 0 : model.navos()) return false;
  }
  std::ifstream source(node / "device/report_descriptor", std::ios::binary);
  hidraw_report_descriptor desc{};
  source.read(reinterpret_cast<char*>(desc.value), sizeof(desc.value));
  desc.size = static_cast<unsigned>(source.gcount());
  if (desc.size) {
    bool replies = false;
    if (!MotorArray(desc, model, &replies)) return false;
    if (model.modular() && !replies) {
      std::ifstream properties(node / "device/uevent");
      std::string line;
      while (std::getline(properties, line)) {
        if (LinuxUrsaModel(line.c_str()) == &model ||
            (line.rfind("HID_NAME=", 0) == 0 && OrionGripName(line.c_str()+9) == model.part)) return true;
      }
      return false;
    }
    return true;
  }
  const int fd = open(("/dev/" + node.filename().string()).c_str(), O_WRONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
  if (fd < 0) return true; // Unknown interface: keep the permission warning and avoid guessing.
  const bool matches = MotorReport(fd, model);
  close(fd);
  return matches;
}

namespace {
struct Candidate {
  std::string path;
  std::vector<std::string> paths;
  unsigned matches = 0;
  bool seen = false;
};

bool MtpPort(const std::filesystem::path& path) {
  unsigned vendor{}, product{};
  return (std::ifstream(path / "device/../idVendor") >> std::hex >> vendor) && vendor == 0x346e &&
         (std::ifstream(path / "device/../idProduct") >> std::hex >> product) && product == 0x1100;
}

bool LockMtp(int fd) {
  struct stat st{};
  if (fstat(fd, &st) || !S_ISCHR(st.st_mode) ||
      !MtpPort("/sys/dev/char/" + std::to_string(major(st.st_rdev)) + ":" + std::to_string(minor(st.st_rdev))) ||
      flock(fd, LOCK_EX | LOCK_NB) || ioctl(fd, TIOCEXCL)) return false;
  return true;
}

bool IdentifyMtp(int fd) {
  termios settings{};
  if (tcgetattr(fd, &settings)) return false;
  cfmakeraw(&settings);
  settings.c_cflag = (settings.c_cflag & ~(CSTOPB | CRTSCTS)) | CLOCAL | CREAD;
  cfsetspeed(&settings, B115200);
  if (tcsetattr(fd, TCSAFLUSH, &settings) || !WriteHidReport(fd,kMtpIdentify,sizeof(kMtpIdentify),false)) return false;
  unsigned char reply[512];
  unsigned used = 0;
  using namespace std::chrono;
  const auto end = steady_clock::now() + milliseconds(120);
  pollfd pending{fd, POLLIN, 0};
  while (used < sizeof(reply)) {
    const auto wait = duration_cast<milliseconds>(end - steady_clock::now()).count();
    if (wait <= 0 || poll(&pending, 1, static_cast<int>(wait)) <= 0) break;
    const auto n = read(fd, reply+used, sizeof(reply)-used);
    if (n <= 0) break;
    used += n;
    if (MtpIdentified(reply,used)) return true;
  }
  return false;
}

bool DriverModel(const FlightStickModel& model, unsigned vid, unsigned pid, std::string name) {
  if (model.product) return model.matches(vid,pid);
  for (auto& c : name) c = ControllerLower(c);
  if (model.vendor == 0x0f0d)
    return vid == model.vendor && name.find("xbox") == name.npos &&
        (name.find("flight stick 4") != name.npos ||
         (name.find("ace combat 7") != name.npos && (name.find("ps4") != name.npos || name.find("playstation 4") != name.npos)));
  return name.find(std::string_view(model.id) == "speedlink-black-widow" ? "black widow" : "dark tornado") != name.npos &&
      (name.find("speedlink") != name.npos || name.find("speed link") != name.npos);
}

bool DriverReady(int fd, const FlightStickModel& model) {
  input_id id{};
  char name[256]{};
  unsigned char caps[FF_MAX / 8 + 1]{};
  return ioctl(fd, EVIOCGID, &id) == 0 && id.bustype == BUS_USB &&
      ioctl(fd, EVIOCGNAME(sizeof(name)-1), name) >= 0 && DriverModel(model,id.vendor,id.product,name) &&
      ioctl(fd, EVIOCGBIT(EV_FF, sizeof(caps)), caps) >= 0 && (caps[FF_RUMBLE/8] & (1u << (FF_RUMBLE%8)));
}

bool Rumble(int fd, short& effect_id, unsigned char level) {
  if (level) {
    ff_effect effect{};
    effect.type = FF_RUMBLE;
    effect.id = effect_id;
    effect.replay.length = 150;
    effect.u.rumble.strong_magnitude = effect.u.rumble.weak_magnitude = level * 257;
    if (ioctl(fd, EVIOCSFF, &effect) < 0) return false;
    effect_id = effect.id;
  } else if (effect_id < 0) return true;
  input_event event{};
  event.type = EV_FF;
  event.code = effect_id;
  event.value = level ? 1 : 0;
  return write(fd, &event, sizeof(event)) == sizeof(event);
}

auto Scan(const FlightStickModel* wanted = nullptr, std::string* diagnostics = nullptr) {
  std::array<Candidate, std::size(kFlightStickModels)> devices{};
  std::error_code ec;
  if (!wanted || wanted->mtp()) {
    auto& mtp = devices[FlightStickForId("moza-mtp") - kFlightStickModels];
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/tty", ec)) {
      if (entry.path().filename().string().rfind("ttyACM",0) || !MtpPort(entry.path())) continue;
      mtp.seen = true;
      mtp.path = "/dev/" + entry.path().filename().string();
      ++mtp.matches;
    }
    if (wanted) return devices;
  }
  if (!wanted || wanted->linuxDriver()) {
    for (const auto& entry : std::filesystem::directory_iterator("/sys/class/input", ec)) {
      if (entry.path().filename().string().rfind("event",0)) continue;
      const auto path = entry.path() / "device";
      unsigned vid{}, pid{};
      std::string name;
      if (!(std::ifstream(path/"id/vendor") >> std::hex >> vid) ||
          !(std::ifstream(path/"id/product") >> std::hex >> pid)) continue;
      std::getline(std::ifstream(path/"name"),name);
      for (const auto& m : kFlightStickModels) {
        if ((wanted && wanted != &m) || !m.linuxDriver() || !DriverModel(m,vid,pid,name)) continue;
        auto& device = devices[&m - kFlightStickModels];
        device.seen = true;
        const auto node = "/dev/input/" + entry.path().filename().string();
        const int fd = open(node.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
        if (fd < 0) continue;
        if (DriverReady(fd,m)) { device.path = node; ++device.matches; }
        close(fd);
      }
    }
    if (wanted) return devices;
  }
  for (const auto& entry : std::filesystem::directory_iterator("/sys/class/hidraw", ec)) {
    std::ifstream properties(entry.path() / "device/uevent");
    std::string line;
    unsigned vendor = 0, product = 0;
    const FlightStickModel* model = nullptr;
    while (std::getline(properties, line)) {
      if (std::sscanf(line.c_str(), "HID_ID=0003:%x:%x", &vendor, &product) == 2) model = LinuxUrsaModel(line.c_str());
    }
    if (diagnostics && vendor == 0x346e && product == 0x1100 &&
        !devices[FlightStickForId("moza-mtp") - kFlightStickModels].seen && diagnostics->find("mtp-port-missing") == std::string::npos)
      *diagnostics += " usb={vid:pid=346e:1100 status=mtp-port-missing}";
    if (!product || (!model && vendor != 0x4098)) continue;
    if (!model) {
      if (wanted && !wanted->modular()) continue;
      const bool stick = product == 0xbea1;
      if (wanted) {
        if (stick != wanted->orionGrip()) continue;
        model = wanted; // Open validates the attached part before enabling output.
      } else {
        const auto* probe = FlightStickForId(stick ? "winwing-carrierace-grip-2" : kViperThrottleId);
        const int fd = open(("/dev/" + entry.path().filename().string()).c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
        unsigned short part = 0;
        if (fd >= 0) {
          MotorReport(fd, *probe, nullptr, &part);
          close(fd);
        }
        for (const auto& m : kFlightStickModels)
          if (m.modular() && m.orionGrip()==stick && m.part == part) model = &m;
      }
    }
    if (!model) {
      if (diagnostics && diagnostics->size() < 4096) {
        char item[64];
        std::snprintf(item, sizeof(item), " usb={vid:pid=4098:%04x profile=unmatched}", product);
        if (diagnostics->find(item) == std::string::npos) *diagnostics += item;
      }
      continue;
    }
    if (wanted && model != wanted) continue;
    auto& device = devices[model - kFlightStickModels];
    device.seen = true;
    if (!LinuxUrsaMotorInterface(entry.path(), *model)) continue;
    device.path = "/dev/" + entry.path().filename().string();
    device.paths.push_back(device.path);
    ++device.matches;
  }
  return devices;
}

int Open(const Candidate& device, const FlightStickModel& model, unsigned& bytes, unsigned char& id, std::string* diagnostics = nullptr) {
  if (!device.seen) return -1;
  const int mode = model.modular() || model.mtp() || model.linuxDriver() ? O_RDWR : O_WRONLY;
  const int fd = device.matches == 1 ? open(device.path.c_str(), mode | O_NOCTTY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW) : -1;
  if (fd >= 0) {
    if (model.mtp()) {
      bytes = model.report_size;
      if (LockMtp(fd)) {
        if (IdentifyMtp(fd)) return fd;
        ioctl(fd, TIOCNXCL);
      }
    } else if (model.linuxDriver()) {
      if (DriverReady(fd,model)) return fd;
    } else if ((bytes = MotorReport(fd, model, &id))) return fd;
  }
  if (diagnostics) {
    *diagnostics += std::string(" output={name=") + model.name + " status=" +
        (device.matches > 1 ? "ambiguous" : model.linuxDriver() ? "driver-rumble-unavailable" :
         model.mtp() ? (fd < 0 ? "mtp-port-unavailable" : "mtp-no-t00-reply") :
         device.matches && fd < 0 ? "hidraw-open-failed" : "report-mismatch") + "}";
  }
  if (fd >= 0) close(fd);
  return -1;
}

bool Send(int fd, const FlightStickModel& model, unsigned bytes, unsigned char id, unsigned char left, unsigned char right) {
  return WriteStickMotors(model, id, left, right, [&](const unsigned char* report, unsigned char strength) {
    return WriteHidReport(fd, report, bytes, !strength);
  });
}
}

void AppendLinuxUrsaSticks(std::vector<ControllerChoice>& choices, std::string& diagnostics) {
  const auto devices = Scan(nullptr, &diagnostics);
  for (const auto& model : kFlightStickModels) {
    unsigned bytes = 0;
    unsigned char id = 0;
    const int fd = Open(devices[&model - kFlightStickModels], model, bytes, id, &diagnostics);
    if (fd < 0) continue;
    if (model.mtp()) ioctl(fd, TIOCNXCL);
    close(fd);
    choices.push_back({std::string(kLinuxControllerPrefix) + model.id, model.name, model.motors()});
  }
}

LinuxUrsaOutput::~LinuxUrsaOutput() { Close(); }

void LinuxUrsaOutput::Close() {
  if (fd_ < 0) return;
  if (model_->linuxDriver()) {
    if (vibrating_) Rumble(fd_, effect_, 0);
    effect_ = -1;
  } else if (vibrating_) Send(fd_, *model_, report_size_, report_id_, 0, 0);
  if (model_->mtp()) ioctl(fd_, TIOCNXCL);
  close(fd_);
  fd_ = -1;
  vibrating_ = false;
  ++epoch_;
}

unsigned LinuxUrsaOutput::Select(std::string_view id) {
  const auto* model = FlightStickForId(id);
  if (model && model->linuxOutput()) {
    auto candidate = Scan(model)[model - kFlightStickModels];
    if (model != model_) parts_.clear();
    if (model->modular() && candidate.matches > 1) {
      // Unlisted WINWING devices look alike until asked which part is attached.
      std::map<std::string, bool> parts;
      candidate.matches = 0;
      for (const auto& path : candidate.paths) {
        const auto known = parts_.find(path);
        bool match = model == model_ && fd_ >= 0 && path == path_;
        if (!match && known != parts_.end()) match = known->second;
        else if (!match) {
          const int fd = open(path.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
          unsigned short part = 0;
          match = fd >= 0 && MotorReport(fd, *model, nullptr, &part);
          if (fd >= 0) close(fd);
        }
        parts[path] = match;
        if (!match) continue;
        candidate.path = path;
        ++candidate.matches;
      }
      if (candidate.matches) parts_ = std::move(parts);
      else parts_.clear(); // Ask again next time in case the grip missed its reply.
    }
    pollfd port{fd_, 0, 0};
    if (model == model_ && candidate.matches == 1 && candidate.path == path_ &&
        fd_ >= 0 && (model->mtp() ? poll(&port,1,0) == 0 : model->linuxDriver() ? DriverReady(fd_,*model) :
                     MotorReport(fd_, *model) == report_size_)) return MotorMask();
    Close();
    model_ = model;
    path_ = candidate.path;
    fd_ = Open(candidate, *model, report_size_, report_id_);
    if (fd_ >= 0) ++epoch_;
  } else Close();
  return MotorMask();
}

bool LinuxUrsaOutput::Apply(HapticFrame frame, unsigned milliseconds) {
  if (fd_ < 0) return false;
  const auto encode = [milliseconds,this](float value) {
    value = HapticUnit(value);
    return static_cast<unsigned char>(milliseconds && value > 0 ? std::max(1.f, value*(model_->originalVelocityOne() ? 250 : 255)) : 0);
  };
  const auto left = model_->single() ? 0 : encode(frame.low);
  const auto right = encode(model_->single() ? frame.low : frame.high);
  if (!left && !right && !vibrating_) return true;
  vibrating_ = true; // A partial two-grip write also needs a stop.
  if (!(model_->linuxDriver() ? Rumble(fd_, effect_, right) : Send(fd_, *model_, report_size_, report_id_, left, right))) { Close(); return false; }
  vibrating_ = left || right;
  return true;
}
}
