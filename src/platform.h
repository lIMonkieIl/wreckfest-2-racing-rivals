#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>
#include "core.h"

namespace rivals {

double Now();
void InitLog(const std::filesystem::path& directory);
void Log(const char* format, ...);

Config LoadConfig(const std::filesystem::path& path);
bool SaveConfig(const std::filesystem::path& path, const Config& config, std::string& error);
bool LoadManualRivals(const std::filesystem::path& path, std::vector<std::string>& names);
bool SaveManualRivals(const std::filesystem::path& path, const std::vector<std::string>& names,
                      std::string& error);
std::string KeyName(int binding);

} // namespace rivals
