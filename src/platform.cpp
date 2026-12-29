#include "platform.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace rivals {
namespace {
std::mutex logMutex;
std::filesystem::path logPath;

std::string Lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool WriteAtomic(const std::filesystem::path& path, const std::string& content, std::string& error) {
    auto temporary = path;
    temporary += L".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file || !file.write(content.data(), static_cast<std::streamsize>(content.size())) ||
            !(file.flush())) {
            error = "Could not write " + path.filename().string() + ".";
            return false;
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        error = "Could not save " + path.filename().string() + ".";
        return false;
    }
    error.clear();
    return true;
}

std::string Number(float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    return buffer;
}

struct Entry {
    std::string section, key, value;
};

std::vector<Entry> Entries(const Config& c) {
    auto b = [](bool v) { return std::string(v ? "1" : "0"); };
    const char* source = c.autoSource == AutoSource::Dealt      ? "Dealt"
                         : c.autoSource == AutoSource::Combined ? "Combined"
                                                                : "Received";
    const char* notice = c.startupNotice == StartupNotice::Off            ? "Off"
                         : c.startupNotice == StartupNotice::FailuresOnly ? "FailuresOnly"
                                                                          : "Always";
    auto position = [](float value) {
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.3f", value);
        return std::string(buffer);
    };
    return {
        {"General", "Enabled", b(c.enabled)},
        {"General", "EnableOnline", b(c.enableOnline)},
        {"Rivals", "ManualLimit", std::to_string(c.manualLimit)},
        {"Rivals", "AutomaticLimit", std::to_string(c.automaticLimit)},
        {"Rivals", "EnableAutomatic", b(c.enableAutomatic)},
        {"Rivals", "AutomaticSource", source},
        {"Rivals", "MinimumHits", std::to_string(c.minimumHits)},
        {"Rivals", "HoldSeconds", std::to_string(c.holdSeconds)},
        {"Rivals", "IgnoreTeammates", b(c.ignoreTeammates)},
        {"Rivals", "CompletionDamage", std::to_string(c.completionDamage)},
        {"Display", "NativeMarkers", b(c.nativeMarkers)},
        {"Display", "MinimapMarkers", b(c.minimapMarkers)},
        {"Display", "ShowPanel", b(c.showPanel)},
        {"Display", "ShowPopups", b(c.showPopups)},
        {"Display", "ShowSummary", b(c.showSummary)},
        {"Display", "StartupNotice", notice},
        {"Display", "PanelX", position(c.panelX)},
        {"Display", "PanelY", position(c.panelY)},
        {"Display", "Scale", Number(c.scale)},
        {"Controls", "Menu", KeyName(c.menuKey)},
        {"Controls", "TogglePanel", KeyName(c.panelKey)},
        {"Controls", "ToggleAutomatic", KeyName(c.automaticKey)},
        {"Controls", "MarkAhead", KeyName(c.aheadKey)},
        {"Controls", "MarkBehind", KeyName(c.behindKey)},
        {"Controls", "ToggleSummary", KeyName(c.summaryKey)},
        {"Modes", "Banger", b(c.banger)},
        {"Modes", "SuicideRace", b(c.suicide)},
        {"Modes", "WaypointRace", b(c.waypoint)},
        {"Modes", "Gauntlet", b(c.gauntlet)},
        {"Modes", "FolkRace", b(c.folk)},
        {"Modes", "TimeTrial", b(c.timeTrial)},
    };
}
} // namespace

double Now() {
    static const double frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / frequency;
}

void InitLog(const std::filesystem::path& directory) {
    std::lock_guard lock(logMutex);
    logPath = directory / L"RacingRivals.log";
    auto preserve = [&] {
        std::error_code ec;
        if (std::filesystem::exists(logPath, ec))
            std::filesystem::copy_file(logPath, logPath.parent_path() / L"RacingRivals.previous.log",
                                       std::filesystem::copy_options::overwrite_existing, ec);
    };
    preserve();
    std::ofstream f(logPath, std::ios::trunc);
    if (!f) {
        wchar_t local[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) {
            auto dir = std::filesystem::path(local) / L"RacingRivals";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            logPath = dir / L"RacingRivals.log";
            preserve();
            std::ofstream fallback(logPath, std::ios::trunc);
        }
    }
}

void Log(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    std::lock_guard lock(logMutex);
    if (logPath.empty()) return;
    std::ofstream f(logPath, std::ios::app);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char time[32];
    std::snprintf(time, sizeof(time), "%02u:%02u:%02u.%03u", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    f << time << " [" << GetCurrentProcessId() << "] " << buffer << "\n";
}

std::string KeyName(int binding) {
    const auto name = modkeys::Name(binding);
    return name.empty() ? "None" : name;
}

Config LoadConfig(const std::filesystem::path& path) {
    Config c;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        Log("Configuration file not found or unreadable; using defaults.");
        return c;
    }
    std::map<std::string, std::string> values;
    std::string line, section;
    bool first = true;
    int lineNumber = 0;
    while (std::getline(file, line)) {
        ++lineNumber;
        if (first && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        first = false;
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = Lower(Trim(line.substr(1, line.size() - 2)));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            Log("Ignoring invalid configuration line %d.", lineNumber);
            continue;
        }
        values[section + "." + Lower(Trim(line.substr(0, eq)))] = Trim(line.substr(eq + 1));
    }
    auto get = [&](const char* key) -> const std::string* {
        auto it = values.find(Lower(key));
        return it == values.end() ? nullptr : &it->second;
    };
    auto number = [&](const char* key, float& target, float lo, float hi) {
        if (auto* s = get(key)) {
            try {
                std::size_t used = 0;
                const float v = std::stof(*s, &used);
                if (used != s->size() || !std::isfinite(v) || v < lo || v > hi) throw 0;
                target = v;
            } catch (...) {
                Log("Invalid value for %s; using default.", key);
            }
        }
    };
    auto integer = [&](const char* key, int& target, int lo, int hi) {
        if (auto* s = get(key)) {
            try {
                std::size_t used = 0;
                const int v = std::stoi(*s, &used);
                if (used != s->size() || v < lo || v > hi) throw 0;
                target = v;
            } catch (...) {
                Log("Invalid value for %s; using default.", key);
            }
        }
    };
    auto boolean = [&](const char* key, bool& target) {
        if (auto* s = get(key)) {
            const auto v = Lower(*s);
            if (v == "1" || v == "true" || v == "yes" || v == "on") target = true;
            else if (v == "0" || v == "false" || v == "no" || v == "off") target = false;
            else {
                Log("Invalid value for %s; using default.", key);
                if (std::string(key) == "General.EnableOnline") target = false;
            }
        }
    };
    auto limit = [&](const char* name, int& target) {
        if (auto* s = get(name)) {
            try {
                std::size_t used = 0;
                const long long v = std::stoll(*s, &used);
                if (used != s->size()) throw 0;
                target = static_cast<int>(std::clamp<long long>(v, 0, kMaxRivals));
                if (target != v) Log("%s was outside 0-%d; using %d.", name, kMaxRivals, target);
            } catch (...) {
                Log("Invalid value for %s; using default.", name);
            }
        }
    };
    auto key = [&](const char* name, int& target) {
        if (auto* s = get(name)) {
            const std::string v = Lower(Trim(*s));
            if (v == "none" || v.empty()) {
                target = 0;
                return;
            }
            int modifiers = 0;
            std::size_t start = 0;
            bool valid = true;
            for (auto plus = v.find('+'); plus != std::string::npos; plus = v.find('+', start)) {
                const auto part = Trim(v.substr(start, plus - start));
                if (part == "ctrl" || part == "control") modifiers |= modkeys::kCtrl;
                else if (part == "shift") modifiers |= modkeys::kShift;
                else if (part == "alt") modifiers |= modkeys::kAlt;
                else valid = false;
                start = plus + 1;
            }
            const auto last = Trim(v.substr(start));
            if (valid) {
                for (int code = 1; code < 0xFF; ++code) {
                    const auto candidate = modkeys::KeyName(code);
                    if (candidate.empty() || Lower(candidate) != last) continue;
                    target = code | modifiers;
                    return;
                }
            }
            Log("Invalid key for %s; using default.", name);
        }
    };

    boolean("General.Enabled", c.enabled);
    boolean("General.EnableOnline", c.enableOnline);
    limit("Rivals.ManualLimit", c.manualLimit);
    limit("Rivals.AutomaticLimit", c.automaticLimit);
    boolean("Rivals.EnableAutomatic", c.enableAutomatic);
    if (auto* s = get("Rivals.AutomaticSource")) {
        const auto v = Lower(*s);
        if (v == "received") c.autoSource = AutoSource::Received;
        else if (v == "dealt") c.autoSource = AutoSource::Dealt;
        else if (v == "combined") c.autoSource = AutoSource::Combined;
        else Log("Invalid value for Rivals.AutomaticSource; using Received.");
    }
    integer("Rivals.MinimumHits", c.minimumHits, 1, 20);
    integer("Rivals.HoldSeconds", c.holdSeconds, 0, 120);
    boolean("Rivals.IgnoreTeammates", c.ignoreTeammates);
    integer("Rivals.CompletionDamage", c.completionDamage, 0, 100);
    boolean("Display.NativeMarkers", c.nativeMarkers);
    boolean("Display.MinimapMarkers", c.minimapMarkers);
    boolean("Display.ShowPanel", c.showPanel);
    boolean("Display.ShowPopups", c.showPopups);
    boolean("Display.ShowSummary", c.showSummary);
    if (auto* s = get("Display.StartupNotice")) {
        const auto v = Lower(*s);
        if (v == "always") c.startupNotice = StartupNotice::Always;
        else if (v == "failuresonly") c.startupNotice = StartupNotice::FailuresOnly;
        else if (v == "off") c.startupNotice = StartupNotice::Off;
        else Log("Invalid value for Display.StartupNotice; using Always.");
    }
    number("Display.PanelX", c.panelX, 0, 0.95f);
    number("Display.PanelY", c.panelY, 0, 0.95f);
    number("Display.Scale", c.scale, 0.6f, 2);
    key("Controls.Menu", c.menuKey);
    key("Controls.TogglePanel", c.panelKey);
    key("Controls.ToggleAutomatic", c.automaticKey);
    key("Controls.MarkAhead", c.aheadKey);
    key("Controls.MarkBehind", c.behindKey);
    key("Controls.ToggleSummary", c.summaryKey);
    boolean("Modes.Banger", c.banger);
    boolean("Modes.SuicideRace", c.suicide);
    boolean("Modes.WaypointRace", c.waypoint);
    boolean("Modes.Gauntlet", c.gauntlet);
    boolean("Modes.FolkRace", c.folk);
    boolean("Modes.TimeTrial", c.timeTrial);
    Normalize(c);
    return c;
}

bool SaveConfig(const std::filesystem::path& path, const Config& config, std::string& error) {
    auto entries = Entries(config);
    std::vector<bool> written(entries.size(), false);
    std::ostringstream out;
    std::ifstream file(path, std::ios::binary);
    std::string line, section;

    auto appendMissing = [&](const std::string& current) {
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (!written[i] && Lower(entries[i].section) == current) {
                out << entries[i].key << '=' << entries[i].value << "\r\n";
                written[i] = true;
            }
        }
    };
    while (file && std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto text = Trim(line);
        if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
        if (!text.empty() && text.front() == '[' && text.back() == ']') {
            appendMissing(section);
            section = Lower(Trim(text.substr(1, text.size() - 2)));
            out << line << "\r\n";
            continue;
        }
        const auto eq = text.find('=');
        bool replaced = false;
        if (!text.empty() && text[0] != ';' && text[0] != '#' && eq != std::string::npos) {
            const auto name = Lower(Trim(text.substr(0, eq)));
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (Lower(entries[i].section) == section && Lower(entries[i].key) == name) {
                    if (!written[i]) out << entries[i].key << '=' << entries[i].value << "\r\n";
                    written[i] = true;
                    replaced = true;
                    break;
                }
            }
        }
        if (!replaced) out << line << "\r\n";
    }
    file.close();
    appendMissing(section);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!written[i]) {
            out << "\r\n[" << entries[i].section << "]\r\n";
            appendMissing(Lower(entries[i].section));
        }
    }
    return WriteAtomic(path, out.str(), error);
}

bool LoadManualRivals(const std::filesystem::path& path, std::vector<std::string>& names) {
    names.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return !ec;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::string line;
    bool first = true;
    while (std::getline(file, line)) {
        if (first && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        first = false;
        line = Trim(line);
        if (ValidName(line)) names.push_back(line);
    }
    return !file.bad();
}

bool SaveManualRivals(const std::filesystem::path& path, const std::vector<std::string>& names,
                      std::string& error) {
    std::string content;
    for (const auto& name : names) content += name + "\r\n";
    return WriteAtomic(path, content, error);
}

} // namespace rivals
