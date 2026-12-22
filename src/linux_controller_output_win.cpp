#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <deque>

#include "edtrace/linux_controller_output.hpp"
#include "edtrace/feedback_mix.hpp"
#include "edtrace/flight_stick.hpp"
#include "edtrace/mac_haptics.hpp"

namespace edtrace {
namespace {
std::wstring UnixPath(const std::wstring& path) {
  using Convert = char* (__cdecl*)(const wchar_t*);
  const auto raw = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "wine_get_unix_file_name");
  Convert convert{};
  std::memcpy(&convert, &raw, sizeof(convert));
  if (!convert) return {};
  char* name = convert(path.c_str());
  if (!name) return {};
  const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, nullptr, 0);
  std::wstring unix_path;
  if (size > 1) {
    unix_path.resize(static_cast<std::size_t>(size));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, unix_path.data(), size);
    unix_path.pop_back();
  }
  HeapFree(GetProcessHeap(), 0, name);
  return unix_path;
}

struct Relay {
  unsigned long Start(const std::wstring& directory, std::string_view id, bool seat);
  LinuxControllerStatus Poll(bool wanted, MotorPulse sample = {}) noexcept;
  void Publish(HapticFrame frame) noexcept;
  void Stop() noexcept;
  SRWLOCK io_lock = SRWLOCK_INIT;
  SRWLOCK state_lock = SRWLOCK_INIT;
  SOCKET channel = INVALID_SOCKET;
  macbridge::Token token{};
  HapticFrame latest{};
  routing::PulseWindow pulses;
  std::uint64_t latest_at = 0;
  bool latest_known = false;
  std::atomic<bool> pending_stop{false};
  std::uint64_t last_poll = 0, last_poll_state = 0, sequence = 0;
  std::uint32_t device_epoch = 0;
  unsigned motors = 0, motors_state = 0, output_error = 0, output_error_state = 0;
  bool active = false, direct_hid = false, ever_polled = false;
  bool peer_bound = false;
  std::string seat_tuning, pad_id;
  std::uint64_t revision = 1;
  unsigned short peer_port = 0;

  void StopLocked() noexcept {
    if (channel != INVALID_SOCKET) {
      closesocket(channel);
      channel = INVALID_SOCKET;
      WSACleanup();
    }
    token = {};
    last_poll = sequence = 0;
    device_epoch = 0;
    motors = output_error = 0;
    direct_hid = false;
    ever_polled = false;
    peer_bound = false;
    seat_tuning.clear();
    revision = 1;
    peer_port = 0;
    AcquireSRWLockExclusive(&state_lock);
    active = false;
    pulses = {};
    latest = {};
    pending_stop.store(false, std::memory_order_relaxed);
    latest_at = 0;
    latest_known = false;
    last_poll_state = 0;
    motors_state = 0;
    output_error_state = 0;
    ReleaseSRWLockExclusive(&state_lock);
  }

};
Relay controller;
std::deque<Relay> cushions;
struct LinuxRoute {
  Relay output;
  LinuxControllerStatus status{};
  std::uint64_t retry = 0;
  unsigned attempts = 0;
  bool running = false;
  ComfortLimiter limiter;
  std::uint64_t last_mix = 0;
  HapticFrame levels{};
};
LinuxRoute routes[FeedbackRoutes::capacity];

unsigned long Relay::Start(const std::wstring& directory, std::string_view id, bool seat) {
  AcquireSRWLockExclusive(&io_lock);
  struct Guard {
    SRWLOCK& lock;
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
  } guard{io_lock};
  StopLocked();
  pad_id = seat ? std::string{} : std::string(id);
  const auto native = UnixPath(directory + L"\\ed-vr-haptics\\ed-vr-haptics");
  if (native.empty()) return ERROR_NOT_SUPPORTED;
  if (native.find(L'"') != std::wstring::npos) return ERROR_INVALID_NAME;
  const auto binary = L"\\\\?\\unix" + native;
  if (BCryptGenRandom(nullptr, token.data(), static_cast<ULONG>(token.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
      token == macbridge::Token{}) return ERROR_GEN_FAILURE;
  constexpr wchar_t hex[] = L"0123456789abcdef";
  std::wstring key;
  for (unsigned b : token) { key += hex[b >> 4]; key += hex[b & 15]; }

  WSADATA ws{};
  if (const int result = WSAStartup(MAKEWORD(2, 2), &ws)) return static_cast<DWORD>(result);
  channel = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (channel != INVALID_SOCKET) {
    BOOL exclusive = TRUE;
    setsockopt(channel, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
  }
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int size = sizeof(address);
  u_long nonblocking = 1;
  if (channel == INVALID_SOCKET || bind(channel, reinterpret_cast<sockaddr*>(&address), size) ||
      getsockname(channel, reinterpret_cast<sockaddr*>(&address), &size) ||
      ioctlsocket(channel, FIONBIO, &nonblocking)) {
    const auto failure = WSAGetLastError();
    if (channel == INVALID_SOCKET) WSACleanup();
    else StopLocked();
    return failure;
  }

  try {
    auto command = L"\"" + binary + L"\" " + (seat ? L"--seat-output " : L"--controller-output ") +
                   std::wstring(id.begin(), id.end()) + L" " + std::to_wstring(ntohs(address.sin_port)) + L" " + key;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, directory.c_str(), &startup, &process)) {
      if (process.hThread) CloseHandle(process.hThread);
      if (process.hProcess) CloseHandle(process.hProcess);
      last_poll = GetTickCount64();
      AcquireSRWLockExclusive(&state_lock);
      last_poll_state = last_poll;
      ReleaseSRWLockExclusive(&state_lock);
      return ERROR_SUCCESS;
    }
    const auto failure = GetLastError();
    StopLocked();
    return failure;
  } catch (...) {
    StopLocked();
    throw;
  }
}

LinuxControllerStatus Relay::Poll(bool wanted, MotorPulse sample) noexcept {
  AcquireSRWLockExclusive(&io_lock);
  struct Guard {
    SRWLOCK& lock;
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
  } guard{io_lock};
  if (channel == INVALID_SOCKET) return {};
  AcquireSRWLockExclusive(&state_lock);
  active = wanted && (pad_id.empty() || !routing::Muted());
  if (!active) {
    pulses = {};
    latest = {};
    latest_known = false;
  }
  ReleaseSRWLockExclusive(&state_lock);

  const auto now = GetTickCount64();
  for (unsigned i = 0; i < 16; ++i) {
    std::array<unsigned char, macbridge::kPacketSize + 1> bytes{};
    sockaddr_in peer{};
    int size = sizeof(peer);
    const auto count = recvfrom(channel, reinterpret_cast<char*>(bytes.data()), static_cast<int>(bytes.size()), 0,
                                reinterpret_cast<sockaddr*>(&peer), &size);
    if (count == SOCKET_ERROR) break;
    macbridge::Message poll{};
    if (size != static_cast<int>(sizeof(peer)) || peer.sin_family != AF_INET ||
        peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
        (peer_bound && peer.sin_port != peer_port) ||
        !macbridge::Decode(bytes.data(), static_cast<std::size_t>(count), poll) ||
        poll.kind != macbridge::Kind::Poll || poll.token != token || poll.sequence <= sequence) continue;
    if (!peer_bound) {
      peer_port = peer.sin_port;
      peer_bound = true;
    }
    ever_polled = true;
    sequence = poll.sequence;
    const bool reset_frame = now - last_poll >= macbridge::kClientLeaseMs || poll.device_epoch != device_epoch ||
                             !poll.active || poll.error != 0;
    last_poll = now;
    device_epoch = poll.device_epoch;
    output_error = poll.error;
    motors = poll.active && poll.controllers == 1 ? poll.motors : 0;
    direct_hid = poll.generation == kLinuxDirectHid;

    HapticFrame frame{};
    bool frame_fresh = false;
    AcquireSRWLockExclusive(&state_lock);
    const auto frame_now = GetTickCount64();
    if (reset_frame || pending_stop.exchange(false, std::memory_order_acq_rel)) {
      pulses = {};
      latest = {};
      latest_known = false;
    }
    if (latest_known && frame_now >= latest_at && frame_now - latest_at < macbridge::kSourceLeaseMs) {
      frame = pad_id.empty() ? latest : pulses.Take(latest,frame_now);
      frame_fresh = true;
    } else {
      pulses = {};
      latest = {};
      latest_known = false;
    }
    last_poll_state = last_poll;
    motors_state = motors;
    output_error_state = output_error;
    ReleaseSRWLockExclusive(&state_lock);

    macbridge::Message reply{};
    reply.kind = macbridge::Kind::Frame;
    reply.token = token;
    reply.sequence = sequence;
    reply.generation = revision;
    reply.active = motors && wanted && frame_fresh;
    if (reply.active) reply.frame = frame;
    if (motors && routing::Pulsing(pad_id)) {
      reply.active = true;
      reply.frame = routing::pulse.Pad(motors);
    }
    if (sample.level && motors) reply.active = true;
    const auto packet = macbridge::Encode(reply);
    // Repeat a changed seat profile until the helper acknowledges its revision.
    std::array<char,macbridge::kPacketSize+kSeatTuningBytes> update;
    const char* data=reinterpret_cast<const char*>(packet.data());
    int length=static_cast<int>(packet.size());
    if (!seat_tuning.empty() && poll.generation!=revision) {
      std::memcpy(update.data(),data,length);
      std::memcpy(update.data()+length,seat_tuning.data(),seat_tuning.size());
      data=update.data();
      length+=static_cast<int>(seat_tuning.size());
    } else if (sample.level && motors) {
      std::memcpy(update.data(),data,length);
      std::memcpy(update.data()+length,&sample,sizeof(sample));
      data=update.data();
      length+=sizeof(sample);
    }
    sendto(channel, data, length, 0,
           reinterpret_cast<const sockaddr*>(&peer), size);
  }
  if (now - last_poll >= macbridge::kClientLeaseMs) {
    AcquireSRWLockExclusive(&state_lock);
    motors_state = 0;
    ReleaseSRWLockExclusive(&state_lock);
    return {0, 0, now - last_poll >= 12000, false, ever_polled};
  }
  return {output_error ? 0u : motors, output_error, false, direct_hid, ever_polled};
}

void Relay::Publish(HapticFrame frame) noexcept {
  if (!TryAcquireSRWLockExclusive(&state_lock)) {
    if (!HapticNonzero(frame)) pending_stop.store(true, std::memory_order_release);
    return;
  }
  const auto now = GetTickCount64();
  if (pending_stop.exchange(false)) pulses={};
  if ((active || pad_id.empty()) && motors_state && !output_error_state && now - last_poll_state < macbridge::kClientLeaseMs) {
    if (!pad_id.empty()) pulses.Record(frame,now);
    latest = frame;
    latest_at = now;
    latest_known = true;
  }
  ReleaseSRWLockExclusive(&state_lock);
}

void Relay::Stop() noexcept {
  AcquireSRWLockExclusive(&io_lock);
  StopLocked();
  ReleaseSRWLockExclusive(&io_lock);
}
}

unsigned long StartLinuxControllerOutput(const std::wstring& directory, std::string_view id) {
  return controller.Start(directory,id,false);
}
LinuxControllerStatus PollLinuxControllerOutput(bool wanted) noexcept { return controller.Poll(wanted); }
void PublishLinuxControllerOutput(HapticFrame frame) noexcept { controller.Publish(frame); }
void StopLinuxControllerOutput() noexcept { controller.Stop(); }

bool PollLinuxRoutes(const std::wstring& directory, bool active, const HapticsConfig& config) {
  const auto now = GetTickCount64();
  bool connected = false;
  for (unsigned i=0; i<routing::plan.count; ++i) {
    const std::string_view id(routing::plan.rows[i].id);
    if (!IsLinuxControllerId(id)) continue;
    auto& route = routes[i];
    if (!route.running && now >= route.retry && route.attempts < 3) {
      ++route.attempts;
      route.status.error = route.output.Start(directory,id,false);
      route.running = !route.status.error;
      route.retry = now + 10000;
    }
    if (!route.running) continue;
    // Poll replies immediately, so stage this tick's mix before answering the companion.
    if (const auto* stick = FlightStickForId(id)) {
      const auto& profile = config.sticks[stick - kFlightStickModels];
      const auto& base_source=routing::motor_frames[i][0];
      const auto& grip_source=routing::motor_frames[i][stick->single() ? 0 : 1];
      if (active && route.status.motors && profile.enabled) {
        const auto elapsed = static_cast<float>(now - route.last_mix);
        const auto translated = TranslateStickFrame(*stick, profile, base_source, grip_source, route.levels, elapsed);
        route.limiter.SetConfig(config.comfort);
        route.levels = config.comfort.apply_to_native ? route.limiter.Apply({}, translated, now) : translated;
        route.last_mix = now;
      } else {
        route.levels = {};
        route.last_mix = 0;
        route.limiter = {};
      }
      const auto& motors = routing::route_levels[i];
      const int mode = routing::context;
      const float base = route.levels.low * motors.gain(mode, 0);
      float grip = route.levels.high * motors.gain(mode, stick->single() ? 0 : 1);
      if (stick->dragonRise() && grip > 0 && grip < 16.f/255 && profile.grip.maximum >= 16.f/255 &&
          (!config.comfort.enabled || config.comfort.peak_ceiling >= 16.f/255)) grip = 16.f/255;
      route.output.Publish(stick->single() ? HapticFrame{grip} : HapticFrame{base, grip});
      if (routing::trace.enabled && (base > 0 || grip > 0)) {
        const auto byte = [](float v) { return static_cast<unsigned>(v > 0 ? std::max(1.f, v*255) : 0); };
        routing::trace.sticks[stick-kFlightStickModels] = {HapticMaximum(base_source,grip_source),byte(base),byte(grip),false};
      }
    } else if (route.status.motors)
      route.output.Publish(routing::RoutePad(i,route.status.motors));
    route.status = route.output.Poll(active);
    if (route.status.timed_out) {
      route.output.Stop();
      route.running = false;
      continue;
    }
    if (route.status.polled) route.attempts = 0;
    if (!route.status.motors) continue;
    connected = true;
  }
  return connected;
}

LinuxControllerStatus LinuxRouteStatus(unsigned index) noexcept { return routes[index].status; }

void StopLinuxRoutes() noexcept {
  for (auto& route : routes) {
    if (route.running) route.output.Stop();
    route.running = false;
    route.status = {};
    route.retry = route.attempts = 0;
  }
}

bool StartLinuxSeat(unsigned index, const std::wstring& directory, std::string profile) {
  if (profile.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-, ") != profile.npos) return false;
  for (auto& c : profile) if (c == ' ') c = '_';
  if (index>=cushions.size()) cushions.resize(index+1);
  return !cushions[index].Start(directory,profile,true);
}
void TuneLinuxSeat(unsigned index, std::string profile) {
  if (index>=cushions.size() || profile.size()>kSeatTuningBytes) return;
  auto& relay=cushions[index];
  relay.seat_tuning=std::move(profile);
  ++relay.revision;
}
LinuxControllerStatus PollLinuxSeat(unsigned index, bool wanted, MotorPulse sample) noexcept {
  if (index>=cushions.size()) return {};
  auto& relay=cushions[index];
  const auto sequence=relay.sequence;
  auto status=relay.Poll(wanted,sample);
  status.polled=sequence!=relay.sequence;
  return status;
}
void PublishLinuxSeat(unsigned index, HapticFrame frame) noexcept {
  if (index < cushions.size()) cushions[index].Publish(frame);
}
void StopLinuxSeat(unsigned index) noexcept {
  if (index < cushions.size()) cushions[index].Stop();
}
void StopLinuxSeat() noexcept {
  for (auto& output : cushions) output.Stop();
  cushions.clear();
}
}
