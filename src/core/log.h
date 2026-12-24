// Minimal leveled logging (stderr + optional log file).
#pragma once

#include <cstdarg>
#include <string>

namespace logx {

enum class Level { Trace = 0, Debug, Info, Warn, Error };

void set_level(Level l);
Level level();
bool set_file(const std::string& path);
void write(Level l, const char* tag, const char* fmt, ...) __attribute__((format(printf, 3, 4)));

}  // namespace logx

#define LOG_TRACE(tag, ...) do { if (logx::level() <= logx::Level::Trace) logx::write(logx::Level::Trace, tag, __VA_ARGS__); } while (0)
#define LOG_DEBUG(tag, ...) do { if (logx::level() <= logx::Level::Debug) logx::write(logx::Level::Debug, tag, __VA_ARGS__); } while (0)
#define LOG_INFO(tag, ...) logx::write(logx::Level::Info, tag, __VA_ARGS__)
#define LOG_WARN(tag, ...) logx::write(logx::Level::Warn, tag, __VA_ARGS__)
#define LOG_ERROR(tag, ...) logx::write(logx::Level::Error, tag, __VA_ARGS__)
