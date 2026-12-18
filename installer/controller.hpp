#pragma once

#include "installer.hpp"
#include "edtrace/controller_choice.hpp"

namespace nhoe {
#ifdef _WIN32
bool detailed_device_logging();
bool set_detailed_device_logging(bool enabled);
#endif
struct ControllerTestResult {
    std::string id;
    unsigned motors = 0;
};
std::vector<edtrace::ControllerChoice> controllers(const fs::path& package, std::string_view checksum);
ControllerTestResult test_controller(const fs::path& package, std::string_view checksum, std::string_view id);
}
