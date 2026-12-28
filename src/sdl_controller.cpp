#include "edtrace/sdl_controller.hpp"
#include "edtrace/linux_xbox_hid.hpp"

#include <SDL.h>
#include <algorithm>
#include <dlfcn.h>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>

namespace edtrace {
namespace {
namespace fs = std::filesystem;
using Pad = std::unique_ptr<SDL_GameController, decltype(&SDL_GameControllerClose)>;

struct SdlApi {
  // Keep SDL optional for plain VR launches. The existing SteamVR mode has
  // no dependency on the Linux controller backend or its SDL version.
  void* handle = dlopen("libSDL2-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
  template<class Function>
  Function Resolve(const char* name) const {
    if (!handle) return nullptr;
    if (auto* interposed = dlsym(RTLD_DEFAULT, name)) return reinterpret_cast<Function>(interposed);
    return reinterpret_cast<Function>(dlsym(handle, name));
  }
  decltype(&SDL_GameControllerUpdate) Update = Resolve<decltype(&SDL_GameControllerUpdate)>("SDL_GameControllerUpdate");
  decltype(&SDL_NumJoysticks) Count = Resolve<decltype(&SDL_NumJoysticks)>("SDL_NumJoysticks");
  decltype(&SDL_LockJoysticks) Lock = Resolve<decltype(&SDL_LockJoysticks)>("SDL_LockJoysticks");
  decltype(&SDL_UnlockJoysticks) Unlock = Resolve<decltype(&SDL_UnlockJoysticks)>("SDL_UnlockJoysticks");
  decltype(&SDL_JoystickGetDeviceInstanceID) Instance = Resolve<decltype(&SDL_JoystickGetDeviceInstanceID)>("SDL_JoystickGetDeviceInstanceID");
  decltype(&SDL_IsGameController) Mapped = Resolve<decltype(&SDL_IsGameController)>("SDL_IsGameController");
  decltype(&SDL_GameControllerOpen) Open = Resolve<decltype(&SDL_GameControllerOpen)>("SDL_GameControllerOpen");
  decltype(&SDL_GameControllerClose) Close = Resolve<decltype(&SDL_GameControllerClose)>("SDL_GameControllerClose");
  decltype(&SDL_GameControllerName) Name = Resolve<decltype(&SDL_GameControllerName)>("SDL_GameControllerName");
  decltype(&SDL_GameControllerNameForIndex) IndexName = Resolve<decltype(&SDL_GameControllerNameForIndex)>("SDL_GameControllerNameForIndex");
  decltype(&SDL_GameControllerGetAttached) Attached = Resolve<decltype(&SDL_GameControllerGetAttached)>("SDL_GameControllerGetAttached");
  decltype(&SDL_GameControllerGetSerial) Serial = Resolve<decltype(&SDL_GameControllerGetSerial)>("SDL_GameControllerGetSerial");
  decltype(&SDL_GameControllerGetVendor) Vendor = Resolve<decltype(&SDL_GameControllerGetVendor)>("SDL_GameControllerGetVendor");
  decltype(&SDL_GameControllerGetProduct) Product = Resolve<decltype(&SDL_GameControllerGetProduct)>("SDL_GameControllerGetProduct");
  decltype(&SDL_JoystickGetDeviceVendor) DeviceVendor = Resolve<decltype(&SDL_JoystickGetDeviceVendor)>("SDL_JoystickGetDeviceVendor");
  decltype(&SDL_JoystickGetDeviceProduct) DeviceProduct = Resolve<decltype(&SDL_JoystickGetDeviceProduct)>("SDL_JoystickGetDeviceProduct");
  // These entry points require SDL 2.0.18 at runtime. The Steam Runtime 3
  // build baseline supplies older headers, so resolve them by ABI.
  using HasMotor = SDL_bool (*)(SDL_GameController*);
  HasMotor HasRumble = Resolve<HasMotor>("SDL_GameControllerHasRumble");
  HasMotor HasTriggers = Resolve<HasMotor>("SDL_GameControllerHasRumbleTriggers");
  decltype(&SDL_GameControllerRumble) Rumble = Resolve<decltype(&SDL_GameControllerRumble)>("SDL_GameControllerRumble");
  decltype(&SDL_GameControllerRumbleTriggers) Triggers = Resolve<decltype(&SDL_GameControllerRumbleTriggers)>("SDL_GameControllerRumbleTriggers");
  decltype(&SDL_InitSubSystem) Initialize = Resolve<decltype(&SDL_InitSubSystem)>("SDL_InitSubSystem");
  decltype(&SDL_QuitSubSystem) Quit = Resolve<decltype(&SDL_QuitSubSystem)>("SDL_QuitSubSystem");
  decltype(&SDL_SetHint) Hint = Resolve<decltype(&SDL_SetHint)>("SDL_SetHint");
  decltype(&SDL_JoystickEventState) JoystickEvents = Resolve<decltype(&SDL_JoystickEventState)>("SDL_JoystickEventState");
  decltype(&SDL_GameControllerEventState) ControllerEvents = Resolve<decltype(&SDL_GameControllerEventState)>("SDL_GameControllerEventState");

  bool Available() const {
    return Update && Count && Lock && Unlock && Instance && Mapped && Open && Close && Name && IndexName &&
           Attached && Serial && Vendor && Product &&
           DeviceVendor && DeviceProduct && HasRumble && HasTriggers && Rumble && Triggers && Initialize &&
           Quit && Hint && JoystickEvents && ControllerEvents;
  }
};
const SdlApi& Sdl() {
  static const SdlApi api;
  return api;
}

struct DiscoveryLock {
  DiscoveryLock() { if (Sdl().Available()) Sdl().Lock(); }
  ~DiscoveryLock() { if (Sdl().Available()) Sdl().Unlock(); }
};

unsigned Motors(SDL_GameController* pad) {
  return (Sdl().HasRumble(pad) ? 3u : 0u) |
         (Sdl().HasTriggers(pad) ? 12u : 0u);
}

std::string DevicePath(int index) {
  // SDL 2.0.18 is still supported. The path accessor was added in 2.24.
  using Path = const char* (*)(int);
  static const auto path = Sdl().Resolve<Path>("SDL_JoystickPathForIndex");
  if (path) if (const char* value = path(index)) return value;
  return {};
}

std::string SerialIdentity(std::string_view value) {
  if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
    value = value.substr(1, value.size() - 2);
  if (value.empty()) return {};
  if (value.size() == 17) {
    std::string address;
    for (std::size_t i = 0; i < value.size(); ++i) {
      const auto c = ControllerLower(value[i]);
      if (i % 3 == 2 ? (c != ':' && c != '-') : ((c < '0' || c > '9') && (c < 'a' || c > 'f')))
        return "serial:" + std::string(value);
      if (i % 3 != 2) address += c;
    }
    if (address == "000000000000" || address == "ffffffffffff") return {};
    return "address:" + address;
  }
  return "serial:" + std::string(value);
}

struct Identity {
  std::string primary, previous;
};

Identity SysfsIdentity(const fs::path& device) {
  std::string usb_port;
  for (auto node = device; node != "/sys" && node != node.root_path(); node = node.parent_path()) {
    std::ifstream properties(node / "uevent");
    std::string line;
    while (std::getline(properties, line)) {
      for (const std::string_view key : {"HID_UNIQ=", "UNIQ="}) {
        if (line.size() <= key.size() || line.compare(0, key.size(), key) != 0) continue;
        auto identity = SerialIdentity(std::string_view(line).substr(key.size()));
        if (!identity.empty()) return {std::move(identity), std::move(usb_port)};
      }
      if (line == "DEVTYPE=usb_interface") usb_port = "usb:" + node.string();
      if (line == "DEVTYPE=usb_device") {
        std::ifstream serial(node / "serial");
        std::string value;
        if (std::getline(serial, value) && !value.empty()) {
          auto identity = SerialIdentity(value);
          if (!identity.empty()) return {std::move(identity), usb_port};
        }
        return {usb_port, {}};
      }
    }
    if (node == device && node.string().rfind("/sys/devices/virtual/input/", 0) == 0) {
      std::ifstream physical(node / "phys");
      if (std::getline(physical, line) && !line.empty()) return {"virtual:" + line, {}};
    }
  }
  return {usb_port, {}};
}

unsigned SysfsNumber(const fs::path& path) {
  std::ifstream file(path);
  std::string value;
  unsigned result = 0;
  if (!(file >> value)) return 0;
  const auto end = value.data() + value.size();
  const auto parsed = std::from_chars(value.data(), end, result, 16);
  return parsed.ptr == end && parsed.ec == std::errc{} ? result : 0;
}

Identity OlderSdlIdentity(unsigned vendor, unsigned product) {
  if (!vendor || !product) return {};
  // Several evdev nodes of the same physical controller can share a VID/PID.
  // Require one physical identity, and never guess between separate pads.
  unsigned matches = 0;
  for (int i = 0; i < Sdl().Count(); ++i) {
    if (Sdl().Mapped(i) && Sdl().DeviceVendor(i) == vendor &&
        Sdl().DeviceProduct(i) == product) ++matches;
  }
  if (matches != 1) return {};
  std::error_code error;
  Identity match;
  for (const auto& entry : fs::directory_iterator("/sys/class/input", error)) {
    if (entry.path().filename().string().rfind("event", 0) != 0) continue;
    const auto device = entry.path() / "device";
    if (SysfsNumber(device / "id/vendor") != vendor || SysfsNumber(device / "id/product") != product) continue;
    const auto resolved = fs::canonical(device, error);
    if (error) return {};
    auto identity = SysfsIdentity(resolved);
    if (identity.primary.empty() || (!match.primary.empty() && match.primary != identity.primary)) return {};
    match = std::move(identity);
  }
  return match;
}

Identity HostIdentity(int index) {
  const auto path = DevicePath(index);
  if (path.rfind("/dev/", 0) != 0)
    return OlderSdlIdentity(Sdl().DeviceVendor(index), Sdl().DeviceProduct(index));
  std::error_code error;
  const auto name = fs::path(path).filename();
  const auto subsystem = path.rfind("/dev/hidraw", 0) == 0 ? "hidraw" : "input";
  const auto device = fs::canonical(fs::path("/sys/class") / subsystem / name / "device", error);
  return error ? Identity{} : SysfsIdentity(device);
}

std::string Id(unsigned vendor, unsigned product, std::string_view identity, bool legacy_address) {
  if (identity.empty()) return {};
  // Keep Valve IDs visible to the native/SDL duplicate guard, but resolve old address-only selections.
  const bool steam = vendor == 0x28de && (product == 0x11ff || (product >= 0x1302 && product <= 0x1305));
  if ((!steam || legacy_address) && identity.rfind("address:", 0) == 0)
    return EncodeControllerId(kLinuxControllerPrefix, identity);
  return EncodeControllerId(kLinuxControllerPrefix,
    std::to_string(vendor) + "/" + std::to_string(product) + "/" + std::string(identity));
}

bool CouldMatchSerial(std::string_view id, unsigned vendor, unsigned product) {
  return id.rfind(EncodeControllerId(kLinuxControllerPrefix, "address:"), 0) == 0 ||
    id.rfind(EncodeControllerId(kLinuxControllerPrefix,
        std::to_string(vendor) + "/" + std::to_string(product) + "/address:"), 0) == 0 ||
    id.rfind(EncodeControllerId(kLinuxControllerPrefix,
        std::to_string(vendor) + "/" + std::to_string(product) + "/serial:"), 0) == 0;
}

template<class Visit>
void Enumerate(std::string_view wanted, Visit visit) {
  if (!Sdl().Available()) return;
  Sdl().Update();
  const int count = Sdl().Count();
  const bool legacy_address = wanted.rfind(EncodeControllerId(kLinuxControllerPrefix, "address:"), 0) == 0;
  for (int i = 0; i < count; ++i) {
    if (!Sdl().Mapped(i)) continue;
    const auto vendor = Sdl().DeviceVendor(i), product = Sdl().DeviceProduct(i);
    if (vendor == 0x4098 && std::any_of(std::begin(kFlightStickModels), std::end(kFlightStickModels),
        [&](const auto& model) { return model.matches(vendor, product); })) continue;
    const auto kernel = HostIdentity(i);
    auto id = Id(vendor, product, kernel.primary, legacy_address);
    const auto previous = Id(vendor, product, kernel.previous, legacy_address);
    const auto instance = Sdl().Instance(i);
    if (wanted.empty() && !id.empty()) {
      visit(i, instance, Pad(nullptr, Sdl().Close), id);
      continue;
    }
    if (!wanted.empty()) {
      if (id == wanted || previous == wanted) {
        visit(i, instance, Pad(nullptr, Sdl().Close), id);
        continue;
      }
      // Old selections could use SDL's serial in place of the sysfs identity.
      // With current SDL, known nonmatching addresses never need opening.
      if (!CouldMatchSerial(wanted, vendor, product) ||
          (kernel.primary.rfind("address:", 0) == 0 && legacy_address)) continue;
    }
    Pad pad(Sdl().Open(i), Sdl().Close);
    if (!pad) continue;
    const char* serial = Sdl().Serial(pad.get());
    const auto legacy = serial ? Id(Sdl().Vendor(pad.get()), Sdl().Product(pad.get()), SerialIdentity(serial), legacy_address) : "";
    if (id.empty()) id = legacy;
    if (!id.empty() && (wanted.empty() || wanted == id || wanted == legacy))
      visit(i, instance, std::move(pad), id);
  }
}

// Milliseconds a Bluetooth pad needs per update, or 0 when the driver itself waits for the pad.
unsigned LinkMs(int index) {
  const auto path = DevicePath(index);
  const auto name = fs::path(path).filename();
  if (path.rfind("/dev/input/", 0) == 0) {
    if (SysfsNumber(fs::path("/sys/class/input") / name / "device/id/bustype") != 5) return 0;
    // hid-nintendo spaces Bluetooth updates at least 60 ms apart and queues up to eight.
    if (Sdl().DeviceVendor(index) == 0x057e) return 75;
  } else if (path.rfind("/dev/hidraw", 0) == 0) {
    std::ifstream properties(fs::path("/sys/class/hidraw") / name / "device/uevent");
    std::string line;
    while (std::getline(properties, line) && line.rfind("HID_ID=", 0) != 0) {}
    if (line.rfind("HID_ID=0005:", 0) != 0) return 0;
  } else if (!path.empty()) return 0;
  // SDL before 2.24 cannot report the path. Pacing a wired pad is harmless.
  return XboxRumbleQueue::kLinkMs;
}

Uint16 Level(float value) {
  return static_cast<Uint16>(HapticUnit(value) * 65535.f);
}

std::uint64_t Now() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count());
}
}

void PrepareLinuxControllerDiscovery() {
  // Steam sets these for the game. The picker and the output-only companion
  // need the physical devices and change only their own process environment.
  unsetenv("SDL_GAMECONTROLLER_IGNORE_DEVICES");
  unsetenv("SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT");
  unsetenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD");
}

bool StartSdlControllerBackend() {
  PrepareLinuxControllerDiscovery();
  if (!Sdl().Available()) return false;
  Sdl().Hint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
  if (Sdl().Initialize(SDL_INIT_GAMECONTROLLER)) return false;
  Sdl().JoystickEvents(SDL_DISABLE);
  Sdl().ControllerEvents(SDL_DISABLE);
  return true;
}

void StopSdlControllerBackend() {
  Sdl().Quit(SDL_INIT_GAMECONTROLLER);
}

std::vector<ControllerChoice> SdlControllers() {
  auto unique = LinuxXboxControllers();
  std::vector<ControllerChoice> devices;
  {
    const DiscoveryLock lock;
    Enumerate({}, [&](int index, SDL_JoystickID, Pad pad, const std::string& id) {
      if (std::any_of(unique.begin(), unique.end(), [&](const auto& direct) { return direct.id == id; })) return;
      if (!pad) pad.reset(Sdl().Open(index));
      if (!pad) return;
      const auto motors = Motors(pad.get());
      if (!(motors & 3u)) return;
      const char* label = Sdl().Name(pad.get());
      devices.push_back({id, label ? label : "Game controller", motors});
    });
  }
  for (auto& device : devices) {
    if (std::count_if(devices.begin(), devices.end(), [&](const auto& other) {
          return other.id == device.id;
        }) == 1) unique.push_back(device);
  }
  return unique;
}

struct SdlOutput::Handle {
  Pad pad;
  std::unique_ptr<LinuxXboxHid> hid;
  SDL_JoystickID instance;
  unsigned motors;
  unsigned link_ms = 0;
  XboxRumbleQueue queue{link_ms};
  bool vibrating = false;
};
SdlOutput::~SdlOutput() { Close(); }
void SdlOutput::Close() {
  if (!device_) return;
  if (!device_->hid) {
    device_->queue.Clear();
    Apply({}, 0);
  }
  delete device_;
  device_ = nullptr;
  ++device_epoch_;
}
bool SdlOutput::DirectHid() const { return device_ && device_->hid != nullptr; }
unsigned SdlOutput::MotorMask() const { return device_ ? device_->motors : 0; }

unsigned SdlOutput::Select(std::string_view id) {
  if (DirectHid()) {
    if (device_->hid->Connected()) return 15;
    Close();
  }
  // SDL covers for a blocked or failed direct node without trigger motors, so keep trying.
  if (Now() >= hid_retry_at_ &&
      id.rfind(EncodeControllerId(kLinuxControllerPrefix, "address:"), 0) == 0) {
    auto hid = std::make_unique<LinuxXboxHid>();
    if (hid->Open(id)) {
      Close();
      device_ = new Handle{Pad(nullptr, nullptr), std::move(hid), -1, 15};
      ++device_epoch_;
      return 15;
    }
    if (device_) hid_retry_at_ = Now() + 5000;
  }
  if (!Sdl().Available()) return 0;
  const DiscoveryLock lock;
  Pad match(nullptr, Sdl().Close);
  int index = -1;
  SDL_JoystickID instance = -1;
  unsigned matches = 0;
  Enumerate(id, [&](int candidate, SDL_JoystickID identity, Pad pad, const std::string&) {
    ++matches;
    index = candidate;
    instance = identity;
    match = std::move(pad);
  });
  if (matches == 1 && device_ && device_->instance >= 0 && instance == device_->instance &&
      Sdl().Attached(device_->pad.get())) return device_->motors;
  Close();
  if (matches != 1) {
    hid_retry_at_ = 0;
    return 0;
  }
  if (!match) match.reset(Sdl().Open(index));
  if (!match) return 0;
  const auto motors = Motors(match.get());
  if (!(motors & 3u)) return 0;
  device_ = new Handle{std::move(match), nullptr, instance, motors, LinkMs(index)};
  ++device_epoch_;
  return motors;
}
bool SdlOutput::Apply(HapticFrame frame, unsigned milliseconds) {
  if (!device_) return false;
  if (device_->hid) {
    if (device_->hid->Apply(frame, milliseconds)) return true;
    Close();
    hid_retry_at_ = Now() + 5000;
    return false;
  }
  bool ok = true;
  if (!device_->link_ms) ok = Rumble(frame, milliseconds);
  else {
    auto report = XboxRumble(frame, milliseconds);
    device_->queue.Push(report);
    std::uint32_t wait = 0;
    if (device_->queue.Take(Now(), report, wait))
      ok = Rumble({report[4] / 100.f, report[5] / 100.f, report[2] / 100.f, report[3] / 100.f},
                  report[6] ? report[6] * 10u + device_->link_ms : 0u);
    if (!ok) device_->queue.Clear();
  }
  // SDL holds back levels and stops that follow too closely, then sends them from here.
  Sdl().Update();
  return ok;
}
bool SdlOutput::Rumble(HapticFrame frame, unsigned milliseconds) {
  auto* pad = device_->pad.get();
  const bool had_triggers = (device_->motors & 12u) != 0;
  const float initial_low = had_triggers ? frame.low : std::max(frame.low,HapticTriggerFallback(frame.left));
  const float initial_high = had_triggers ? frame.high : std::max(frame.high,HapticTriggerFallback(frame.right));
  const Uint16 left_level = Level(frame.left);
  const Uint16 right_level = Level(frame.right);
  const bool zero = !milliseconds ||
                    (!Level(initial_low) && !Level(initial_high) && (!had_triggers || (!left_level && !right_level)));
  if (zero && !device_->vibrating) return true;
  if (had_triggers &&
      Sdl().Triggers(pad, zero ? 0u : left_level, zero ? 0u : right_level, zero ? 0u : milliseconds) != 0) {
    device_->motors &= 3u;
  }
  const bool triggers = (device_->motors & 12u) != 0;
  const float low = triggers ? frame.low : std::max(frame.low,HapticTriggerFallback(frame.left));
  const float high = triggers ? frame.high : std::max(frame.high,HapticTriggerFallback(frame.right));
  const bool ok = Sdl().Rumble(pad, zero ? 0u : Level(low), zero ? 0u : Level(high), zero ? 0u : milliseconds) == 0;
  if (ok) device_->vibrating = !zero;
  return ok;
}
} // namespace edtrace
