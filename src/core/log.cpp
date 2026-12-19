#include "core/log.h"

#include <unistd.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "peek_app.h"

namespace peek {

const char* g_log_name = PEEK_APP "-holes";

void log(const char* fmt, ...) {
    time_t t = time(nullptr);
    char ts[16];
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
    fprintf(stderr, "%s %s: ", ts, g_log_name);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

int64_t mono_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

std::string home() {
    const char* h = getenv("HOME");
    return h ? h : "";
}

std::string exe_dir() {
    char p[4096];
    ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) return ".";
    p[n] = 0;
    std::string s(p);
    return s.substr(0, s.rfind('/'));
}

}  // namespace peek
