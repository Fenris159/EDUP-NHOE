#pragma once

#include "installer.hpp"
#include "edtrace/controller_choice.hpp"

namespace nhoe {
std::vector<edtrace::ControllerChoice> controllers(const fs::path& package, std::string_view checksum);
unsigned test_controller(const fs::path& package, std::string_view checksum, std::string_view id);
}
