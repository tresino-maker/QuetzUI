#pragma once
#include <string>
#include <vector>

namespace qlog {

void Init(const std::string& log_path);
void Shutdown();
void Write(const char* fmt, ...);
std::vector<std::string> GetRecentLines();
std::string GetLogPath();

} // namespace qlog
