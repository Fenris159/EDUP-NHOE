#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>

#include "edtrace/linux_controller_output.hpp"
#include "edtrace/mac_haptics.hpp"

namespace edtrace {
namespace {
SOCKET channel = INVALID_SOCKET;
macbridge::Token token{};
HapticFrame latest{};
std::uint64_t last_poll = 0, sequence = 0;
std::uint32_t device_epoch = 0;
unsigned motors = 0, output_error = 0;
bool active = false, direct_hid = false;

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
}

unsigned long StartLinuxControllerOutput(const std::wstring& directory, std::string_view id) {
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
    else StopLinuxControllerOutput();
    return failure;
  }

  try {
    auto command = L"\"" + binary + L"\" --controller-output " + std::wstring(id.begin(), id.end()) +
                   L" " + std::to_wstring(ntohs(address.sin_port)) + L" " + key;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, directory.c_str(), &startup, &process)) {
      if (process.hThread) CloseHandle(process.hThread);
      if (process.hProcess) CloseHandle(process.hProcess);
      last_poll = GetTickCount64();
      return ERROR_SUCCESS;
    }
    const auto failure = GetLastError();
    StopLinuxControllerOutput();
    return failure;
  } catch (...) {
    StopLinuxControllerOutput();
    throw;
  }
}

LinuxControllerStatus PollLinuxControllerOutput(bool wanted) noexcept {
  if (channel == INVALID_SOCKET) return {};
  active = wanted;
  if (!active) latest = {};
  const auto now = GetTickCount64();
  for (unsigned i = 0; i < 16; ++i) {
    macbridge::Packet bytes{};
    sockaddr_in peer{};
    int size = sizeof(peer);
    const auto count = recvfrom(channel, reinterpret_cast<char*>(bytes.data()), bytes.size(), 0,
                                reinterpret_cast<sockaddr*>(&peer), &size);
    if (count == SOCKET_ERROR) break;
    macbridge::Message poll{};
    if (peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
        !macbridge::Decode(bytes.data(), static_cast<std::size_t>(count), poll) ||
        poll.kind != macbridge::Kind::Poll || poll.token != token || poll.sequence <= sequence) continue;
    sequence = poll.sequence;
    if (now - last_poll >= macbridge::kClientLeaseMs || poll.device_epoch != device_epoch ||
        !poll.active || poll.error) latest = {};
    last_poll = now;
    device_epoch = poll.device_epoch;
    output_error = poll.error;
    motors = poll.active && poll.controllers == 1 ? poll.motors : 0;
    direct_hid = poll.generation == kLinuxDirectHid;
    macbridge::Message reply{};
    reply.kind = macbridge::Kind::Frame;
    reply.token = token;
    reply.sequence = sequence;
    reply.generation = 1;
    reply.active = motors && active;
    if (reply.active) reply.frame = latest;
    const auto packet = macbridge::Encode(reply);
    sendto(channel, reinterpret_cast<const char*>(packet.data()), packet.size(), 0,
           reinterpret_cast<const sockaddr*>(&peer), size);
  }
  if (now - last_poll >= macbridge::kClientLeaseMs)
    return {0, 0, now - last_poll >= 12000, false};
  return {output_error ? 0u : motors, output_error, false, direct_hid};
}

void PublishLinuxControllerOutput(HapticFrame frame) noexcept {
  if (!active || !motors || output_error || GetTickCount64() - last_poll >= macbridge::kClientLeaseMs) return;
  latest = frame;
}

void StopLinuxControllerOutput() noexcept {
  if (channel == INVALID_SOCKET) return;
  closesocket(channel);
  channel = INVALID_SOCKET;
  WSACleanup();
  active = false;
  latest = {};
  last_poll = sequence = 0;
  device_epoch = 0;
  motors = output_error = 0;
  direct_hid = false;
}
}
