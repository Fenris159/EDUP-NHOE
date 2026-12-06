// Reuse the existing behavior harness: the only additional mock is the VR
// transport seam, never the mixer, ownership classifier, or event policy.
#define wmain ExistingOutputVerification
#include "xinput_output.cpp"
#undef wmain
#include "edtrace/vr_output.hpp"

namespace {
edtrace::HapticFrame mirrored{};
bool mixed=false,turret=false,missile=false;
bool vr_session_focused=false;
}
namespace edtrace {
void VrOutputPublish(HapticFrame f) noexcept {
  mirrored=f;
  if(f.low==.49999237f&&f.high==.8288853f&&f.left==.25f&&f.right==.5f) mixed=true;
  if(f.left==0&&f.right==.13f) turret=true;
  if(f.left==.3f&&f.right==0) missile=true;
}
VrOutputStats VrOutputGetStats() noexcept { return {ERROR_SUCCESS,true,0,0,0,true,vr_session_focused}; }
}
int wmain(int argc,wchar_t** argv) {
  const int result=ExistingOutputVerification(argc,argv);
  Check(mixed,"VR receives authored and supplemental mixed main/trigger channels");
  Check(turret&&missile,"VR receives distinct turret and missile hand channels");
  edtrace::XInputOutputSetOnFootFrame({},false);
  edtrace::XInputOutputSetReady(true,true);
  edtrace::XInputOutputSetOnFootFrame({0,0,0,.75f},true);
  Check(mirrored.low==0&&mirrored.high==0&&mirrored.left==0&&mirrored.right==.75f,
        "trigger-only VR output survives a two-motor fallback");
  edtrace::XInputOutputSetOnFootFrame({},false);
  Check(!edtrace::HapticNonzero(mirrored),"VR cancellation sends zero");
  // Simulate desktop unfocused (desktop_focused=false) with VR session focused.
  HMODULE backend=GetModuleHandleW(argv[1]); Check(backend!=nullptr,"VR mirror sees mock XInput backend");
  const auto mock_read=Symbol<MockReadFn>(backend,"MockRead");
  MockSnapshot snapshot{};
  vr_session_focused=true;
  const bool haptic_focused=false||edtrace::VrOutputGetStats().focused;
  edtrace::XInputOutputSetReady(haptic_focused,true,haptic_focused);
  edtrace::XInputOutputSetOnFootFrame({.5f,.25f,0,0},true);
  mock_read(&snapshot);
  Check(mirrored.low==32767.0f/65535.0f&&mirrored.high==16383.0f/65535.0f&&
        edtrace::XInputOutputGetStats().ready&&
        snapshot.index==0&&snapshot.left==32767&&snapshot.right==16383,
        "VR session focus delivers output to both VR mirror and XInput gamepad fallback");
  vr_session_focused=false;
  edtrace::XInputOutputSetReady(false,true,false);
  mock_read(&snapshot);
  Check(snapshot.index==0&&snapshot.left==0&&snapshot.right==0&&!edtrace::XInputOutputGetStats().ready,
        "losing VR focus stops XInput gamepad fallback immediately");
  const auto stopped_calls=snapshot.set_calls;
  mirrored={};
  edtrace::XInputOutputSetOnFootFrame({.5f,.25f,0,0},true);
  mock_read(&snapshot);
  Check(!edtrace::HapticNonzero(mirrored)&&snapshot.set_calls==stopped_calls,
        "unfocused VR and desktop keep both VR mirror and gamepad fallback quiet");
  edtrace::XInputOutputSetOnFootFrame({},false);
  return result;
}
