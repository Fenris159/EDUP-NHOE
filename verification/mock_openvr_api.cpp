#include <windows.h>

extern "C" __declspec(dllexport) bool VR_IsHmdPresent() {
  // OpenComposite's VR_IsHmdPresent can create an OpenXR instance;
  // VrAutoLaunchPoll must never invoke it.
  ExitProcess(99);
  return false;
}
