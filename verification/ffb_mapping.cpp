#include "edtrace/controller_choice.hpp"
#include "edtrace/ffb_mapping.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

namespace {
int g_failures = 0;

void Check(bool ok, const char* msg) {
  if (!ok) {
    std::fprintf(stderr, "FAIL %s\n", msg);
    ++g_failures;
  }
}

bool Near(float a, float b, float eps = 0.001f) {
  return std::fabs(a - b) <= eps;
}

void TestFfbSignalMapping() {
  const edtrace::ForceFeedbackConfig defaults{};
  Check(Near(defaults.strength, 0.30f), "default FFB strength is safe 30 percent");
  Check(Near(defaults.low_hz, 20.0f) && Near(defaults.high_hz, 52.0f), "default FFB frequencies are 20 Hz and 52 Hz");

  // Full low + high scales cleanly by 30% torque cap.
  const auto full = edtrace::MapHapticFrameToFfb({1.0f, 1.0f, 0.0f, 0.0f}, defaults);
  Check(full.active && Near(full.low_mag, 0.30f) && Near(full.high_mag, 0.30f) &&
            Near(full.combined_mag, 0.30f) && Near(full.combined_hz, 36.0f),
        "full rumble frame scales by 30 percent and blends combined frequency");

  // Pure low vs pure high combined frequency weighting.
  const auto low_only = edtrace::MapHapticFrameToFfb({0.8f, 0.0f, 0.0f, 0.0f}, defaults);
  Check(low_only.active && Near(low_only.low_mag, 0.24f) && low_only.high_mag == 0.0f &&
            Near(low_only.combined_mag, 0.24f) && Near(low_only.combined_hz, 20.0f),
        "low-only frame keeps low frequency");
  const auto high_only = edtrace::MapHapticFrameToFfb({0.0f, 0.5f, 0.0f, 0.0f}, defaults);
  Check(high_only.active && high_only.low_mag == 0.0f && Near(high_only.high_mag, 0.15f) &&
            Near(high_only.combined_mag, 0.15f) && Near(high_only.combined_hz, 52.0f),
        "high-only frame keeps high frequency");

  // Trigger-only frame folds via HapticTriggerFallback (0.5x) then scales by FFB strength.
  const auto trig_only = edtrace::MapHapticFrameToFfb({0.0f, 0.0f, 0.8f, 0.4f}, defaults);
  Check(trig_only.active && Near(trig_only.low_mag, 0.4f * 0.30f) && Near(trig_only.high_mag, 0.2f * 0.30f),
        "trigger-only cues fold into low/high FFB channels");

  // Noise floor and zero strength silence output.
  const auto tiny = edtrace::MapHapticFrameToFfb({0.01f, 0.01f, 0.0f, 0.0f}, defaults);
  Check(!tiny.active && tiny.low_mag == 0.0f && tiny.high_mag == 0.0f && tiny.combined_mag == 0.0f,
        "sub-threshold noise floor silences FFB");
  edtrace::ForceFeedbackConfig zero_cfg = defaults;
  zero_cfg.strength = 0.0f;
  const auto muted = edtrace::MapHapticFrameToFfb({1.0f, 1.0f, 1.0f, 1.0f}, zero_cfg);
  Check(!muted.active && muted.combined_mag == 0.0f, "Strength=0 silences FFB");

  // Frequency clamping and high >= low invariant + non-finite safety.
  edtrace::ForceFeedbackConfig wild{};
  wild.strength = 2.5f;  // clamps to 1.0
  wild.low_hz = 2.0f;    // clamps to 8.0
  wild.high_hz = 200.0f; // clamps to 100.0
  const auto clamped = edtrace::MapHapticFrameToFfb({1.0f, 0.5f, 0.0f, 0.0f}, wild);
  Check(Near(clamped.low_hz, 8.0f) && Near(clamped.high_hz, 100.0f) && Near(clamped.low_mag, 1.0f),
        "out-of-range strength and frequencies clamp safely");

  edtrace::ForceFeedbackConfig inverted{0.5f, 42.0f, 30.0f};
  const auto inv_sig = edtrace::MapHapticFrameToFfb({0.5f, 0.5f, 0.0f, 0.0f}, inverted);
  Check(Near(inv_sig.low_hz, 42.0f) && Near(inv_sig.high_hz, 42.0f),
        "high frequency never drops below low frequency");

  const float nan = std::numeric_limits<float>::quiet_NaN();
  edtrace::ForceFeedbackConfig nan_cfg{nan, nan, nan};
  const auto nan_sig = edtrace::MapHapticFrameToFfb({nan, 1.0f, 0.0f, 0.0f}, nan_cfg);
  Check(!nan_sig.active && Near(nan_sig.low_hz, 20.0f) && Near(nan_sig.high_hz, 52.0f),
        "NaN config and input never produce non-finite FFB");
}

void TestFfbAxisNormalization() {
  // Dual linear X+Y axes must normalize by 1/sqrt(2) so Euclidean torque <= requested magnitude.
  const auto xy = edtrace::MapFfbAxes(edtrace::kFfbAxisLinearX | edtrace::kFfbAxisLinearY, 0.30f);
  const float norm = std::hypot(xy.linear_x, xy.linear_y);
  Check(Near(xy.linear_x, 0.30f * 0.70710678f) && Near(xy.linear_y, 0.30f * 0.70710678f) &&
            Near(norm, 0.30f) && xy.angular_z == 0.0f,
        "2-axis X+Y normalizes Euclidean magnitude without torque doubling");

  // Single-axis racing wheel / stick priority.
  const auto x_only = edtrace::MapFfbAxes(edtrace::kFfbAxisLinearX, 0.40f);
  Check(Near(x_only.linear_x, 0.40f) && x_only.linear_y == 0.0f, "single LinearX axis gets full magnitude");

  const auto ang_z = edtrace::MapFfbAxes(edtrace::kFfbAxisAngularZ | edtrace::kFfbAxisNormal, 0.25f);
  Check(Near(ang_z.angular_z, 0.25f) && ang_z.normal == 0.0f, "AngularZ takes priority over Normal");

  const auto normal_only = edtrace::MapFfbAxes(edtrace::kFfbAxisNormal, 0.20f);
  Check(Near(normal_only.normal, 0.20f), "Normal axis fallback works when only Normal is advertised");

  const auto none = edtrace::MapFfbAxes(0u, 0.50f);
  Check(none.linear_x == 0.0f && none.linear_y == 0.0f && none.normal == 0.0f, "zero axis mask produces zero force");
}

void TestFfbLeaseAndDirectInputUnits() {
  Check(!edtrace::FfbSourceFresh(false, 1000, 1000), "unknown frame is never fresh");
  Check(edtrace::FfbSourceFresh(true, 1000, 1000), "same-tick frame is fresh");
  Check(edtrace::FfbSourceFresh(true, 1149, 1000), "frame at 149 ms stays fresh");
  Check(!edtrace::FfbSourceFresh(true, 1150, 1000), "frame at 150 ms expires cleanly");
  Check(!edtrace::FfbSourceFresh(true, 999, 1000), "clock regression never appears fresh");

  Check(edtrace::FfbDirectInputMagnitude(0.0f) == 0u, "DI magnitude 0");
  Check(edtrace::FfbDirectInputMagnitude(0.25f) == 2500u, "DI magnitude 25 percent");
  Check(edtrace::FfbDirectInputMagnitude(0.30f) == 3000u, "DI magnitude 30 percent");
  Check(edtrace::FfbDirectInputMagnitude(1.0f) == 10000u, "DI magnitude 100 percent");
  Check(edtrace::FfbDirectInputMagnitude(2.0f) == 10000u, "DI magnitude clamps at 10000");
  Check(edtrace::FfbDirectInputMagnitude(-0.5f) == 0u, "DI negative magnitude clamps to 0");
  Check(edtrace::FfbDirectInputMagnitude(std::numeric_limits<float>::quiet_NaN()) == 0u, "DI NaN magnitude clamps to 0");

  Check(edtrace::FfbDirectInputPeriodUs(20.0f) == 50000u, "20 Hz period is 50000 us");
  Check(edtrace::FfbDirectInputPeriodUs(52.0f) == 19231u, "52 Hz period is 19231 us");
  Check(edtrace::FfbDirectInputPeriodUs(100.0f) == 10000u, "100 Hz period is 10000 us");
  Check(edtrace::FfbDirectInputPeriodUs(8.0f) == 125000u, "8 Hz period is 125000 us");
  Check(edtrace::FfbDirectInputPeriodUs(1000.0f) == 10000u, "over-max frequency clamps to 100 Hz");
}

void TestControllerIdsAndHexRoundTrip() {
  Check(edtrace::IsControllerId("auto") && edtrace::IsControllerId("AUTO"), "auto IDs valid");
  Check(edtrace::IsGameInputRumbleId("win:0a1b") && !edtrace::IsFfbControllerId("win:0a1b"), "win ID is rumble only");
  Check(edtrace::IsGameInputFfbId("giffb:746172676574") && edtrace::IsFfbControllerId("GIFFB:746172676574"),
        "giffb IDs recognized case-insensitively");
  const std::string valid_diffb = "diffb:00112233445566778899aabbccddeeff";
  Check(edtrace::IsDirectInputFfbId(valid_diffb) && edtrace::IsFfbControllerId(valid_diffb),
        "32-hex diffb ID recognized");
  Check(!edtrace::IsControllerId("diffb:00112233"), "short diffb ID rejected");
  Check(!edtrace::IsControllerId("diffb:00112233445566778899aabbccddeeff00"), "long diffb ID rejected");
  Check(!edtrace::IsControllerId("giffb:abc"), "odd-length giffb ID rejected");
  Check(!edtrace::IsControllerId("giffb:zz"), "non-hex giffb ID rejected");
  Check(!edtrace::IsControllerId("ffb:0011"), "unknown prefix rejected");

  const std::array<unsigned char, 16> raw{0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                          0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
  const std::string encoded = edtrace::EncodeControllerId(
      edtrace::kDirectInputFfbPrefix, {reinterpret_cast<const char*>(raw.data()), raw.size()});
  Check(encoded == "diffb:0123456789abcdeffedcba9876543210", "16-byte diffb encoding exact");
  std::array<unsigned char, 16> decoded{};
  Check(edtrace::DecodeControllerHexBytes("DIFFB:0123456789ABCDEFFEDCBA9876543210",
                                          edtrace::kDirectInputFfbPrefix, decoded.data(), decoded.size()) &&
            decoded == raw,
        "16-byte diffb decoding case-insensitive round-trip");
  Check(!edtrace::DecodeControllerHexBytes("giffb:0123", edtrace::kDirectInputFfbPrefix, decoded.data(), 2),
        "mismatched prefix fails decode");

  // Windows PnP VID:PID extraction for saved-controller reconnect fallback.
  std::uint16_t vid = 0, pid = 0;
  const auto usb_xbox = edtrace::EncodeControllerId(
      edtrace::kWindowsControllerPrefix, "\\\\?\\usb#vid_045e&pid_0b12#0000001#{ec87f1e3}");
  Check(edtrace::ExtractControllerVidPid(usb_xbox, vid, pid) && vid == 0x045eu && pid == 0x0b12u,
        "extracts USB Xbox VID:PID from win: PnP path");

  const auto bt_xbox = edtrace::EncodeControllerId(
      edtrace::kWindowsControllerPrefix,
      "\\\\?\\hid#{00001124-0000-1000-8000-00805f9b34fb}_vid&0002045e_pid&0b13&col01#8&1234");
  Check(edtrace::ExtractControllerVidPid(bt_xbox, vid, pid) && vid == 0x045eu && pid == 0x0b13u,
        "extracts Bluetooth Classic 8-digit VID and 4-digit PID");

  const auto ble_xbox = edtrace::EncodeControllerId(
      edtrace::kWindowsControllerPrefix,
      "\\\\?\\hid#{00001812-0000-1000-8000-00805f9b34fb}_dev_vid&02045e_pid&0b13_rev&0509");
  Check(edtrace::ExtractControllerVidPid(ble_xbox, vid, pid) && vid == 0x045eu && pid == 0x0b13u,
        "extracts Bluetooth LE 6-digit VID and 4-digit PID");

  const auto ffb_stick = edtrace::EncodeControllerId(
      edtrace::kGameInputFfbPrefix, "\\\\?\\hid#vid_1209&pid_5050&mi_00#7&abcd");
  Check(edtrace::ExtractControllerVidPid(ffb_stick, vid, pid) && vid == 0x1209u && pid == 0x5050u,
        "extracts VID:PID from giffb: PnP path");

  Check(!edtrace::ExtractControllerVidPid("win:746172676574", vid, pid),
        "synthetic path without vid/pid returns false");
  Check(!edtrace::ExtractControllerVidPid(
            edtrace::EncodeControllerId(edtrace::kWindowsControllerPrefix, "myvid_045e&pid_0b12"), vid, pid),
        "non-delimited vid token is rejected");
  Check(!edtrace::ExtractControllerVidPid(
            edtrace::EncodeControllerId(edtrace::kWindowsControllerPrefix, "vid_045e1&pid_0b12"), vid, pid),
        "5-digit vid_ token is rejected");
  Check(!edtrace::ExtractControllerVidPid(
            edtrace::EncodeControllerId(edtrace::kWindowsControllerPrefix, "vid_0000&pid_0b12"), vid, pid),
        "zero VID is rejected");
  Check(!edtrace::ExtractControllerVidPid(
            edtrace::EncodeControllerId(edtrace::kLinuxControllerPrefix, "vid_045e&pid_0b12"), vid, pid),
        "linux: prefix is excluded from Windows PnP VID:PID extraction");
}

}  // namespace

int main() {
  TestFfbSignalMapping();
  TestFfbAxisNormalization();
  TestFfbLeaseAndDirectInputUnits();
  TestControllerIdsAndHexRoundTrip();
  if (g_failures) return 1;
  std::puts("PASS ffb_mapping: torque scaling, 2-axis normalization, lease expiry, DirectInput units, and FFB controller IDs");
  return 0;
}
