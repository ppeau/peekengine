// Log lines on stderr (the journal, under systemd): "HH:MM:SS <name>: ...". The name defaults to "<app>-holes".
#pragma once
#include <cstdint>
#include <string>

namespace peek {

extern const char* g_log_name;
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

int64_t mono_ns();            // CLOCK_MONOTONIC, ns
std::string home();           // $HOME
std::string exe_dir();        // folder of the running program (the install's bin/)

}  // namespace peek
