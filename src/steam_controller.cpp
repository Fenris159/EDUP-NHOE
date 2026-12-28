#include "edtrace/steam_controller.hpp"
#include "edtrace/feedback_mix.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#else
#include "linux_hid_write.hpp"
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace edtrace {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Report = std::array<unsigned char,10>;
void Word(Report& r, unsigned offset, unsigned value) {
  r[offset] = static_cast<unsigned char>(value);
  r[offset+1] = static_cast<unsigned char>(value >> 8);
}

// Valve Triton, SDL_hidapi_steam_triton.c and Linux hid-steam (IBEX).
// The receiver's dock collection FF00:2 is never a controller.
struct Endpoint {
  unsigned product = 0;
  bool pads = false;
  bool receiver() const { return product == 0x1304 || product == 0x1305; }
#ifdef _WIN32
  bool unpaced() const { return false; }
#else
  // Bluetooth writes return at once and wait unseen in the host's queue. Other links wait for the device.
  bool unpaced() const { return product == 0x1303; }
#endif
  // Valve's firmware ends a rumble 500 ms after its report, or 100 ms in releases before 28 May 2026.
  std::chrono::milliseconds refresh() const { return unpaced() ? 40ms : 20ms; }
#ifdef _WIN32
  USHORT feature_length = 0, output_length = 0;
  HANDLE file = INVALID_HANDLE_VALUE;
  ~Endpoint() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
  bool write(const Report& r) {
    // Windows WriteFile takes the collection maximum, even for a shorter report ID.
    std::array<unsigned char,65> buffer{};
    std::copy(r.begin(),r.end(),buffer.begin());
    OVERLAPPED pending{};
    DWORD bytes = 0;
    if (!WriteFile(file, buffer.data(), output_length, &bytes, &pending)) {
      if (GetLastError() != ERROR_IO_PENDING) return false;
      if (WaitForSingleObject(file, product == 0x1303 ? 50 : 25) != WAIT_OBJECT_0) CancelIoEx(file, &pending);
      if (!GetOverlappedResult(file, &pending, &bytes, TRUE)) return false;
    }
    return bytes == output_length;
  }
#else
  int file = -1;
  ~Endpoint() { if (file >= 0) close(file); }
  bool write(const Report& r) {
    const int size = r[0] == 0x81 ? 8 : 10;
    return WriteHidReport(file, r.data(), size, r[0] == 0x80 && !(r[4] || r[5] || r[7] || r[8]));
  }
#endif
  bool present() {
#ifdef _WIN32
    HIDD_ATTRIBUTES a{};
    a.Size = sizeof(a);
    return HidD_GetAttributes(file,&a) && a.VendorID == 0x28de && a.ProductID == product;
#else
    pollfd fd{file,0,0};
    int result;
    do { result = poll(&fd,1,0); } while (result < 0 && errno == EINTR);
    return result >= 0 && !(fd.revents & (POLLHUP | POLLERR | POLLNVAL));
#endif
  }
  bool connected() {
    if (!receiver()) return present();
    // Query the shared receiver mailbox only at discovery and after sustained idle.
    for (int attempt=0; attempt<3; ++attempt) {
      if (attempt) std::this_thread::sleep_for(5ms);
      unsigned char status[65]{2,0xb4};
#ifdef _WIN32
      if (!HidD_SetFeature(file,status,feature_length) || !HidD_GetFeature(file,status,feature_length)) continue;
#else
      if (ioctl(file,HIDIOCSFEATURE(64),status) < 0 || ioctl(file,HIDIOCGFEATURE(64),status) < 4) continue;
#endif
      if (status[0] == 2 && status[1] == 0xb4 && status[2] >= 1) return status[3] == 2;
    }
    return false;
  }
};

// One rumble report takes the 2026 controller about 30 ms over Bluetooth on macOS (SDL #16662).
// Its firmware asks for a faster link than that, so Linux may do better.
constexpr auto kBluetoothReport = 30ms;

// The trackpads play 250 us samples and drop any remainder, so one sample is the weakest tap.
// Fainter levels space those taps out in step with the firmware's 8 ms blocks. Below 3% is silence.
struct PadWave {
  unsigned on = 0, period = 4000;
  explicit PadWave(float level) {
    const unsigned wanted = 1 + static_cast<unsigned>(level * 1499);
    if (wanted < 47) return;
    on = std::max(wanted,250u);
    if (wanted < 188) period = wanted < 94 ? 16000 : 8000;
  }
};

struct MotorWriter {
  bool vibrating = false;
  float grip_level = 0;
  Clock::time_point grips_at{};
  struct Pad {
    Clock::time_point until{};
    float level = 0;
  } pads[2];
  unsigned turn = 0;
  Clock::time_point link_free{};
  // At most one report is still on its way to a Bluetooth controller.
  Clock::time_point ready() const { return link_free - kBluetoothReport; }

  // Milliseconds of trackpad pulse to send, 0 to stop one, or -1 to send nothing.
  int BluetoothPulse(Pad& pad, float level, bool both, bool quiet, Clock::time_point now) {
    const auto left = pad.until - now;
    const bool hit = level > pad.level + std::min(.15f,pad.level);
    // Grip refreshes use most of the link. Let short pulses end by themselves.
    const bool fell = left > 40ms && (!level || level < pad.level * .6f);
    if (!level) pad.level = 0;
    if (!fell && !hit && (!level || left > 0ms)) return -1;
    if (!quiet && ready() > now) return -1;
    // Short hits keep shots apart. Longer pulses hold a steady level with fewer reports.
    const int length = !level ? 0 : hit ? 80 : both ? 320 : 160;
    pad = {now + std::chrono::milliseconds(length), level};
    return length;
  }

  template<class Device> bool Send(Device& device, HapticFrame frame, Clock::time_point now) {
    const auto write = [&](const Report& report) {
      if (device.unpaced()) link_free = std::max(link_free, now) + kBluetoothReport;
      return device.write(report);
    };
    Report rumble{0x80};
    Word(rumble,4,static_cast<unsigned>(HapticUnit(frame.low)*65535.f));
    Word(rumble,7,static_cast<unsigned>(HapticUnit(frame.high)*65535.f));
    const bool grips = rumble[4] || rumble[5] || rumble[7] || rumble[8];
    const float strength = std::max(HapticUnit(frame.low),HapticUnit(frame.high));
    const auto write_grips = [&] {
      vibrating = grips;
      grip_level = strength;
      grips_at = now;
      return write(rumble);
    };
    // The motors keep running between reports, so a steady refresh can let a waiting trackpad go first.
    const bool yield = device.unpaced() && device.pads && grips && vibrating &&
                       strength <= grip_level + .15f && now < grips_at + 60ms;
    if ((grips || vibrating) && !yield && !write_grips()) return false;
    if (!device.pads) return true;
    bool pulsed = false;
    // Five repeats is the fewest that plays as a pulse. Fewer can become a click effect.
    const auto direct_pulse = [&](Pad& pad, const PadWave& wave) {
      if (!wave.on && pad.until <= now + 20ms) return -1;
      const int length = wave.on ? static_cast<int>(wave.period / 200) : 0;
      pad.until = now + std::chrono::milliseconds(length);
      return length;
    };
    const bool both = PadWave(HapticUnit(frame.left)).on && PadWave(HapticUnit(frame.right)).on;
    for (const unsigned side : {turn, turn ^ 1}) {
      const float level = HapticUnit(side ? frame.right : frame.left);
      const PadWave wave(level);
      const int length = device.unpaced() ? BluetoothPulse(pads[side],wave.on ? level : 0,both,!HapticNonzero(frame),now)
                                          : direct_pulse(pads[side],wave);
      if (length < 0) continue;
      // Pulse side is reversed on 0x81. A zero pulse stops the pad.
      Report pulse{0x81,static_cast<unsigned char>(side ^ 1)};
      if (length) {
        Word(pulse,2,wave.on);
        Word(pulse,4,wave.period-wave.on);
        Word(pulse,6,length*1000/wave.period);
      }
      if (!write(pulse)) return false;
      pulsed = true;
      if (device.unpaced()) turn = side ^ 1;
    }
    return !yield || pulsed || write_grips();
  }
};

using Device = std::unique_ptr<Endpoint>;
struct Scan {
  std::string_view wanted;
  std::vector<ControllerChoice>* choices;
  std::string diagnostics;
  Device match;
  unsigned matches = 0;

  void LogProduct(unsigned pid) {
    if (!choices) return;
    char device[40];
    std::snprintf(device,sizeof(device)," steam-hid=28de:%04x",pid);
    diagnostics += device;
  }

  void Add(Device device, const std::string& identity) {
    const unsigned pid = device->product;
    // Keep device paths and serials out of logs and the INI.
    std::uint64_t key = 14695981039346656037ULL;
    for (unsigned char c : identity) key = (key ^ c) * 1099511628211ULL;
    char endpoint[32]{};
    std::snprintf(endpoint,sizeof(endpoint),"%04x:%016llx",pid,static_cast<unsigned long long>(key));
    if (!wanted.empty() && !ControllerEqualsIgnoreCase(SteamEndpoint(wanted),endpoint)) return;
    if (!device->connected()) {
      diagnostics += " steam-hid=" + std::string(endpoint) + "/offline-or-status-unavailable";
      return;
    }
    if (!wanted.empty()) {
      if (SteamMotorMask(wanted) == 15 && !device->pads) return;
      device->pads = SteamMotorMask(wanted) == 15;
      match = std::move(device);
      ++matches;
      return;
    }
    const char* link = pid == 0x1302 ? "USB" : pid == 0x1303 ? "Bluetooth" : pid == 0x1304 ? "Puck" : "Receiver";
    std::string label = std::string("Steam Controller (2026) · ") + link;
    if (device->receiver()) label += " " + std::string(endpoint+17);
#ifdef _WIN32
    const std::string prefix = "steam:";
#else
    const std::string prefix = "linux:steam:";
#endif
    choices->push_back({prefix+"2"+endpoint,label+" · Native HID",3});
    if (device->pads) choices->push_back({prefix+"4"+endpoint,label+" · HID + trackpads",15});
    diagnostics += " steam-hid=" + std::string(endpoint) + (device->pads ? "/grips+trackpads" : "/grips");
  }
};

struct HapticReports {
  bool grips = false, pads = false, invalid = false;
  void Observe(unsigned id, unsigned bits, unsigned count, bool data, std::string* log) {
    if (log && log->size() < 16384) {
      char field[80];
      std::snprintf(field,sizeof(field)," report=0x%02x bits=%u count=%u",id,bits,count);
      *log += field;
    }
    if (id != 0x80 && id != 0x81) return;
    bool& found = id == 0x80 ? grips : pads;
    if (found || !data || bits != 8 || count != (id == 0x80 ? 9u : 7u)) invalid = true;
    found = true;
  }
};

#ifdef _WIN32
const char* InspectReports(Endpoint& dev, PHIDP_PREPARSED_DATA data, std::string* log) {
  HIDP_CAPS caps{};
  if (HidP_GetCaps(data,&caps) != HIDP_STATUS_SUCCESS) return "caps";
  dev.feature_length = caps.FeatureReportByteLength;
  dev.output_length = caps.OutputReportByteLength;
  if (log) {
    char info[112];
    std::snprintf(info,sizeof(info)," page=0x%04x usage=0x%04x output=%u feature=%u",
                  caps.UsagePage,caps.Usage,dev.output_length,dev.feature_length);
    *log += info;
  }
  if (caps.UsagePage != 0xff00 || caps.Usage != 1) return "collection";
  USHORT count = caps.NumberOutputValueCaps;
  if (!count) return "no-output-values";
  std::vector<HIDP_VALUE_CAPS> values(count);
  if (HidP_GetValueCaps(HidP_Output,values.data(),&count,data) != HIDP_STATUS_SUCCESS || count != values.size())
    return "value-caps";
  HapticReports reports;
  for (const auto& v : values)
    reports.Observe(v.ReportID,v.BitSize,v.ReportCount,!v.IsAlias && !(v.BitField & 1),log);
  count = caps.NumberOutputButtonCaps;
  if (count) {
    std::vector<HIDP_BUTTON_CAPS> buttons(count);
    if (HidP_GetButtonCaps(HidP_Output,buttons.data(),&count,data) != HIDP_STATUS_SUCCESS || count != buttons.size())
      return "button-caps";
    for (const auto& b : buttons) reports.Observe(b.ReportID,1,0,false,log);
  }
  if (dev.output_length < 10 || dev.output_length > 65) return "output-length";
  if (dev.receiver() && (dev.feature_length < 4 || dev.feature_length > 65)) return "receiver-feature-length";
  if (reports.invalid) return "haptic-layout";
  if (!reports.grips) return "missing-0x80";
  dev.pads = reports.pads;
  return nullptr;
}

void Discover(Scan& scan) {
  GUID hid{};
  HidD_GetHidGuid(&hid);
  auto list = SetupDiGetClassDevsW(&hid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
  if (list == INVALID_HANDLE_VALUE) return;
  SP_DEVICE_INTERFACE_DATA info{};
  info.cbSize = sizeof(info);
  for (DWORD i=0; SetupDiEnumDeviceInterfaces(list,nullptr,&hid,i,&info); ++i) {
    alignas(SP_DEVICE_INTERFACE_DETAIL_DATA_W) unsigned char storage[4096]{};
    auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage);
    detail->cbSize = sizeof(*detail);
    if (!SetupDiGetDeviceInterfaceDetailW(list,&info,detail,sizeof(storage),nullptr,nullptr)) continue;
    std::wstring path(detail->DevicePath);
    CharLowerBuffW(path.data(),static_cast<DWORD>(path.size()));
    if (path.find(L"28de") == path.npos && path.find(L"00001812-0000-1000-8000-00805f9b34fb") == path.npos) continue;
    auto dev = std::make_unique<Endpoint>();
    dev->file = CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    if (dev->file == INVALID_HANDLE_VALUE) continue;
    HIDD_ATTRIBUTES a{};
    a.Size = sizeof(a);
    PHIDP_PREPARSED_DATA data{};
    if (!HidD_GetAttributes(dev->file,&a) || a.VendorID != 0x28de || a.ProductID < 0x1302 ||
        a.ProductID > 0x1305) continue;
    dev->product = a.ProductID;
    scan.LogProduct(dev->product);
    if (!HidD_GetPreparsedData(dev->file,&data)) {
      scan.diagnostics += " steam-skip=preparsed-data";
      continue;
    }
    const auto reason = InspectReports(*dev,data,scan.choices ? &scan.diagnostics : nullptr);
    HidD_FreePreparsedData(data);
    if (reason) {
      scan.diagnostics += std::string(" steam-skip=") + reason;
      continue;
    }
    CloseHandle(dev->file);
    const DWORD access = dev->receiver() ? GENERIC_READ|GENERIC_WRITE : GENERIC_WRITE;
    dev->file = CreateFileW(path.c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
    if (dev->file == INVALID_HANDLE_VALUE) {
      scan.diagnostics += " valve-open-error="+std::to_string(GetLastError());
      continue;
    }
    if (dev->present()) scan.Add(std::move(dev),std::string(path.begin(),path.end()));
  }
  SetupDiDestroyDeviceInfoList(list);
}
#else
bool Reports(const hidraw_report_descriptor& desc, bool& pads, std::string* log) {
  unsigned page=0,usage=0,depth=0,id=0,bits=0,count=0;
  bool controller=false;
  HapticReports reports;
  for (unsigned i=0; i<desc.size;) {
    const auto tag=desc.value[i++];
    const unsigned size=(tag&3)==3 ? 4 : tag&3;
    if (tag==0xfe || i+size>desc.size) return false;
    unsigned value=0;
    for (unsigned j=0;j<size;++j) value |= unsigned(desc.value[i++])<<(8*j);
    switch (tag&0xfc) {
      case 0x04: page=value; break;
      case 0x08: usage=value; break;
      case 0x74: bits=value; break;
      case 0x84: id=value; break;
      case 0x94: count=value; break;
      case 0xa0:
        if (!depth++) {
          controller=page==0xff00 && usage==1 && value==1;
          if (log) {
            char info[64];
            std::snprintf(info,sizeof(info)," page=0x%04x usage=0x%04x",page,usage);
            *log += info;
          }
        }
        break;
      case 0xc0:
        if (!depth) return false;
        --depth; break;
      case 0xa4: case 0xb4: return false;
      case 0x90:
        reports.Observe(id,bits,count,depth && controller && !(value&1),log);
        break;
    }
    if (!(tag&0x0c)) usage=0;
  }
  pads=reports.pads;
  return !depth && reports.grips && !reports.invalid;
}

void Discover(Scan& scan) {
  namespace fs = std::filesystem;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator("/sys/class/hidraw",ec)) {
    const auto node=fs::canonical(entry.path()/"device",ec);
    if (ec) continue;
    std::ifstream properties(node/"uevent");
    std::string line,physical,unique;
    unsigned bus=0,vendor=0,pid=0;
    while (std::getline(properties,line)) {
      if (line.rfind("HID_ID=",0)==0) std::sscanf(line.c_str(),"HID_ID=%x:%x:%x",&bus,&vendor,&pid);
      if (line.rfind("HID_UNIQ=",0)==0) unique=line.substr(9);
      if (line.rfind("HID_PHYS=",0)==0) physical=line.substr(9);
    }
    if (vendor!=0x28de || pid<0x1302 || pid>0x1305 || bus!=(pid==0x1303 ? BUS_BLUETOOTH : BUS_USB)) continue;
    scan.LogProduct(pid);
    if (!unique.empty()) physical=unique;
    if (physical.empty()) { scan.diagnostics+=" steam-skip=no-identity"; continue; }
    auto dev=std::make_unique<Endpoint>();
    dev->product=pid;
    if (dev->receiver()) {
      unsigned slot=0;
      if (!(std::ifstream(node.parent_path()/"bInterfaceNumber")>>std::hex>>slot) || slot<2 || slot>5) {
        scan.diagnostics+=" steam-skip=receiver-interface"; continue;
      }
      physical += "/"+std::to_string(slot);
    }
    // Opening hid-steam's client node can withdraw a live kernel gamepad.
    bool owned=false;
    for (const auto& sibling : fs::directory_iterator(node.parent_path(),ec)) {
      if (sibling.path().filename().string().find("28DE:") == std::string::npos) continue;
      if (bus == BUS_BLUETOOTH && sibling.path() != node) {
        if (unique.empty()) continue;
        std::ifstream peer(sibling.path()/"uevent");
        while (std::getline(peer,line) && line != "HID_UNIQ="+unique) {}
        if (!peer) continue;
      }
      const auto driver=fs::read_symlink(sibling.path()/"driver",ec).filename();
      if ((driver=="hid-steam" || driver=="steam") && fs::exists(sibling.path()/"input",ec)) owned=true;
    }
    if (owned) { scan.diagnostics+=" steam-skip=kernel-gamepad-active"; continue; }
    const auto path="/dev/"+entry.path().filename().string();
    dev->file=open(path.c_str(),(dev->receiver() ? O_RDWR : O_WRONLY)|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
    if (dev->file<0) { scan.diagnostics+=" steam-open-error="+std::to_string(errno); continue; }
    hidraw_devinfo info{};
    hidraw_report_descriptor desc{};
    int size=0;
    if (ioctl(dev->file,HIDIOCGRAWINFO,&info)<0 || info.vendor!=0x28de || info.product!=int(pid) ||
        info.bustype!=bus || ioctl(dev->file,HIDIOCGRDESCSIZE,&size)<0 || size<=0 || size>HID_MAX_DESCRIPTOR_SIZE) {
      scan.diagnostics+=" steam-skip=hid-info"; continue;
    }
    desc.size=static_cast<unsigned>(size);
    if (ioctl(dev->file,HIDIOCGRDESC,&desc)<0 || desc.size!=static_cast<unsigned>(size) || !Reports(desc,dev->pads,scan.choices ? &scan.diagnostics : nullptr)) {
      scan.diagnostics+=" steam-skip=descriptor"; continue;
    }
    scan.Add(std::move(dev),physical);
  }
}
#endif

Device Open(std::string_view id) {
  Scan scan{id,nullptr,{},{}};
  Discover(scan);
  return scan.matches==1 ? std::move(scan.match) : nullptr;
}
}

void AppendSteamControllers(std::vector<ControllerChoice>& choices, std::string& diagnostics) {
  Scan scan{{},&choices,{},{}};
  Discover(scan);
  diagnostics+=scan.diagnostics;
}

unsigned TestSteamController(std::string_view id, int motor, float gain) {
  auto device=Open(id);
  const auto mask=SteamMotorMask(id);
  if (!device || motor>3 || (motor>=0 && !(mask&(1u<<motor)))) return 0;
  const auto level=[&](int i) { return (motor<0 || i==motor) ? HapticUnit(gain)*(motor < 0 ? .45f : 1.f) : 0.f; };
  MotorWriter writer;
  bool ok=true;
  const auto end = Clock::now() + std::chrono::milliseconds(motor < 0 ? 300 : kMotorPulseMs);
  while (Clock::now() < end && ok) {
    ok=writer.Send(*device,{level(0),level(1),level(2),level(3)},Clock::now());
    std::this_thread::sleep_for(device->refresh()+5ms);
  }
  return writer.Send(*device,{},Clock::now()) && ok ? mask : 0;
}

struct SteamControllerOutput::Worker {
  std::mutex mutex;
  std::condition_variable wake;
  std::atomic<unsigned> mask{0},epoch{0},error{0};
  HapticFrame latest{};
  routing::PulseWindow peaks;
  bool pending_frame=false;
  Clock::time_point expires{}, hold_until{};
  bool quit=false;
  std::thread thread;

  explicit Worker(std::string id) : thread([this,id] {
    std::unique_lock<std::mutex> lock(mutex);
    while (!quit) {
      lock.unlock();
      Device device;
      try { device=Open(id); } catch (...) {}
      lock.lock();
      if (!device) {
        error=3;
        wake.wait_for(lock,500ms,[&]{return quit;});
        continue;
      }
      latest={};
      peaks={};
      pending_frame=false;
      hold_until={};
      error=0;
      mask=SteamMotorMask(id);
      ++epoch;
      MotorWriter writer;
      auto probe=Clock::now()+500ms;
      auto next=Clock::now();
      auto receiver_check=next+10s;
      bool active=false;
      while (!quit) {
        auto now=Clock::now();
        if (now<hold_until) { const auto deadline=hold_until; wake.wait_until(lock,deadline); continue; }
        const bool fresh=now<expires && HapticNonzero(latest);
        const bool due=((active || pending_frame) && !fresh) || (fresh && (!active || now>=next));
        if (due && now>=writer.ready()) {
          pending_frame=false;
          if (now>=expires) peaks={};
          receiver_check=now+10s;
          const auto frame=peaks.Take(fresh ? latest : HapticFrame{},std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
          active=HapticNonzero(frame);
          if (active && !fresh) hold_until=now+8ms;
          next=now+device->refresh();
          lock.unlock();
          const bool ok=writer.Send(*device,frame,now);
          lock.lock();
          if (!ok) { error=4; break; }
          continue;
        }
        if (now>=probe) {
          lock.unlock();
          const bool check_slot=device->receiver() && !active && now>=receiver_check;
          const bool connected=check_slot ? device->connected() : device->present();
          if (check_slot) receiver_check=now+10s;
          lock.lock();
          if (!connected) { error=3; break; }
          probe=Clock::now()+500ms;
          continue;
        }
        wake.wait_until(lock,due ? writer.ready() : active ? std::min({next,expires,probe}) : probe);
      }
      mask=0;
      ++epoch;
      lock.unlock();
      writer.Send(*device,{},Clock::now());
      device.reset();
      lock.lock();
      if (!quit) wake.wait_for(lock,500ms,[&]{return quit;});
    }
  }) {}
  ~Worker() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      quit=true;
    }
    wake.notify_one();
    thread.join();
  }
};

SteamControllerOutput::SteamControllerOutput()=default;
SteamControllerOutput::~SteamControllerOutput()=default;
unsigned SteamControllerOutput::Select(std::string_view id) {
  if (!worker_ && SteamMotorMask(id)) worker_=std::make_unique<Worker>(std::string(id));
  return MotorMask();
}
unsigned SteamControllerOutput::MotorMask() const { return worker_ ? worker_->mask.load() : 0; }
unsigned SteamControllerOutput::DeviceEpoch() const { return worker_ ? worker_->epoch.load() : 0; }
unsigned SteamControllerOutput::Error() const { return worker_ ? worker_->error.load() : 0; }
bool SteamControllerOutput::Apply(HapticFrame frame, unsigned duration) {
  if (!worker_) return false;
  std::lock_guard<std::mutex> lock(worker_->mutex);
  if (!MotorMask()) return false;
  if (duration && !HapticNonzero(frame) && !HapticNonzero(worker_->latest)) return true;
  if (!duration || HapticNonzero(frame)) worker_->hold_until={};
  worker_->latest=duration ? frame : HapticFrame{};
  if (!duration) { worker_->peaks={}; worker_->pending_frame=false; }
  else if (HapticNonzero(frame)) worker_->pending_frame=true;
  const auto now=Clock::now();
  worker_->peaks.Record(worker_->latest,std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
  worker_->expires=now+std::chrono::milliseconds(std::min(duration,120u));
  worker_->wake.notify_one();
  return true;
}
}
