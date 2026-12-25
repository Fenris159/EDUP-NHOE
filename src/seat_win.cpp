#include "edtrace/seat.hpp"
#include "edtrace/controller_choice.hpp"
#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <devguid.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <array>
#include <cstring>
#include <sstream>

namespace edtrace::seat {
using Microsoft::WRL::ComPtr;


namespace {
struct Apartment {
  HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

std::string Key(const std::wstring& value) {
  return EncodeControllerId("", {reinterpret_cast<const char*>(value.data()), value.size()*sizeof(wchar_t)});
}

std::vector<Device> Pads() {
  std::vector<Device> result;
  auto list = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
  if (list == INVALID_HANDLE_VALUE) return result;
  SP_DEVINFO_DATA info{};
  info.cbSize = sizeof(info);
  for (DWORD i = 0; SetupDiEnumDeviceInfo(list, i, &info); ++i) {
    wchar_t instance[256]{}, port[32]{};
    if (!SetupDiGetDeviceInstanceIdW(list, &info, instance, 256, nullptr) ||
        _wcsnicmp(instance, L"USB\\VID_04D8&PID_EE96", 21)) continue;
    HKEY key = SetupDiOpenDevRegKey(list, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
    if (key == INVALID_HANDLE_VALUE) continue;
    DWORD size = sizeof(port);
    const auto status = RegGetValueW(key, nullptr, L"PortName", RRF_RT_REG_SZ, nullptr, port, &size);
    RegCloseKey(key);
    if (!status && !wcsncmp(port, L"COM", 3) && port[3] && !port[3+wcsspn(port+3,L"0123456789")])
      result.push_back({Key(instance), std::wstring(L"ForceFeel / HF8 · ") + port, 8, port});
  }
  SetupDiDestroyDeviceInfoList(list);
  return result;
}

bool JetPadInterface(HANDLE file) {
  HIDD_ATTRIBUTES attr{};
  attr.Size=sizeof(attr);
  PHIDP_PREPARSED_DATA data{};
  if (!HidD_GetAttributes(file,&attr) || !JetPadId(attr.VendorID,attr.ProductID) ||
      !HidD_GetPreparsedData(file,&data)) return false;
  HIDP_CAPS caps{};
  HIDP_VALUE_CAPS values[8]{};
  USHORT count=8;
  const bool valid=HidP_GetCaps(data,&caps)==HIDP_STATUS_SUCCESS && caps.OutputReportByteLength==9 &&
      !caps.NumberOutputButtonCaps && caps.NumberOutputValueCaps<=8 &&
      HidP_GetValueCaps(HidP_Output,values,&count,data)==HIDP_STATUS_SUCCESS && count==caps.NumberOutputValueCaps;
  HidD_FreePreparsedData(data);
  if (!valid) return false;
  unsigned bits=0;
  for (unsigned i=0;i<count;++i) {
    const auto& v=values[i];
    if (v.ReportID || !v.BitSize || v.BitSize>64 || !v.ReportCount || v.ReportCount>64) return false;
    if (v.IsAlias) continue;
    unsigned fields=v.ReportCount;
    if (v.IsRange) {
      fields=v.Range.DataIndexMax-v.Range.DataIndexMin+1;
      if (!fields || fields>64 || (v.ReportCount!=1 && v.ReportCount!=fields)) return false;
    }
    bits+=v.BitSize*fields;
  }
  return bits==64;
}

std::vector<Device> JetPads() {
  std::vector<Device> result;
  GUID hid{};
  HidD_GetHidGuid(&hid);
  auto list=SetupDiGetClassDevsW(&hid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
  if (list==INVALID_HANDLE_VALUE) return result;
  SP_DEVICE_INTERFACE_DATA info{};
  info.cbSize=sizeof(info);
  for (DWORD i=0;SetupDiEnumDeviceInterfaces(list,nullptr,&hid,i,&info);++i) {
    alignas(SP_DEVICE_INTERFACE_DETAIL_DATA_W) unsigned char storage[4096]{};
    auto detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage);
    detail->cbSize=sizeof(*detail);
    if (!SetupDiGetDeviceInterfaceDetailW(list,&info,detail,sizeof(storage),nullptr,nullptr)) continue;
    std::wstring path(detail->DevicePath);
    CharLowerBuffW(path.data(),static_cast<DWORD>(path.size()));
    if (path.find(L"vid_231d&")==path.npos && path.find(L"vid_16c0&")==path.npos) continue;
    auto file=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    if (file==INVALID_HANDLE_VALUE) continue;
    const bool valid=JetPadInterface(file);
    CloseHandle(file);
    const auto id=Key(path);
    if (valid && !id.empty()) result.push_back({id,L"Gametrix JetPad · USB",6,path});
  }
  SetupDiDestroyDeviceInfoList(list);
  return result;
}

struct Pad {
  HANDLE handle = INVALID_HANDLE_VALUE;
  bool jet = false;
  int previous[8]{};
  bool Write(const std::string& cmd) {
    DWORD written = 0;
    return WriteFile(handle, cmd.data(), static_cast<DWORD>(cmd.size()), &written, nullptr) && written == cmd.size();
  }
  bool Open(const Device& d, bool jetpad) {
    if (jetpad) {
      handle=CreateFileW(d.path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
      if (handle==INVALID_HANDLE_VALUE) return false;
      if (!JetPadInterface(handle)) {
        CloseHandle(handle);
        handle=INVALID_HANDLE_VALUE;
        return false;
      }
      jet=true;
      return Render({});
    }
    handle = CreateFileW((L"\\\\.\\" + d.path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                         OPEN_EXISTING, 0, nullptr);
    DCB state{};
    state.DCBlength = sizeof(state);
    state.BaudRate = CBR_115200;
    state.fBinary = TRUE;
    state.ByteSize = 8;
    state.XonChar = 0x11;
    state.XoffChar = 0x13;
    COMMTIMEOUTS timeout{MAXDWORD,0,0,0,50};
    if (handle == INVALID_HANDLE_VALUE || !SetCommState(handle, &state) ||
        !SetCommTimeouts(handle, &timeout) || !Write("A0\r")) return false;
    std::fill_n(previous, 8, -1);
    return Render({});
  }
  bool Render(const Levels& levels) {
    if (jet) {
      const auto report=JetPadReport(levels);
      OVERLAPPED pending{};
      DWORD written=0;
      if (!WriteFile(handle,report.data(),static_cast<DWORD>(report.size()),&written,&pending)) {
        if (GetLastError()!=ERROR_IO_PENDING) return false;
        if (WaitForSingleObject(handle,25)!=WAIT_OBJECT_0) CancelIoEx(handle,&pending);
        if (!GetOverlappedResult(handle,&pending,&written,TRUE)) return false;
      }
      return written==report.size();
    }
    const auto cmd = PadCommands(levels,previous);
    if (!cmd.empty()) return Write(cmd);
    // An idle pad gets no writes, so ask the port whether it is still there.
    DWORD errors = 0;
    return ClearCommError(handle,&errors,nullptr);
  }
  ~Pad() {
    if (handle != INVALID_HANDLE_VALUE) {
      std::fill_n(previous, 8, -1);
      Render({});
      CloseHandle(handle);
    }
  }
};

std::wstring EndpointId(IMMDevice* device) {
  LPWSTR id = nullptr;
  if (FAILED(device->GetId(&id))) return {};
  std::wstring value(id);
  CoTaskMemFree(id);
  return value;
}

struct Shaker {
  ComPtr<IAudioClient> client;
  ComPtr<IAudioRenderClient> render;
  WAVEFORMATEX* format = nullptr;
  UINT32 capacity = 0, target = 0;
  Tone tone;
  ~Shaker() {
    if (render) client->Stop();
    CoTaskMemFree(format);
  }
  unsigned valid_bits = 0;
  bool floating = false;
  std::vector<float> samples;
  std::string Inspect(IMMDevice* device) {
    auto hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(hr)) return "activate-" + std::to_string(hr);
    hr = client->GetMixFormat(&format);
    if (FAILED(hr)) return "mix-format-" + std::to_string(hr);
    return CheckFormat();
  }
  std::string CheckFormat() {
    if (!format->nChannels || format->nChannels > 8) return "channel-count";
    if (format->nSamplesPerSec < 8000) return "sample-rate";
    const bool ext = format->wFormatTag == WAVE_FORMAT_EXTENSIBLE;
    if (ext && format->cbSize < 22) return "short-format";
    const auto* wave = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format);
    const unsigned bits = format->wBitsPerSample;
    if (format->nBlockAlign != (bits/8)*format->nChannels) return "block-alignment";
    floating = ext ? wave->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (floating)
      return bits == 32 ? "" : "float-width";
    if (ext ? wave->SubFormat != KSDATAFORMAT_SUBTYPE_PCM : format->wFormatTag != WAVE_FORMAT_PCM)
      return "non-pcm";
    valid_bits = ext && wave->Samples.wValidBitsPerSample ? wave->Samples.wValidBitsPerSample : bits;
    if ((bits != 16 && bits != 24 && bits != 32) || valid_bits < 2 || valid_bits > bits) return "pcm-width";
    return {};
  }
  void WritePcm(BYTE* out, unsigned count) const {
    const unsigned bits = format->wBitsPerSample;
    const auto scale = std::int64_t{1} << (valid_bits-1);
    for (unsigned i=0; i<count; ++i) {
      const auto scaled = std::llround(std::clamp<double>(samples[i],-1.,1.)*scale);
      const auto word = static_cast<std::uint32_t>(std::min<std::int64_t>(scaled,scale-1)) << (bits-valid_bits);
      for (unsigned shift=0; shift<bits; shift+=8) *out++ = static_cast<BYTE>(word >> shift);
    }
  }
  std::string Layout() const {
    std::string result;
    if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= 22) {
      const auto mask = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format)->dwChannelMask;
      constexpr std::string_view positions="LRCWBDFGMST";
      for (unsigned b=0;b<32;++b) if (mask & (1u<<b)) result += b<positions.size() ? positions[b] : 'Z';
    }
    if (result.size()!=format->nChannels)
      return format->nChannels==1 ? "O" : format->nChannels==2 ? "LR" : std::string(format->nChannels,'Z');
    return result;
  }
  bool Open(const Device& d) {
    static constexpr GUID shaker_session{0xee95d9bb,0x1bd5,0x4b63,{0x85,0x7f,0xbb,0xdf,0x2d,0xb7,0x14,0x3c}};
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    const bool opened = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) &&
           SUCCEEDED(devices->GetDevice(d.path.c_str(), &device)) && Inspect(device.Get()).empty() &&
           format->nChannels == d.channels && Layout()==d.layout &&
           SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 400000, 0, format, &shaker_session)) &&
           SUCCEEDED(client->GetBufferSize(&capacity)) &&
           SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && SUCCEEDED(client->Start());
    if (opened) {
      REFERENCE_TIME period=0;
      if (FAILED(client->GetDevicePeriod(&period,nullptr))) period=200000;
      const auto frames=static_cast<UINT32>((period*format->nSamplesPerSec+9999999)/10000000);
      target=std::min(capacity,std::max<UINT32>(format->nSamplesPerSec/50,frames*2));
      ComPtr<IAudioSessionControl> session;
      if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&session))))
        session->SetDisplayName(L"EDUP-NHOE shakers",nullptr);
    }
    if (opened && valid_bits) samples.resize(capacity*format->nChannels);
    return opened;
  }
  bool Render(const Profile& p, const Levels& levels, HapticFrame audio, int test) {
    if (!test && format->nChannels != p.zones.size()) return false;
    UINT32 queued = 0;
    if (FAILED(client->GetCurrentPadding(&queued))) return false;
    if (queued >= target) return true;
    const auto frames = target - queued;
    BYTE* data = nullptr;
    if (FAILED(render->GetBuffer(frames, &data))) return false;
    auto* out = valid_bits ? samples.data() : reinterpret_cast<float*>(data);
    if (test) tone.Fill(out, frames, format->nChannels, format->nSamplesPerSec, levels, test);
    else tone.Render(out,frames,format->nSamplesPerSec,p,audio);
    if (valid_bits) WritePcm(data, frames*format->nChannels);
    return SUCCEEDED(render->ReleaseBuffer(frames, 0));
  }
};

std::vector<Device> AudioDevices(bool shared, AudioScan* scan) {
  std::vector<Device> result;
  ComPtr<IMMDeviceEnumerator> devices;
  ComPtr<IMMDeviceCollection> list;
  ComPtr<IMMDevice> main;
  UINT count = 0;
  if (scan) scan->error = "Cannot query Windows playback devices. Check Windows Audio and the default playback device.";
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
      FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &main)) ||
      FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)) ||
      FAILED(list->GetCount(&count))) return result;
  const auto exclude = EndpointId(main.Get());
  if (exclude.empty()) return result;
  if (scan) scan->error.clear();
  for (UINT i=0; i<count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> props;
    if (FAILED(list->Item(i, &device))) continue;
    const auto id = EndpointId(device.Get());
    Shaker shaker;
    Device d{Key(id), L"Audio output " + std::to_wstring(i+1), 0, id, {}, id == exclude};
    PROPVARIANT name{};
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &props)) &&
        SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
      d.name = name.pwszVal;
    auto reason = shaker.Inspect(device.Get());
    const auto* fmt = shaker.format;
    if (fmt) {
      d.channels = fmt->nChannels;
      if (d.channels > 0 && d.channels <= 8) d.layout = shaker.Layout();
    }
    if (d.id.empty()) reason = "invalid-id";
    else if (!shared && d.primary) reason = "shared-disabled";
    if (scan) {
      std::string type = "unknown";
      if (fmt) {
        if (shaker.valid_bits) type = "pcm" + std::to_string(shaker.valid_bits);
        else if (shaker.floating) type = "float";
        else type = "tag" + std::to_string(fmt->wFormatTag);
        type += "/" + std::to_string(fmt->wBitsPerSample);
      }
      scan->Record(d, fmt ? fmt->nSamplesPerSec : 0, type, reason);
    }
    if (reason.empty()) result.push_back(std::move(d));
    PropVariantClear(&name);
  }
  return result;
}

std::vector<Device> SensaDevices(Digest hash) {
  for (int folder : {CSIDL_PROGRAM_FILES, CSIDL_PROGRAM_FILESX86}) {
    wchar_t root[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, folder, nullptr, 0, root))) continue;
    const auto dir = std::wstring(root) + L"\\SimHub\\";
    const auto har = dir + L"HAR.dll", provider = dir + L"Interhaptics.RazerProvider.dll";
    if (GetFileAttributesW(har.c_str()) != INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(provider.c_str()) != INVALID_FILE_ATTRIBUTES &&
        hash(har) == "83355c3448c0ed3b7d6032e862ccabcd77d8f6014dd5b26c4e223f86314a1ba4" &&
        hash(provider) == "9fcbfaf6bc245e79ff5e98dae18f1cf4aa93c6dd87d7ffbe26bc26baa1ef6fa2")
      return {{"sensa", L"Razer Sensa HD provider · SimHub", 6, dir}};
  }
  return {};
}

template<class T> bool Bind(HMODULE module, const char* name, T& fn) {
  auto proc = GetProcAddress(module, name);
  std::memcpy(&fn, &proc, sizeof(fn));
  return fn != nullptr;
}

struct Sensa {
  struct Target { int sign, group, side; };
  HMODULE har = nullptr, provider = nullptr;
  void (*quit)() = nullptr, (*render)() = nullptr;
  bool (*clean)() = nullptr;
  bool (*present)() = nullptr;
  void (*compute)(double) = nullptr, (*intensity)(int,double) = nullptr;
  void (*play)(int,double,double,double) = nullptr, (*stop)(int) = nullptr;
  int ids[6]{-1,-1,-1,-1,-1,-1};
  bool active[6]{};
  bool started = false;
  ULONGLONG start = 0;
  bool Open(const Device& d, const std::atomic<bool>& stop_flag) {
    if (GetModuleHandleW(L"HAR.dll") || GetModuleHandleW(L"Interhaptics.RazerProvider.dll")) return false;
    har = LoadLibraryExW((d.path + L"HAR.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!har) return false;
    provider = LoadLibraryExW((d.path + L"Interhaptics.RazerProvider.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    bool (*init)(), (*begin)();
    void (*target)(int,Target*,int);
    int (*effect)(double*,int,double*,int,double,double,double*,int,BYTE);
    if (!provider || !Bind(har,"Init",init) || !Bind(har,"Quit",quit) ||
        !Bind(har,"AddParametricEffect",effect) || !Bind(har,"AddTargetToEventMarshal",target) ||
        !Bind(har,"PlayEvent",play) || !Bind(har,"StopEvent",stop) ||
        !Bind(har,"SetEventIntensity",intensity) || !Bind(har,"ComputeAllEvents",compute) ||
        !Bind(provider,"ProviderInit",begin) || !Bind(provider,"ProviderClean",clean) ||
        !Bind(provider,"ProviderIsPresent",present) || !Bind(provider,"ProviderRenderHaptics",render) ||
        !init()) return false;
    if (!begin()) { quit(); return false; }
    started = true;
    start = GetTickCount64();
    constexpr int groups[] = {305,203,202}; // Upper leg, waist, chest
    for (int i=0; i<6; ++i) {
      double transient[]{0.02,1.0,1.0};
      ids[i] = effect(nullptr,0,nullptr,0,65,300,transient,3,0);
      if (ids[i] < 0) return false;
      Target command{1, groups[i/2], 2-i%2};
      target(ids[i], &command, 1);
    }
    while (!stop_flag && !present() && GetTickCount64()-start < 1000) Sleep(30);
    return !stop_flag && present();
  }
  bool Render(const Levels& levels) {
    if (!present()) return false;
    const double now = (GetTickCount64()-start)*0.001;
    for (int i=0; i<6; ++i) {
      if (levels[i] > 0) {
        intensity(ids[i], levels[i]);
        play(ids[i], -now, 0, 0);
        active[i] = true;
      } else if (active[i]) {
        stop(ids[i]);
        active[i] = false;
      }
    }
    compute(now);
    render();
    return true;
  }
  ~Sensa() {
    if (started) {
      for (int id : ids) if (id >= 0) stop(id);
      clean();
      quit();
    }
    if (provider) FreeLibrary(provider);
    if (har) FreeLibrary(har);
  }
};

}

std::vector<Device> Devices(int model, Digest hash, bool shared, AudioScan* scan) {
  Apartment apartment;
  if (model == HF8) return Pads();
  if (model == JetPad) return JetPads();
  if (model == Freyja) return SensaDevices(hash);
  return model == Off ? std::vector<Device>{} : AudioDevices(shared,scan);
}

bool Output::Run(Profile& p, int test, Digest hash, int level, int voice) {
  Apartment apartment;
  const auto devices = Devices(p.model, hash,p.shared);
  const auto d = std::find_if(devices.begin(), devices.end(), [&](const Device& item) {
    return p.Matches(item);
  });
  if (d == devices.end()) return false;
  Pad pad;
  Sensa sensa;
  Shaker shaker;
  const bool usb=p.model==HF8 || p.model==JetPad;
  if (!(usb ? pad.Open(*d,p.model==JetPad) : p.model == Freyja ? sensa.Open(*d, stop) : shaker.Open(*d))) return false;
  connected = true;
  const auto start = GetTickCount64();
  while (!stop) {
    Levels levels{};
    HapticFrame audio{};
    const auto now = GetTickCount64();
    int sample_hz = 0;
    if (test >= 0) {
      const unsigned duration = level < 0 ? 220 : PreviewDuration(voice);
      if (now-start >= duration+100) break;
      if (now-start < duration) {
        if (voice>=0) audio=p.Preview(voice,test);
        else levels[test] = p.gain*(level < 0 ? 100 : level)*.0001f;
      }
    } else {
      std::lock_guard<std::mutex> guard(lock);
      if (pending.model) {
        p=std::move(pending);
        pending={};
      }
      if (now <= updated+100) {
        const auto& fx=window.start && now<=window.start+40 ? window.peak : current;
        if (sample.level) {
          levels[sample.motor]=sample.SeatGain();
          sample_hz=sample.hz;
        } else if (IsAudio(p.model)) audio=p.AudioFrame(fx,mode);
        else levels = p.Channels(p.Mix(fx, mode));
        window={};
      }
    }
    if (!(usb ? pad.Render(levels) : p.model == Freyja ? sensa.Render(levels) :
          shaker.Render(p,levels,audio,test>=0 && voice<0 ? p.Channel(test).hz : sample_hz))) return false;
    if (IsAudio(p.model)) Sleep(5);
    else {
      // Follow the control tick, so the seat starts and stops with the other outputs.
      std::unique_lock<std::mutex> guard(lock);
      wake.wait_for(guard,std::chrono::milliseconds(test>=0 ? 20 : 40),[&]{return submitted || stop;});
      submitted=false;
    }
  }
  return true;
}

void Output::Start(Profile p, Digest hash) {
  stop = false;
  worker = std::thread([this,p,hash]() mutable {
    try {
      while (!stop) {
        Run(p,-1,hash);
        connected = false;
        for (int i=0; i<50 && !stop; ++i) Sleep(100);
      }
    } catch (...) {
      connected = false;
    }
  });
}
void Output::Tune(const Profile& profile) {
  std::lock_guard<std::mutex> guard(lock);
  pending=profile;
}
void Output::Stop() {
  {
    std::lock_guard<std::mutex> guard(lock);
    stop = true;
  }
  wake.notify_all();
  if (worker.joinable()) worker.join();
  window={};
  updated=0;
  connected = false;
}
void Output::Submit(const SeatEffects& effects, int context, std::uint64_t now, MotorPulse pulse) {
  std::lock_guard<std::mutex> guard(lock);
  if (pulse.level || context<0) window={};
  else window.Record(effects,context,now);
  current = effects;
  sample = pulse;
  mode = context;
  updated = now;
  submitted = true;
  wake.notify_one();
}
bool Output::Test(const Profile& p, int channel, Digest hash, int level, int voice) {
  auto test=p;
  return channel >= 0 && channel < static_cast<int>(p.zones.size()) && Run(test,channel,hash,level,voice);
}
Output::~Output() {
  Stop();
}
}
