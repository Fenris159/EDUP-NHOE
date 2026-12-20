#pragma once
#include <cerrno>
#include <chrono>
#include <poll.h>
#include <unistd.h>

namespace edtrace {
inline bool WriteHidReport(int fd, const unsigned char* report, size_t size, bool stop) {
  using namespace std::chrono;
  const auto deadline = steady_clock::now() + milliseconds(stop ? 75 : 20);
  do {
    const auto sent = write(fd, report, size);
    if (sent >= 0) return static_cast<size_t>(sent) == size; // Never split a HID report.
    if (errno == EINTR) continue;
    if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
    const auto remaining = duration_cast<milliseconds>(deadline - steady_clock::now()).count();
    if (remaining <= 0) break;
    pollfd pending{fd, POLLOUT, 0};
    const auto ready = poll(&pending, 1, static_cast<int>(remaining));
    if (ready < 0 && errno == EINTR) continue;
    if (ready <= 0 || (pending.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
  } while (steady_clock::now() < deadline);
  return false;
}
}
