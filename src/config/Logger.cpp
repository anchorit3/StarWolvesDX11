#include "Logger.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <mutex>
#include <unordered_set>

namespace sw {

namespace {
    std::mutex g_logMutex;
    FILE* g_logFile = nullptr;
    LogLevel g_maxLevel = LogLevel::Info;
    std::deque<std::string> g_ringBuffer;
    std::unordered_set<std::string> g_onceKeys;
    constexpr size_t kMaxRingLines = 256;

    const char* LevelTag(LogLevel lvl) {
        switch (lvl) {
        case LogLevel::Error: return "ERR";
        case LogLevel::Info:  return "INF";
        case LogLevel::Debug: return "DBG";
        }
        return "LOG";
    }

    void WriteFormatted(LogLevel level, const char* fmt, va_list args) {
        if (static_cast<int>(level) > static_cast<int>(g_maxLevel)) {
            return;
        }

        char msgBuf[2048];
        vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);
        msgBuf[sizeof(msgBuf) - 1] = '\0';

        SYSTEMTIME st;
        GetLocalTime(&st);

        char lineBuf[2200];
        snprintf(lineBuf, sizeof(lineBuf), "[%02u:%02u:%02u.%03u][%s] %s",
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                 LevelTag(level), msgBuf);

        std::lock_guard<std::mutex> lock(g_logMutex);
        if (g_logFile) {
            fprintf(g_logFile, "%s\n", lineBuf);
            fflush(g_logFile);
        }
        OutputDebugStringA(lineBuf);
        OutputDebugStringA("\n");

        g_ringBuffer.emplace_back(lineBuf);
        while (g_ringBuffer.size() > kMaxRingLines) {
            g_ringBuffer.pop_front();
        }
    }
} // namespace

void Logger::Init(const std::string& logFilePath, LogLevel maxLevel) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_maxLevel = maxLevel;
    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = nullptr;
    }
    g_logFile = fopen(logFilePath.c_str(), "w");
    g_ringBuffer.clear();
    g_onceKeys.clear();
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile) {
        fflush(g_logFile);
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

void Logger::SetLevel(LogLevel maxLevel) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_maxLevel = maxLevel;
}

void Logger::Log(LogLevel level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteFormatted(level, fmt, args);
    va_end(args);
}

void Logger::LogOnce(const char* key, LogLevel level, const char* fmt, ...) {
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (!g_onceKeys.insert(key ? key : "").second) {
            return;
        }
    }
    va_list args;
    va_start(args, fmt);
    WriteFormatted(level, fmt, args);
    va_end(args);
}

std::vector<std::string> Logger::GetRecentLines() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    return std::vector<std::string>(g_ringBuffer.begin(), g_ringBuffer.end());
}

} // namespace sw
