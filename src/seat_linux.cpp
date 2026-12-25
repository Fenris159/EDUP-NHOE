#include "edtrace/seat.hpp"
#include "edtrace/controller_choice.hpp"
#include "linux_hid_write.hpp"
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <cstdio>
#include <pulse/pulseaudio.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace edtrace::seat {
namespace {
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

std::vector<Device> Pads() {
  std::vector<Device> result;
  std::error_code ec;
  for (const auto& tty : fs::directory_iterator("/sys/class/tty", ec)) {
    const auto name = tty.path().filename().string();
    if (name.rfind("ttyACM",0) && name.rfind("ttyUSB",0)) continue;
    auto node = fs::canonical(tty.path()/"device", ec);
    while (!node.empty() && node != node.root_path()) {
      std::string product, vendor;
      if (std::ifstream(node/"idProduct") >> product) {
        if (product == "ee96" && std::ifstream(node/"idVendor") >> vendor && vendor == "04d8") {
          const auto id = EncodeControllerId("linux-hf8-", fs::canonical(tty.path()/"device", ec).string());
          if (!id.empty()) result.push_back({id, "ForceFeel / HF8 · "+name, 8, "/dev/"+name});
        }
        break;
      }
      node = node.parent_path();
    }
  }
  return result;
}

bool JetPadInterface(const hidraw_report_descriptor& desc) {
  unsigned bits=0,count=0,total=0;
  for (unsigned i=0;i<desc.size;) {
    const unsigned tag=desc.value[i++], length=(tag&3)==3 ? 4 : tag&3;
    if (tag==0xfe || i+length>desc.size) return false;
    unsigned value=0;
    for (unsigned j=0;j<length;++j) value|=unsigned(desc.value[i++]) << (8*j);
    switch (tag&0xfc) {
      case 0x74: bits=value; break;
      case 0x94: count=value; break;
      case 0x84: case 0xa4: case 0xb4: return false;
      case 0x90:
        if (!bits || !count || bits>64 || count>64 || (value&3)!=2) return false;
        total+=bits*count;
        break;
    }
  }
  return total==64;
}

bool JetPadInterface(int fd) {
  hidraw_report_descriptor desc{};
  int size=0;
  if (ioctl(fd,HIDIOCGRDESCSIZE,&size)<0 || size<=0 || size>HID_MAX_DESCRIPTOR_SIZE) return false;
  desc.size=size;
  return ioctl(fd,HIDIOCGRDESC,&desc)>=0 && desc.size==static_cast<unsigned>(size) && JetPadInterface(desc);
}

std::vector<Device> JetPads(AudioScan* scan, const Profile* wanted=nullptr, int* output=nullptr) {
  std::vector<Device> result;
  std::error_code ec;
  for (const auto& node:fs::directory_iterator("/sys/class/hidraw",ec)) {
    std::ifstream props(node.path()/"device/uevent");
    std::string line;
    unsigned vendor=0,product=0;
    while (std::getline(props,line))
      if (std::sscanf(line.c_str(),"HID_ID=0003:%x:%x",&vendor,&product)==2) break;
    if (!JetPadId(vendor,product)) continue;
    hidraw_report_descriptor desc{};
    std::ifstream source(node.path()/"device/report_descriptor",std::ios::binary);
    source.read(reinterpret_cast<char*>(desc.value),sizeof(desc.value));
    desc.size=static_cast<unsigned>(source.gcount());
    if (desc.size && !JetPadInterface(desc)) continue;
    const auto name=node.path().filename().string();
    const auto path="/dev/"+name;
    const int fd=open(path.c_str(),O_WRONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
    if (fd<0) {
      if (scan && errno==EACCES) scan->error="JetPad needs write access to "+path+". Check USB permissions and refresh.";
      continue;
    }
    hidraw_devinfo info{};
    char port[256]{};
    if (ioctl(fd,HIDIOCGRAWINFO,&info)>=0 && info.bustype==BUS_USB &&
        unsigned(info.vendor)==vendor && unsigned(info.product)==product &&
        ioctl(fd,HIDIOCGRAWPHYS(sizeof(port)-1),port)>0 && port[0] && JetPadInterface(fd)) {
      const auto id=EncodeControllerId("linux-jetpad-",std::to_string(vendor)+"-"+std::to_string(product)+"-"+port);
      Device device{id,"Gametrix JetPad · "+name,6,path};
      if (!id.empty() && wanted && wanted->Matches(device)) { *output=fd; return {}; }
      if (!id.empty()) result.push_back(std::move(device));
    }
    close(fd);
  }
  return result;
}

// Load PulseAudio only for a shaker. PipeWire exposes the same client API.
struct Audio {
  void* lib = dlopen("libpulse.so.0", RTLD_NOW | RTLD_LOCAL);
#define PULSE(name) decltype(&pa_##name) name = lib ? reinterpret_cast<decltype(&pa_##name)>(dlsym(lib,"pa_" #name)) : nullptr
  PULSE(mainloop_new); PULSE(mainloop_free); PULSE(mainloop_get_api); PULSE(mainloop_iterate);
  PULSE(context_new); PULSE(context_connect); PULSE(context_get_state); PULSE(context_disconnect);
  PULSE(context_unref); PULSE(context_get_server_info); PULSE(context_get_sink_info_list);
  PULSE(operation_get_state); PULSE(operation_unref);
  PULSE(stream_new); PULSE(stream_connect_playback); PULSE(stream_get_state); PULSE(stream_write);
  PULSE(sample_format_to_string);
  PULSE(stream_writable_size); PULSE(stream_disconnect); PULSE(stream_unref);
#undef PULSE
  pa_mainloop* loop = nullptr;
  pa_context* context = nullptr;
  pa_stream* stream = nullptr;
  AudioScan* report = nullptr;
  bool shared = false;
  std::string primary;
  std::vector<Device> found;
  std::vector<pa_channel_map> maps;
  Tone tone;
  ~Audio() {
    if (stream) { stream_disconnect(stream); stream_unref(stream); }
    if (context) { context_disconnect(context); context_unref(context); }
    if (loop) mainloop_free(loop);
    if (lib) dlclose(lib);
  }
  // PipeWire sends many small requests. Read them all, or the stream starves behind the backlog.
  bool Pump() {
    int events;
    while ((events=mainloop_iterate(loop,0,nullptr)) > 0) {}
    return events >= 0;
  }
  template<class Ready> bool Wait(Ready ready) {
    const auto deadline = Clock::now()+std::chrono::milliseconds(900);
    while (!ready()) {
      if (!Pump() || !PA_CONTEXT_IS_GOOD(context_get_state(context)) || Clock::now() >= deadline) return false;
      usleep(1000);
    }
    return true;
  }
  bool Complete(pa_operation* op) {
    if (!op) return false;
    const bool done = Wait([&]{ return operation_get_state(op) != PA_OPERATION_RUNNING; }) &&
                      operation_get_state(op) == PA_OPERATION_DONE;
    operation_unref(op);
    return done;
  }
  bool Available() const {
    return lib && mainloop_new && mainloop_free && mainloop_get_api && mainloop_iterate &&
           context_new && context_connect && context_get_state && context_disconnect &&
           context_unref && context_get_server_info && context_get_sink_info_list &&
           operation_get_state && operation_unref &&
           stream_new && stream_connect_playback && stream_get_state && stream_write &&
           stream_writable_size && stream_disconnect && stream_unref;
  }
  bool Scan() {
    if (!Available() || !(loop = mainloop_new()) || !(context = context_new(mainloop_get_api(loop),"EDUP-NHOE seats")) ||
        context_connect(context,nullptr,PA_CONTEXT_NOAUTOSPAWN,nullptr) < 0 ||
        !Wait([&]{ return context_get_state(context) == PA_CONTEXT_READY; })) return false;
    if (!Complete(context_get_server_info(context, [](pa_context*,const pa_server_info* info,void* data) {
      if (info && info->default_sink_name) static_cast<Audio*>(data)->primary = info->default_sink_name;
    },this)) || primary.empty()) return false;
    return Complete(context_get_sink_info_list(context, [](pa_context*,const pa_sink_info* info,int end,void* data) {
      auto& a = *static_cast<Audio*>(data);
      if (end || !info || !info->name) return;
      Device device{EncodeControllerId("linux-audio-",info->name), info->description ? info->description : info->name,
                    info->channel_map.channels,info->name};
      device.primary=info->name==a.primary;
      for (unsigned j=0;j<info->channel_map.channels;++j) {
        switch (info->channel_map.map[j]) {
          case PA_CHANNEL_POSITION_FRONT_LEFT: device.layout+='L'; break;
          case PA_CHANNEL_POSITION_FRONT_RIGHT: device.layout+='R'; break;
          case PA_CHANNEL_POSITION_FRONT_CENTER: device.layout+='C'; break;
          case PA_CHANNEL_POSITION_LFE: device.layout+='W'; break;
          case PA_CHANNEL_POSITION_REAR_LEFT: device.layout+='B'; break;
          case PA_CHANNEL_POSITION_REAR_RIGHT: device.layout+='D'; break;
          case PA_CHANNEL_POSITION_FRONT_LEFT_OF_CENTER: device.layout+='F'; break;
          case PA_CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER: device.layout+='G'; break;
          case PA_CHANNEL_POSITION_REAR_CENTER: device.layout+='M'; break;
          case PA_CHANNEL_POSITION_SIDE_LEFT: device.layout+='S'; break;
          case PA_CHANNEL_POSITION_SIDE_RIGHT: device.layout+='T'; break;
          case PA_CHANNEL_POSITION_MONO: device.layout+='O'; break;
          default: device.layout+='Z'; break;
        }
      }
      const char* reason = device.channels < 1 || device.channels > 8 ? "channel-count" :
                           device.id.empty() ? "invalid-id" : device.primary && !a.shared ? "shared-disabled" : "";
      if (a.report) {
        auto format = a.sample_format_to_string ? a.sample_format_to_string(info->sample_spec.format) : nullptr;
        a.report->Record(device, info->sample_spec.rate, format ? format : "unknown", reason);
      }
      if (*reason) return;
      a.found.push_back(std::move(device));
      a.maps.push_back(info->channel_map);
    },this));
  }
  bool Open(const Profile& p) {
    shared = p.shared;
    if (!Scan()) return false;
    for (unsigned i=0; i<found.size(); ++i) {
      if (!p.Matches(found[i])) continue;
      const pa_sample_spec spec{PA_SAMPLE_FLOAT32NE,48000,maps[i].channels};
      stream = stream_new(context,"EDUP-NHOE shakers",&spec,&maps[i]);
      const unsigned frame = sizeof(float)*spec.channels;
      const pa_buffer_attr buffer{frame*1920,frame*960,0,frame*240,UINT32_MAX};
      return stream && stream_connect_playback(stream,found[i].path.c_str(),&buffer,
          static_cast<pa_stream_flags_t>(PA_STREAM_DONT_MOVE | PA_STREAM_NO_REMIX_CHANNELS | PA_STREAM_ADJUST_LATENCY),
          nullptr,nullptr) >= 0 && Wait([&]{ return stream_get_state(stream)==PA_STREAM_READY; });
    }
    return false;
  }
  bool Render(const Profile& p, const Levels& levels, const HapticFrame* frame) {
    if (!Pump() || stream_get_state(stream) != PA_STREAM_READY) return false;
    const auto bytes = stream_writable_size(stream);
    if (bytes == static_cast<size_t>(-1)) return false;
    const auto channels = p.zones.size();
    if (!channels || channels > 8) return false;
    const auto frames = std::min<size_t>(2880,bytes/(channels*sizeof(float)));
    if (!frames) return true;
    float samples[2880*8];
    if (frame) tone.Render(samples,frames,48000,p,*frame);
    else tone.Fill(samples, frames, channels, 48000, levels, p.hz);
    return stream_write(stream,samples,frames*channels*sizeof(float),nullptr,0,PA_SEEK_RELATIVE) >= 0 && Pump();
  }
};
bool WriteAll(int fd, const char* data, std::size_t size, int timeout_ms = 50) {
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
  std::size_t offset = 0;
  while (offset < size) {
    const auto sent = write(fd, data + offset, size - offset);
    if (sent > 0) {
      offset += static_cast<std::size_t>(sent);
      continue;
    }
    if (sent < 0 && errno == EINTR) continue;
    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
      if (remain <= 0) return false;
      pollfd pfd{fd, POLLOUT, 0};
      const int ready = poll(&pfd, 1, static_cast<int>(remain));
      if (ready < 0 && errno == EINTR) continue;
      if (ready <= 0 || (pfd.revents & (POLLHUP | POLLERR | POLLNVAL))) return false;
      continue;
    }
    return false;
  }
  return true;
}
}

std::vector<Device> Devices(int model, Digest, bool shared, AudioScan* scan) {
  if (model == HF8) return Pads();
  if (model == JetPad) return JetPads(scan);
  Audio audio;
  if (!IsAudio(model)) return {};
  audio.report = scan;
  audio.shared = shared;
  if (audio.Scan()) return std::move(audio.found);
  if (scan) scan->error = !audio.Available() ? "Install the PulseAudio client library (libpulse.so.0) and refresh." :
      "Cannot query playback devices. Check PulseAudio or pipewire-pulse and your default output, then refresh.";
  return {};
}

struct Output::Native {
  std::unique_ptr<Audio> audio;
  int fd = -1;
  bool jet = false;
  int previous[8]{};
  ~Native() {
    if (fd >= 0) {
      constexpr char zero[] = "M00\rM10\rM20\rM30\rM40\rM50\rM60\rM70\r";
      if (jet) {
        const auto report=JetPadReport({});
        WriteHidReport(fd,report.data(),report.size(),true);
      } else (void)WriteAll(fd, zero, sizeof(zero) - 1, 100);
      close(fd);
    }
  }
  bool Open(const Profile& p) {
    if (p.model == JetPad) {
      jet=true;
      JetPads(nullptr,&p,&fd);
      return fd>=0 && Render(p,{});
    }
    if (IsAudio(p.model)) {
      audio = std::make_unique<Audio>();
      return audio->Open(p);
    }
    if (p.model != HF8 || p.zones.size()!=8) return false;
    for (const auto& d : Pads()) if (d.id == p.id) {
      fd = open(d.path.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
      if (fd<0) return false;
      termios tty{};
      if (tcgetattr(fd,&tty)) return false;
      cfmakeraw(&tty);
      tty.c_cflag &= ~(CRTSCTS|CSTOPB);
      tty.c_cflag |= CLOCAL|CREAD;
      cfsetspeed(&tty,B115200);
      std::fill_n(previous,8,-1);
      return !tcsetattr(fd,TCSANOW,&tty) && WriteAll(fd, "A0\r", 3) && Render(p, {});
    }
    return false;
  }
  bool Render(const Profile& p, const Levels& levels, const HapticFrame* frame=nullptr) {
    if (audio) return audio->Render(p,levels,frame);
    if (jet) {
      const auto report=JetPadReport(levels);
      return WriteHidReport(fd,report.data(),report.size(),levels==Levels{});
    }
    pollfd port{fd,0,0};
    if (poll(&port,1,0) > 0 && (port.revents & (POLLHUP|POLLERR|POLLNVAL))) return false;
    const auto cmd = PadCommands(levels,previous);
    return cmd.empty() || WriteAll(fd, cmd.data(), cmd.size());
  }
};

Output::~Output() { delete device; }
unsigned Output::Select(std::string_view selection) {
  if (device) return 1;
  profile = Profile::Parse(std::string(selection));
  auto next = std::make_unique<Native>();
  if (!profile.Linux() || !next->Open(profile)) return 0;
  device = next.release();
  held = {};
  held_pulse = {};
  held_active = false;
  ++epoch;
  return 1;
}
bool Output::Apply(HapticFrame frame, unsigned milliseconds, MotorPulse pulse) {
  if (!device) return false;
  if (!milliseconds) frame={};
  held=frame;
  held_pulse=pulse;
  held_active=milliseconds != 0;
  if (milliseconds && pulse.level && pulse.Valid() && !profile.muted &&
      pulse.motor < profile.zones.size() && profile.zones[pulse.motor]!='X') {
    Levels levels{};
    levels[pulse.motor] = pulse.SeatGain();
    const auto hz = profile.hz;
    profile.hz = pulse.hz;
    const bool sent = device->Render(profile,levels);
    profile.hz = hz;
    if (sent) return true;
  } else if (device->Render(profile,device->audio ? Levels{} : profile.Channels(frame),&frame)) return true;
  delete device;
  device = nullptr;
  return false;
}
bool Output::Refill() {
  return !device || !device->audio || Apply(held,held_active,held_pulse);
}
bool Output::Test(const Profile& p,int channel,Digest,int level,int voice) {
  Native output;
  if (channel < 0 || channel >= static_cast<int>(p.zones.size()) || !output.Open(p)) return false;
  auto test=p;
  if (voice<0) test.hz=p.Channel(channel).hz;
  const auto start = Clock::now();
  const auto duration = std::chrono::milliseconds(level < 0 ? 220 : PreviewDuration(voice));
  while (Clock::now()-start < duration + std::chrono::milliseconds(130)) {
    Levels levels{};
    HapticFrame audio{};
    if (Clock::now()-start < duration) {
      if (voice>=0) audio=p.Preview(voice,channel);
      else levels[channel] = p.gain*(level < 0 ? 100 : level)*.0001f;
    }
    if (!output.Render(test,levels,voice>=0 ? &audio : nullptr)) return false;
    usleep(5000);
  }
  return true;
}
}
