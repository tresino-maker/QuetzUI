#include "logger.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <deque>
#include <mutex>

namespace qlog {

namespace {
std::mutex g_mutex;
FILE* g_file = nullptr;
std::string g_path;
std::deque<std::string> g_recent;
constexpr size_t kMaxRecent = 120;
} // namespace

void Init(const std::string& log_path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
    }
    g_path = log_path;
    g_recent.clear();
    g_file = std::fopen(log_path.c_str(), "w");
    if (g_file) {
        std::setvbuf(g_file, nullptr, _IONBF, 0);
    }
}

void Shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fflush(g_file);
        std::fclose(g_file);
        g_file = nullptr;
    }
}

void Write(const char* fmt, ...) {
    char msg[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char line[1120];
    std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] %s",
                  st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);

    std::lock_guard<std::mutex> lock(g_mutex);
    g_recent.emplace_back(line);
    while (g_recent.size() > kMaxRecent) {
        g_recent.pop_front();
    }
    if (g_file) {
        std::fputs(line, g_file);
        std::fputc('\n', g_file);
        std::fflush(g_file);
    }
}

std::vector<std::string> GetRecentLines() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return std::vector<std::string>(g_recent.begin(), g_recent.end());
}

std::string GetLogPath() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_path;
}

} // namespace qlog
