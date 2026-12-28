#include "edtrace/gameinput_compat_policy.hpp"
#include "edtrace/xbox_rumble_queue.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
void Check(bool ok, const char* message) {
  if (ok) return;
  std::fprintf(stderr, "FAIL %s\n", message);
  std::exit(1);
}

edtrace::CompatDeviceSnapshot MakeDevice(std::uint32_t vendor, std::uint32_t product,
                                         std::uint32_t slot, std::uint32_t motors = 3u,
                                         bool connected = true, bool gamepad = true) {
  return {connected, gamepad, slot < 4u, slot, vendor, product, motors};
}
}  // namespace

int main() {
  using edtrace::CompatDeviceSnapshot;
  using edtrace::IsCompetingPhysicalGamepadUevent;
  using edtrace::SelectXboxCompatDevice;
  constexpr auto kNone = static_cast<std::size_t>(-1);
  constexpr std::uint32_t kEliteV = edtrace::kEliteSeries2Vendor;
  constexpr std::uint32_t kEliteP = edtrace::kEliteSeries2Product;
  constexpr std::uint32_t kSteamV = edtrace::kSteamVirtualVendor;
  constexpr std::uint32_t kSteamP = edtrace::kSteamVirtualProduct;

  {
    edtrace::XboxRumbleQueue queue;
    constexpr edtrace::XboxRumbleReport first{3,15,10,0,0,0,20,0,0};
    constexpr edtrace::XboxRumbleReport second{3,15,0,70,0,0,20,0,0};
    edtrace::XboxRumbleReport report{};
    std::uint32_t wait = 250;
    queue.Push(first);
    Check(queue.Take(100, report, wait) && report == first, "a new pulse can start immediately");
    queue.Push(edtrace::kXboxRumbleStop);
    queue.Push(second);
    queue.Push(edtrace::kXboxRumbleStop);
    Check(queue.Take(110, report, wait) && report == second, "a pulse that ended before its turn is still sent");
    Check(wait == 0, "the stop behind a held pulse is reported as waiting");
    Check(!queue.Take(111, report, wait) && wait > 0, "the stop waits for the pulse to be felt");
    Check(queue.Take(111 + wait, report, wait) && report == edtrace::kXboxRumbleStop, "the held pulse ends");
    Check(!queue.Take(400, report, wait), "nothing is left to replay after the stop");

    queue.Push(first);
    Check(queue.Take(500, report, wait) && report == first, "a held level starts immediately");
    unsigned repeats = 0;
    for (std::uint64_t now = 510; now <= 700; now += 10) {
      queue.Push(first);
      repeats += queue.Take(now, report, wait);
    }
    Check(repeats == 4, "a held level is refreshed every 50 ms instead of on every frame");
    queue.Push(first);
    queue.Push(edtrace::kXboxRumbleStop);
    Check(queue.Take(710, report, wait) && report == edtrace::kXboxRumbleStop, "a held level still stops immediately");
    queue.Push(edtrace::kXboxRumbleStop);
    Check(!queue.Take(900, report, wait), "a delivered stop is not repeated");
    queue.Clear();
    queue.Push(edtrace::kXboxRumbleStop);
    Check(queue.Take(901, report, wait) && report == edtrace::kXboxRumbleStop, "a stop is sent again when delivery is unknown");

    queue.Push(first);
    Check(queue.Take(1000, report, wait) && report == first, "a pulse starts before focus is lost");
    queue.Push(second);
    queue.Flush();
    queue.Push(edtrace::kXboxRumbleStop);
    Check(queue.Take(1010, report, wait) && report == edtrace::kXboxRumbleStop, "losing focus drops an unsent pulse");
    queue.Flush();
    queue.Push(edtrace::kXboxRumbleStop);
    Check(!queue.Take(1200, report, wait), "a stop is not repeated on every unfocused frame");
  }

  // The kernel's Nintendo driver sends one update per 60 to 75 ms over Bluetooth and queues the rest.
  {
    edtrace::XboxRumbleQueue queue{75};
    edtrace::XboxRumbleReport report{};
    std::uint32_t wait = 0;
    std::uint64_t link_free = 0, worst = 0;
    for (std::uint64_t now = 0; now < 15000; now += 20) {
      queue.Push({3,15,0,0,static_cast<unsigned char>(30 + now / 20 * 7 % 23),20,20,0,0});
      if (!queue.Take(now, report, wait)) continue;
      link_free = std::max(link_free, now) + 75;
      worst = std::max(worst, link_free - now);
    }
    Check(worst <= 2 * 75, "a slower link stays within two updates of the game");
    queue.Clear();
    queue.Push({3,15,0,0,30,20,20,0,0});
    Check(queue.Take(20000, report, wait), "the first level after a reconnect is immediate");
    queue.Push({3,15,0,0,33,20,20,0,0});
    Check(!queue.Take(20040, report, wait) && wait == 35, "a reconnect keeps the slower link's spacing");
  }

  // An Elite Series 2 acknowledges a report about every 27 ms over Bluetooth.
  // Reports sent faster wait in the host's queue and play after the game stops.
  for (const unsigned frame_ms : {4u, 16u, 20u}) {
    for (const bool gunfire : {false, true}) {
      constexpr unsigned kLinkMs = 27, kStop = 15000;
      edtrace::XboxRumbleQueue queue;
      edtrace::XboxRumbleReport report{};
      std::uint32_t wait = 0;
      std::uint64_t link_free = 0, worst = 0, silent = 0;
      unsigned pulses = 0, felt = 0;
      bool on = false;
      for (std::uint64_t now = 0; now < kStop + 1000; now += frame_ms) {
        edtrace::XboxRumbleReport next = edtrace::kXboxRumbleStop;
        if (now < kStop) {
          // Engine rumble changes on every frame. Gunfire adds a 20 ms trigger pulse every 100 ms.
          next = {3,15,0,0,static_cast<unsigned char>(30 + now / frame_ms * 7 % 23),20,20,0,0};
          if (gunfire && now % 100 < 20) next[3] = 60;
        }
        pulses += next[3] && !on;
        on = next[3] != 0;
        queue.Push(next);
        const bool was_on = report[3] != 0;
        if (!queue.Take(now, report, wait)) continue;
        felt += report[3] && !was_on;
        link_free = std::max(link_free, now) + kLinkMs;
        worst = std::max(worst, link_free - now);
        if (report == edtrace::kXboxRumbleStop) silent = link_free;
      }
      Check(worst <= 3 * kLinkMs, "the controller stays within three reports of the game");
      Check(silent > kStop && silent - kStop <= 100, "a long effect stops within 100 ms");
      if (gunfire) Check(felt == pulses, "every shot is felt during engine rumble");
    }
  }

  {
    const std::array<CompatDeviceSnapshot, 2> devices{{
        MakeDevice(0x045eu, 0x0b13u, 0), MakeDevice(0x054cu, 0x0ce6u, 1),
    }};
    const auto series = SelectXboxCompatDevice(devices.data(), devices.size(), false, false);
    Check(series.index == 0 && !series.virtual_pad,
          "the supported Xbox Series primary is eligible without adopting the secondary DualSense");
    auto swapped = devices;
    swapped[0].xinput_index = 1;
    swapped[1].xinput_index = 0;
    Check(SelectXboxCompatDevice(swapped.data(), swapped.size(), false, false).index == kNone,
          "a secondary Series pad cannot replace a different primary controller");
    swapped[1].native_motors = 15;
    swapped[0] = MakeDevice(kSteamV, kSteamP, 1);
    Check(SelectXboxCompatDevice(swapped.data(), swapped.size(), false, true).index == kNone,
          "a four-motor native primary wins over the HID compatibility path");
  }

  // 1. Physical Elite Series 2 alongside emulated Xbox 360 (both slot orders)
  {
    const std::array<CompatDeviceSnapshot, 2> d{{
        MakeDevice(kEliteV, kEliteP, 0),
        MakeDevice(0x045eu, 0x028eu, 1),  // Emulated Xbox 360
    }};
    const auto sel = SelectXboxCompatDevice(d.data(), d.size(), false, false);
    Check(sel.index == 0 && sel.matches == 1 && sel.connected_gamepads == 2 && !sel.virtual_pad,
          "physical Elite Series 2 on slot 0 is selected alongside emulated Xbox 360");
  }
  {
    const std::array<CompatDeviceSnapshot, 2> d{{
        MakeDevice(0x045eu, 0x028eu, 0),  // Emulated Xbox 360 grabbed slot 0
        MakeDevice(kEliteV, kEliteP, 1),  // Physical Elite Series 2 landed on slot 1
    }};
    const auto sel = SelectXboxCompatDevice(d.data(), d.size(), false, false);
    Check(sel.index == 1 && sel.matches == 1 && sel.connected_gamepads == 2 && !sel.virtual_pad,
          "physical Elite Series 2 on slot 1 is selected even when emulated Xbox 360 occupies slot 0");
  }

  // 2. Single Steam Input virtual alias (28de:11ff) alongside virtual uinput / emulated 360 devices
  {
    const std::array<CompatDeviceSnapshot, 3> d{{
        MakeDevice(0x1234u, 0x0001u, 0, 0),  // Virtual uinput pointer / auxiliary device
        MakeDevice(0x1234u, 0x0002u, 1, 0),  // Virtual uinput button device
        MakeDevice(kSteamV, kSteamP, 2, 3),  // Steam Input wrapped Elite Series 2
    }};
    const auto sel = SelectXboxCompatDevice(d.data(), d.size(), false, false);
    Check(sel.index == 2 && sel.matches == 1 && sel.connected_gamepads == 3 && sel.virtual_pad,
          "unique Steam Input alias binds cleanly alongside virtual uinput devices (3 gamepads)");
  }
  {
    const std::array<CompatDeviceSnapshot, 2> d{{
        MakeDevice(0x045eu, 0x028eu, 0, 3),  // Emulated Xbox 360 on slot 0
        MakeDevice(kSteamV, kSteamP, 1, 3),  // Unique Steam Input alias on slot 1
    }};
    const auto sel = SelectXboxCompatDevice(d.data(), d.size(), false, false);
    Check(sel.index == 1 && sel.matches == 1 && sel.connected_gamepads == 2 && sel.virtual_pad,
          "unique Steam Input alias on slot 1 binds even when emulated Xbox 360 occupies slot 0");
  }

  // 3. Multiple Steam Input aliases (28de:11ff): requires exclusive_physical_elite AND unique slot-0 alias
  {
    const std::array<CompatDeviceSnapshot, 2> d{{
        MakeDevice(kSteamV, kSteamP, 0, 3),
        MakeDevice(kSteamV, kSteamP, 1, 3),
    }};
    const auto blocked = SelectXboxCompatDevice(d.data(), d.size(), false, false);
    Check(blocked.index == kNone && blocked.matches == 2,
          "multiple Steam aliases are rejected when another competing physical gamepad may exist");
    const auto allowed = SelectXboxCompatDevice(d.data(), d.size(), false, true);
    Check(allowed.index == 0 && allowed.matches == 1 && allowed.virtual_pad,
          "multiple Steam aliases select unique slot 0 when sysfs confirms exclusive physical Elite Series 2");
  }

  // 4. Safety fences: two physical Elites, overflow, or only emulated Xbox 360 stay unselected
  {
    const std::array<CompatDeviceSnapshot, 2> two_elites{{
        MakeDevice(kEliteV, kEliteP, 0),
        MakeDevice(kEliteV, kEliteP, 1),
    }};
    const auto sel = SelectXboxCompatDevice(two_elites.data(), two_elites.size(), false, true);
    Check(sel.index == kNone && sel.matches == 2, "two physical Elite Series 2 controllers remain ambiguous");

    const std::array<CompatDeviceSnapshot, 1> one_elite{{MakeDevice(kEliteV, kEliteP, 0)}};
    const auto ovf = SelectXboxCompatDevice(one_elite.data(), one_elite.size(), true, true);
    Check(ovf.index == kNone && ovf.matches == 0, "device-table overflow blocks speculative selection");

    const std::array<CompatDeviceSnapshot, 1> only_360{{MakeDevice(0x045eu, 0x028eu, 0)}};
    const auto none = SelectXboxCompatDevice(only_360.data(), only_360.size(), false, false);
    Check(none.index == kNone && none.matches == 1, "an Xbox 360 ID alone never selects the HID route");
    const auto xpadneo = SelectXboxCompatDevice(only_360.data(), only_360.size(), false, true);
    Check(xpadneo.index == 0 && xpadneo.virtual_pad,
          "the Xbox 360 ID xpadneo reports is accepted once sysfs confirms the only physical pad is a supported Xbox");
    const std::array<CompatDeviceSnapshot, 2> two_360{{MakeDevice(0x045eu, 0x028eu, 0), MakeDevice(0x045eu, 0x028eu, 1)}};
    Check(SelectXboxCompatDevice(two_360.data(), two_360.size(), false, true).index == kNone,
          "an emulated Xbox 360 next to an xpadneo pad stays ambiguous");
    const std::array<CompatDeviceSnapshot, 1> second_360{{MakeDevice(0x045eu, 0x028eu, 1)}};
    Check(SelectXboxCompatDevice(second_360.data(), second_360.size(), false, true).index == kNone,
          "an Xbox 360 ID outside the primary slot is not selected");
  }

  // 5. Linux sysfs /sys/class/input/js*/device/uevent competing physical gamepad classifier
  auto uevent = [](const char* s) { return IsCompetingPhysicalGamepadUevent(s, std::strlen(s)); };

  // Generic virtual uinput & Steam Input devices (must NOT compete!)
  Check(!uevent("PRODUCT=3/1234/1/0\nNAME=\"Virtual Pointer\"\nEV=f\nABS=3\n"),
        "virtual pointer without PHYS/FF does not compete");
  Check(!uevent("PRODUCT=6/1234/2/1\nNAME=\"Virtual VR Button\"\nEV=3\nKEY=3000000000000 0 0 0 0\n"),
        "BUS_VIRTUAL uinput button device does not compete");
  Check(!uevent("PRODUCT=3/28de/11ff/1\nNAME=\"Microsoft X-Box 360 pad 0\"\nFF=10000 0\n"),
        "Steam Input virtual Xbox 360 pad does not compete");
  Check(!uevent("PRODUCT=3/45e/28e/110\nNAME=\"Virtual Xbox 360 Controller\"\nFF=10000 0\n"),
        "uinput emulated Xbox 360 without PHYS does not compete");
  // Physical Elite Series 2 itself (xpadneo BT or USB) must NOT compete with itself
  Check(!uevent("PRODUCT=5/45e/b22/517\nNAME=\"Xbox Wireless Controller\"\nPHYS=\"aa:bb:cc:dd:ee:ff\"\nFF=10000 0\n"),
        "physical xpadneo Elite Series 2 does not compete with itself");
  // Physical USB HOTAS stick without force-feedback must NOT compete
  Check(!uevent("PRODUCT=3/44f/b10a/500\nNAME=\"Thrustmaster T.16000M\"\nPHYS=\"usb-0000:00:14.0-2/input0\"\nABS=3003f\n"),
        "physical non-FF HOTAS joystick does not compete");
  // Competing real physical rumble gamepads (USB DualSense, wired Xbox 360) MUST be detected!
  Check(uevent("PRODUCT=3/54c/ce6/111\nNAME=\"Sony Interactive Entertainment DualSense\"\nPHYS=\"usb-0000:00:14.0-4/input0\"\nFF=10000 0\n"),
        "real physical USB DualSense is recognized as a competing physical gamepad");
  Check(uevent("PRODUCT=3/45e/28e/114\nNAME=\"Microsoft X-Box 360 pad\"\nPHYS=\"usb-0000:00:14.0-5/input0\"\nFF=10000 0\n"),
        "real physical USB Xbox 360 controller is recognized as a competing physical gamepad");

  constexpr char spoofed_series[] = "PRODUCT=5/45e/28e/1130\nUNIQ=\"AA:BB:CC:DD:EE:FF\"\nFF=10000 0\n";
  Check(!IsCompetingPhysicalGamepadUevent(spoofed_series, sizeof(spoofed_series) - 1, "aa:bb:cc:dd:ee:ff") &&
         IsCompetingPhysicalGamepadUevent(spoofed_series, sizeof(spoofed_series) - 1, "aa:bb:cc:dd:ee:fe"),
        "Steam alias exclusivity ignores only the exact physical Xbox address, even with a spoofed product ID");

  using edtrace::XpadneoXboxUevent;
  Check(XpadneoXboxUevent("DRIVER=xpadneo\nHID_ID=0005:0000045E:0000028E\nHID_NAME=Xbox Wireless Controller\n") == 0x028eu &&
        XpadneoXboxUevent("HID_ID=0005:0000045E:00000B22\nDRIVER=xpadneo") == 0x0b22u,
        "xpadneo pads are found by their reported or original product, in any field order");
  Check(!XpadneoXboxUevent("DRIVER=hid-generic\nHID_ID=0005:0000045E:00000B22\n") &&
        !XpadneoXboxUevent("DRIVER=xpadneo\nHID_ID=0003:0000045E:00000B22\n") &&
        !XpadneoXboxUevent("DRIVER=xpadneo\nHID_ID=0005:0000054C:00000B22\n") &&
        !XpadneoXboxUevent("DRIVER=xpadneo\nHID_ID=0005:0000045E:00000B2G\n") && !XpadneoXboxUevent(""),
        "other drivers, vendors, USB and malformed IDs are ignored");
  for (const auto& descriptor : edtrace::kXboxBluetoothDescriptors)
    Check(edtrace::XboxBluetoothDescriptorProduct(descriptor.size, descriptor.sha256) == descriptor.product,
          "each verified descriptor names one model without the reported product");
  Check(!edtrace::XboxBluetoothDescriptorProduct(464, {}) &&
        !edtrace::XboxBluetoothDescriptorProduct(465, edtrace::kXboxBluetoothDescriptors[0].sha256),
        "an unknown descriptor names no model");

  std::puts("PASS gameinput_compat_policy: Elite Series 2 disambiguation across slots, virtual/emulated 360 coexistence, Steam aliases, safety fences & sysfs uevent classifier");
  return 0;
}
