#include <SDL.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>

namespace {
bool FiltersRemain() {
  return std::getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES") ||
         std::getenv("SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT") ||
         std::getenv("SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD");
}
SDL_GameController* selected = reinterpret_cast<SDL_GameController*>(2);
}

extern "C" {
int SDL_InitSubSystem(Uint32) { return 0; }
void SDL_QuitSubSystem(Uint32) {}
void SDL_GameControllerUpdate() {
  if (auto* path = std::getenv("EDUP_TEST_UPDATES")) if (auto* log = std::fopen(path, "a")) {
    std::fputc('.', log);
    std::fclose(log);
  }
}
void SDL_LockJoysticks() {}
void SDL_UnlockJoysticks() {}
int SDL_NumJoysticks() { return FiltersRemain() ? 0 : 2; }
SDL_bool SDL_IsGameController(int) { return SDL_TRUE; }
SDL_JoystickID SDL_JoystickGetDeviceInstanceID(int index) { return index + 1; }
// Without a path the helper cannot rule out Bluetooth, so it paces the pad.
const char* SDL_JoystickPathForIndex(int) { return std::getenv("EDUP_TEST_PATH"); }
Uint16 SDL_JoystickGetDeviceVendor(int index) { return index ? 0x1234 : 0x1235; }
Uint16 SDL_JoystickGetDeviceProduct(int) { return 0x5678; }
SDL_GameController* SDL_GameControllerOpen(int index) {
  return reinterpret_cast<SDL_GameController*>(static_cast<std::intptr_t>(index + 1));
}
void SDL_GameControllerClose(SDL_GameController*) {}
SDL_bool SDL_GameControllerGetAttached(SDL_GameController*) { return SDL_TRUE; }
const char* SDL_GameControllerGetSerial(SDL_GameController*) { return "relay-fixture"; }
Uint16 SDL_GameControllerGetVendor(SDL_GameController* pad) { return pad == selected ? 0x1234 : 0x1235; }
Uint16 SDL_GameControllerGetProduct(SDL_GameController*) { return 0x5678; }
SDL_bool SDL_GameControllerHasRumble(SDL_GameController*) { return SDL_TRUE; }
SDL_bool SDL_GameControllerHasRumbleTriggers(SDL_GameController*) { return SDL_FALSE; }
int SDL_GameControllerRumble(SDL_GameController* pad, Uint16 low, Uint16 high, Uint32) {
  if (auto* log = std::fopen(std::getenv("EDUP_TEST_MOTORS"), "a")) {
    std::fprintf(log, "%d %u %u\n", pad == selected ? 2 : 1, low, high);
    std::fclose(log);
  }
  return 0;
}
}
