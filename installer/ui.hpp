#pragma once

#include "installer.hpp"

namespace nhoe {
int run_gui();
void configure_ui(float scale);
void rescale_ui(float scale);
void render_ui();
void shutdown_ui();
bool portable_installer();
#ifdef _WIN32
bool read_live(const fs::path& path,void* data,unsigned size);
#else
bool arch_installer_owned();
void allow_xbox_access();
#endif
void restart_installer(const std::string& bytes, const std::string& version);
fs::path choose_path(bool folder, const fs::path& initial);
void open_path(const fs::path& path);
void open_url(const char* url);
}
