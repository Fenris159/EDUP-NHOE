#include "edtrace/vr_auto_launch.hpp"
#include "result_file.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
void Check(bool ok, const char* message) {
  if (!ok) {
    VerificationResult(std::string("FAIL: ") + message);
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::exit(1);
  }
}
}

int wmain(int argc, wchar_t** argv) {
  if (argc == 3) verification_result_path = argv[2];
  Check(argc == 3, "mock openvr_api.dll path and result file required");
  HMODULE openvr = LoadLibraryW(argv[1]);
  Check(openvr != nullptr, "mock openvr_api.dll loads");
  Check(GetModuleHandleW(L"openvr_api.dll") == openvr, "mock openvr_api.dll is visible by name");
  Check(GetProcAddress(openvr, "VR_IsHmdPresent") != nullptr, "mock openvr_api.dll exports trap VR_IsHmdPresent");
  SetLastError(0x13572468);
  edtrace::VrAutoLaunchPoll(true);
  Check(GetLastError() == 0x13572468, "VrAutoLaunchPoll preserves LastError");
  const auto stats = edtrace::VrAutoLaunchGetStats();
  Check(!stats.wine && !stats.child_running && stats.attempts == 0,
        "VrAutoLaunchPoll skips launch without vrserver.exe and never calls VR_IsHmdPresent");
  edtrace::VrAutoLaunchStop();
  FreeLibrary(openvr);
  Check(VerificationResult("PASS"), "result file written");
  std::puts("PASS VrAutoLaunchPoll guards against OpenComposite without calling VR_IsHmdPresent");
  return 0;
}
