#include "controller.hpp"
#include "edtrace/sdl_controller.hpp"
#include <SDL.h>
#include <stdexcept>

namespace nhoe {
std::vector<edtrace::ControllerChoice> controllers(const fs::path&, std::string_view) {
    return edtrace::SdlControllers();
}
unsigned test_controller(const fs::path&, std::string_view, std::string_view id) {
    require_game_stopped();
    edtrace::SdlOutput output;
    if (!output.Select(id)) throw std::runtime_error("The selected controller is unavailable. Refresh the list.");
    const bool sent = output.Apply({0.45f, 0.45f, 0.6f, 0.6f}, 450);
    if (!sent) throw std::runtime_error("The controller rejected the vibration test.");
    SDL_Delay(450);
    return output.MotorMask();
}
}
