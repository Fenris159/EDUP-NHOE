#include "edtrace/seat.hpp"
#include "edtrace/controller_choice.hpp"
#include <windows.h>
#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <setupapi.h>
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

struct Pad {
  HANDLE handle = INVALID_HANDLE_VALUE;
  int previous[8]{};
  bool Write(const std::string& cmd) {
    DWORD written = 0;
    return WriteFile(handle, cmd.data(), static_cast<DWORD>(cmd.size()), &written, nullptr) && written == cmd.size();
  }
  bool Open(const Device& d) {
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
    const auto cmd = PadCommands(levels,previous);
    return cmd.empty() || Write(cmd);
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
  UINT32 capacity = 0;
  Tone tone;
  ~Shaker() {
    if (render) client->Stop();
    CoTaskMemFree(format);
  }
  bool Inspect(IMMDevice* device) {
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(client.GetAddressOf()))) ||
        FAILED(client->GetMixFormat(&format))) return false;
    return format->nChannels && format->nChannels <= 8 && format->nSamplesPerSec >= 8000 &&
           format->wBitsPerSample == 32 && format->nBlockAlign == 4*format->nChannels &&
           (format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
            (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= 22 &&
             reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
  }
  bool Open(const Device& d) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    return SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) &&
           SUCCEEDED(devices->GetDevice(d.path.c_str(), &device)) && Inspect(device.Get()) &&
           format->nChannels == d.channels &&
           SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 400000, 0, format, nullptr)) &&
           SUCCEEDED(client->GetBufferSize(&capacity)) &&
           SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && SUCCEEDED(client->Start());
  }
  bool Render(const Levels& levels, int hz) {
    UINT32 queued = 0;
    if (FAILED(client->GetCurrentPadding(&queued))) return false;
    if (queued >= capacity) return true;
    const auto frames = capacity - queued;
    BYTE* data = nullptr;
    if (FAILED(render->GetBuffer(frames, &data))) return false;
    auto* out = reinterpret_cast<float*>(data);
    tone.Fill(out, frames, format->nChannels, format->nSamplesPerSec, levels, hz);
    return SUCCEEDED(render->ReleaseBuffer(frames, 0));
  }
};

std::vector<Device> AudioDevices() {
  std::vector<Device> result;
  ComPtr<IMMDeviceEnumerator> devices;
  ComPtr<IMMDeviceCollection> list;
  ComPtr<IMMDevice> main;
  UINT count = 0;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
      FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &main)) ||
      FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)) ||
      FAILED(list->GetCount(&count))) return result;
  const auto exclude = EndpointId(main.Get());
  if (exclude.empty()) return result;
  for (UINT i=0; i<count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> props;
    if (FAILED(list->Item(i, &device))) continue;
    const auto id = EndpointId(device.Get());
    Shaker shaker;
    if (id == exclude || id.empty() || !shaker.Inspect(device.Get()) ||
        FAILED(device->OpenPropertyStore(STGM_READ, &props))) continue;
    PROPVARIANT name{};
    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR)
      result.push_back({Key(id), name.pwszVal, shaker.format->nChannels, id});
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

std::vector<Device> Devices(int model, Digest hash) {
  Apartment apartment;
  if (model == HF8) return Pads();
  if (model == Freyja) return SensaDevices(hash);
  return model == Off ? std::vector<Device>{} : AudioDevices();
}

bool Output::Run(const Profile& p, int test, Digest hash) {
  Apartment apartment;
  const auto devices = Devices(p.model, hash);
  const auto d = std::find_if(devices.begin(), devices.end(), [&](const Device& item) {
    return item.id == p.id && !p.id.empty() && item.channels == static_cast<int>(p.zones.size());
  });
  if (d == devices.end()) return false;
  Pad pad;
  Sensa sensa;
  Shaker shaker;
  if (!(p.model == HF8 ? pad.Open(*d) : p.model == Freyja ? sensa.Open(*d, stop) : shaker.Open(*d))) return false;
  connected = true;
  const auto start = GetTickCount64();
  while (!stop) {
    Levels levels{};
    const auto now = GetTickCount64();
    if (test >= 0) {
      if (now-start >= 320) break;
      if (now-start < 220) levels[test] = p.gain*0.01f;
    } else {
      std::lock_guard<std::mutex> guard(lock);
      if (now <= updated+100) levels = p.Channels(p.Mix(current, mode));
    }
    if (!(p.model == HF8 ? pad.Render(levels) : p.model == Freyja ? sensa.Render(levels) :
          shaker.Render(levels, p.hz))) return false;
    Sleep(p.model == HF8 || p.model == Freyja ? 20 : 10);
  }
  return true;
}

void Output::Start(Profile p, Digest hash) {
  stop = false;
  worker = std::thread([this,p,hash] {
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
void Output::Stop() {
  stop = true;
  if (worker.joinable()) worker.join();
  connected = false;
}
void Output::Submit(const SeatEffects& effects, int context, std::uint64_t now) {
  std::lock_guard<std::mutex> guard(lock);
  current = effects;
  mode = context;
  updated = now;
}
bool Output::Test(const Profile& p, int channel, Digest hash) {
  return channel >= 0 && channel < static_cast<int>(p.zones.size()) && Run(p,channel,hash);
}
Output::~Output() {
  Stop();
}
}
