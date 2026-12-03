#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sw {

enum class LogLevel : int32_t {
    Error = 0,
    Info  = 1,
    Debug = 2
};

class Logger {
public:
    static void Init(const std::string& logFilePath, LogLevel maxLevel);
    static void Shutdown();
    static void SetLevel(LogLevel maxLevel);

    static void Log(LogLevel level, const char* fmt, ...);
    static void LogOnce(const char* key, LogLevel level, const char* fmt, ...);

    static std::vector<std::string> GetRecentLines();
};

#define SW_LOG_ERROR(fmt, ...) ::sw::Logger::Log(::sw::LogLevel::Error, fmt, ##__VA_ARGS__)
#define SW_LOG_INFO(fmt, ...)  ::sw::Logger::Log(::sw::LogLevel::Info,  fmt, ##__VA_ARGS__)
#define SW_LOG_DEBUG(fmt, ...) ::sw::Logger::Log(::sw::LogLevel::Debug, fmt, ##__VA_ARGS__)

} // namespace sw
