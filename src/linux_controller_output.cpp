#include "edtrace/linux_controller_output.hpp"
#include "edtrace/controller_choice.hpp"
#include "edtrace/mac_haptics.hpp"
#include "edtrace/sdl_controller.hpp"
#include "edtrace/linux_ursa.hpp"
#include "edtrace/seat.hpp"
#include "edtrace/steam_controller.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <unistd.h>
#include <charconv>
#include <chrono>
#include <thread>
#include <type_traits>

namespace edtrace {
namespace {
using Clock = std::chrono::steady_clock;

std::uint64_t Milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

bool ParseToken(std::string_view text, macbridge::Token& token) {
  if (text.size() != token.size() * 2) return false;
  for (std::size_t i = 0; i < token.size(); ++i) {
    const char* start = text.data() + 2 * i;
    const auto converted = std::from_chars(start, start + 2, token[i], 16);
    if (converted.ec != std::errc{} || converted.ptr != start + 2) return false;
  }
  return token != macbridge::Token{};
}
volatile std::sig_atomic_t stopping = 0;

template<class Device>
int Serve(int fd, std::string selection, const macbridge::Token& token, Device& output, bool backend, unsigned retry) {
  macbridge::Receiver receiver;
  constexpr bool seat_output=std::is_same_v<Device,seat::Output>;
  std::uint64_t last_frame = Milliseconds(), sequence = 0, next_scan = 0;
  std::uint32_t last_epoch = 0;
  unsigned motors = 0;
  bool output_failed = false, frame_active = false;
  // Shaker audio plays continuously, so it needs refills between game frames.
  constexpr int refill_ms = 4;
  const auto refill = [&] {
    if constexpr (seat_output) {
      if (output.Refill()) return;
      output_failed = true;
      frame_active = false;
      motors = output.MotorMask();
    }
  };
  // A slow game worker should stop the motors, but keep device discovery and
  // polling alive. The Windows owner restarts a companion that stops polling.
  while (!stopping && Milliseconds() - last_frame < 10000) {
    const auto now = Milliseconds();
    if (now >= next_scan || output.DeviceEpoch() != last_epoch) {
      output.Select(selection);
      const auto epoch = output.DeviceEpoch();
      motors = output.MotorMask();
      if (epoch != last_epoch || !motors) output_failed = false;
      last_epoch = epoch;
      next_scan = now + (motors ? 250 : retry);
    }
    macbridge::Message request{};
    request.token = token;
    request.sequence = ++sequence;
    request.active = motors != 0;
    request.controllers = motors ? 1 : 0;
    request.motors = motors;
    request.error = !backend && !motors ? 2u : output_failed && motors ? 1u : 0u;
    if constexpr (std::is_same_v<Device,SteamControllerOutput>) {
      request.error = output.Error();
    }
    request.device_epoch = output.DeviceEpoch();
    request.generation = output.DirectHid() ? kLinuxDirectHid : 0;
    if constexpr (seat_output) request.generation=receiver.Generation();
    const auto encoded = macbridge::Encode(request);
    receiver.Begin(sequence, now);
    if (send(fd, encoded.data(), encoded.size(), 0) < 0 && errno == ECONNREFUSED) break;
    bool accepted = false;
    auto deadline = now + macbridge::kPollDeadlineMs;
    if (frame_active && last_frame + 120 > now && last_frame + 120 < deadline) deadline = last_frame + 120;
    for (;;) {
      const auto wait_started = Milliseconds();
      if (stopping || wait_started >= deadline) break;
      pollfd pending{fd, POLLIN, 0};
      const auto remaining = static_cast<int>(deadline - wait_started);
      const auto ready = poll(&pending, 1, seat_output ? std::min(remaining, refill_ms) : remaining);
      if (ready < 0 && errno == EINTR) continue;
      if (ready < 0) break;
      if (!ready) {
        refill();
        continue;
      }
      std::array<unsigned char, macbridge::kPacketSize + (seat_output ? kSeatTuningBytes : 0) + 1> packet;
      const auto received = recv(fd, packet.data(), packet.size(), MSG_DONTWAIT);
      if (received < 0 && errno == ECONNREFUSED) return 0;
      if (received < 0 && errno != EAGAIN && errno != EINTR) return 1;
      macbridge::Message message{};
      if (received < static_cast<ssize_t>(macbridge::kPacketSize) || static_cast<size_t>(received)>=packet.size() ||
          !macbridge::Decode(packet.data(),macbridge::kPacketSize,message)) continue;
      MotorPulse sample{};
      if constexpr (seat_output) {
        if (received==static_cast<ssize_t>(macbridge::kPacketSize+sizeof(sample))) {
          std::memcpy(&sample,packet.data()+macbridge::kPacketSize,sizeof(sample));
          if (!sample.Valid() || !message.active || (receiver.Generation() && message.generation!=receiver.Generation()) ||
              !receiver.Accept(message,token,Milliseconds())) continue;
        } else if (received>static_cast<ssize_t>(macbridge::kPacketSize)) {
          if (message.kind!=macbridge::Kind::Frame || message.generation<=receiver.Generation() ||
              !macbridge::Matches(message,token,sequence,Milliseconds()-now)) continue;
          std::string encoded(reinterpret_cast<const char*>(packet.data()+macbridge::kPacketSize),
                              received-macbridge::kPacketSize);
          const auto next=seat::Profile::Parse(encoded);
          if (!next.SameRouting(seat::Profile::Parse(selection)) ||
              !receiver.Accept(message,token,Milliseconds())) continue;
          output.Tune(next);
          selection=std::move(encoded);
        } else if (!receiver.Accept(message,token,Milliseconds())) continue;
      } else if (!receiver.Accept(message,token,Milliseconds())) continue;
      accepted = true;
      last_frame = Milliseconds();
      if (message.kind == macbridge::Kind::Stop) return 0;
      if (motors) {
        const bool was_hid = output.DirectHid();
        if constexpr (seat_output) output_failed = !output.Apply(message.frame, message.active ? 120u : 0u,sample);
        else output_failed = !output.Apply(message.frame, message.active ? 120u : 0u);
        frame_active = message.active && !output_failed;
        motors = output.MotorMask();
        if (was_hid && !output.DirectHid()) {
          output_failed = false;
          next_scan = 0;
        }
      }
      break;
    }
    if (!accepted && Milliseconds() - last_frame >= 120) {
      const bool was_hid = output.DirectHid();
      output.Apply({}, 0);
      frame_active = false;
      motors = output.MotorMask();
      if (was_hid && !output.DirectHid()) next_scan = 0;
    }
    for (int rest = 12; rest > 0; rest -= refill_ms) {
      refill();
      std::this_thread::sleep_for(std::chrono::milliseconds(refill_ms));
    }
  }
  return 0;
}
}

int RunLinuxControllerOutput(const char* id, const char* port_text, const char* token_text, bool is_seat) {
  unsigned port = 0;
  const auto* end = port_text + std::strlen(port_text);
  const auto converted = std::from_chars(port_text, end, port);
  macbridge::Token token{};
  std::string selection(id);
  if (is_seat) {
    std::replace(selection.begin(),selection.end(),selection.find('_')==selection.npos ? ',' : '_',' ');
    if (!seat::Profile::Parse(selection).Linux()) return 2;
  } else if (!IsLinuxControllerId(selection)) return 2;
  if (
      converted.ec != std::errc{} || converted.ptr != end || !port || port > 65535 || !ParseToken(token_text, token)) return 2;
  // Leave through Serve so each output stops its motors.
  for (const int signal : {SIGTERM, SIGINT, SIGHUP}) std::signal(signal, [](int) { stopping = 1; });
  const int socket_fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (socket_fd < 0) return 1;
  struct Socket {
    int fd;
    ~Socket() { close(fd); }
  } channel{socket_fd};
  sockaddr_in server{};
  server.sin_family = AF_INET;
  server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  server.sin_port = htons(static_cast<std::uint16_t>(port));
  if (connect(channel.fd, reinterpret_cast<const sockaddr*>(&server), sizeof(server))) return 1;

  if (is_seat) {
    seat::Output seat_output;
    return Serve(channel.fd, selection, token, seat_output, true, 2000);
  }
  if (SteamMotorMask(selection)) {
    SteamControllerOutput pad;
    return Serve(channel.fd,selection,token,pad,true,100);
  }
  if (FlightStickForId(selection)) {
    LinuxUrsaOutput stick;
    return Serve(channel.fd, selection, token, stick, true, 500);
  }
  const bool backend = StartSdlControllerBackend();
  struct Quit {
    bool started;
    ~Quit() { if (started) StopSdlControllerBackend(); }
  } quit{backend};
  SdlOutput output;
  return Serve(channel.fd, selection, token, output, backend, 250);
}
}
