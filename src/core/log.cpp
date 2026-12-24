#include "core/log.h"

#include <cstdio>
#include <mutex>

namespace logx {

namespace {
Level g_level = Level::Info;
FILE* g_file = nullptr;
std::mutex g_mutex;
const char* names[] = {"TRACE", "DEBUG", "INFO", "WARN", "ERROR"};
}  // namespace

void set_level(Level l) { g_level = l; }
Level level() { return g_level; }

bool set_file(const std::string& path) {
    std::lock_guard lock(g_mutex);
    if (g_file) std::fclose(g_file);
    g_file = std::fopen(path.c_str(), "w");
    return g_file != nullptr;
}

void write(Level l, const char* tag, const char* fmt, ...) {
    if (l < g_level) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_mutex);
    std::fprintf(stderr, "[%s] %s: %s\n", names[(int)l], tag, buf);
    if (g_file) {
        std::fprintf(g_file, "[%s] %s: %s\n", names[(int)l], tag, buf);
        std::fflush(g_file);
    }
}

}  // namespace logx
