#pragma once

#include "installer.hpp"

namespace nhoe {
int run_gui();
void configure_ui(float scale);
void rescale_ui(float scale);
void render_ui();
void shutdown_ui();
fs::path choose_path(bool folder, const fs::path& initial);
void open_path(const fs::path& path);
void open_url(const char* url);
}
