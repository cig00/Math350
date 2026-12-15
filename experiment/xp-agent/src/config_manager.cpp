#include "config_manager.h"

namespace emlab {

ConfigManager::ConfigManager() : port_override_(0) {}

bool ConfigManager::EnsureDirectoryExists(const std::wstring& dir_path) {
    DWORD attr = GetFileAttributesW(dir_path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }
    if (CreateDirectoryW(dir_path.c_str(), NULL)) {
        return true;
    }
    DWORD le = GetLastError();
    return le == ERROR_ALREADY_EXISTS;
}

bool ConfigManager::WriteDefaultConfigFile(const std::wstring& path, std::string& err) {
    const char* default_ini =
        "# =====================================================================\r\n"
        "# EMLabAgent Configuration File (Windows XP SP3 Experimental Subject)\r\n"
        "# Edit this file locally to customize network settings, approved\r\n"
        "# diagnostic commands, and registered experimental programs.\r\n"
        "# =====================================================================\r\n"
        "\r\n"
        "[server]\r\n"
        "port = 18350\r\n"
        "bind_address = 0.0.0.0\r\n"
        "experiment_dir = experiments\r\n"
        "quiet_during_experiment = true\r\n"
        "\r\n"
        "[broker]\r\n"
        "# Debian Google Cloud VM Job Broker (central rendezvous server)\r\n"
        "enabled = true\r\n"
        "host = \r\n"
        "port = 8000\r\n"
        "agent_id = winxp-lab\r\n"
        "poll_interval_ms = 500\r\n"
        "\r\n"
        "[diagnostics]\r\n"
        "ver = cmd.exe /c ver\r\n"
        "hostname = cmd.exe /c hostname\r\n"
        "ipconfig = cmd.exe /c ipconfig /all\r\n"
        "netstat = cmd.exe /c netstat -an\r\n"
        "arp = cmd.exe /c arp -a\r\n"
        "route = cmd.exe /c route print\r\n"
        "env_cpu = cmd.exe /c set PROCESSOR\r\n"
        "systeminfo = cmd.exe /c systeminfo\r\n"
        "tasklist = cmd.exe /c tasklist\r\n"
        "ping_loopback = cmd.exe /c ping -n 2 127.0.0.1\r\n"
        "dir_experiments = cmd.exe /c dir\r\n"
        "\r\n"
        "[programs]\r\n"
        "notepad_idle = C:\\WINDOWS\\system32\\notepad.exe\r\n"
        "calc_idle = C:\\WINDOWS\\system32\\calc.exe\r\n"
        "cmd_sleep_5s = cmd.exe /c ping -n 6 127.0.0.1 >nul\r\n";

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        err = "Failed to create default config file";
        return false;
    }
    DWORD len = (DWORD)strlen(default_ini);
    DWORD written = 0;
    BOOL ok = WriteFile(hFile, default_ini, len, &written, NULL);
    CloseHandle(hFile);
    if (!ok || written != len) {
        err = "Failed writing default config file";
        return false;
    }
    return true;
}

bool ConfigManager::ParseConfigFile(const std::wstring& path, AgentConfig& cfg, std::string& err) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        err = "Cannot open config file";
        return false;
    }
    DWORD size = GetFileSize(hFile, NULL);
    if (size == INVALID_FILE_SIZE || size > 1024 * 1024) {
        CloseHandle(hFile);
        err = "Invalid or oversized config file";
        return false;
    }
    std::string content;
    if (size > 0) {
        content.resize(size);
        DWORD read_bytes = 0;
        if (!ReadFile(hFile, &content[0], size, &read_bytes, NULL)) {
            CloseHandle(hFile);
            err = "Failed reading config file";
            return false;
        }
        content.resize(read_bytes);
    }
    CloseHandle(hFile);

    std::wstring base_dir = GetExeDirectoryW();
    size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        base_dir = path.substr(0, slash);
    }

    cfg.port = EMLAB_DEFAULT_PORT;
    cfg.bind_address = "0.0.0.0";
    cfg.config_path = path;
    cfg.experiment_dir = base_dir + L"\\experiments";
    cfg.quiet_during_experiment = true;
    cfg.broker_enabled = true;
    cfg.broker_host = "";
    cfg.broker_port = 8000;
    cfg.broker_agent_id = "winxp-lab";
    cfg.broker_poll_ms = 500;
    cfg.approved_diagnostics.clear();
    cfg.approved_programs.clear();

    std::string section = "server";
    size_t pos = 0;
    while (pos < content.size()) {
        size_t eol = content.find('\n', pos);
        std::string line = (eol == std::string::npos)
            ? content.substr(pos)
            : content.substr(pos, eol - pos);
        pos = (eol == std::string::npos) ? content.size() : (eol + 1);

        // Strip UTF-8 BOM on first line if present
        if (line.size() >= 3 &&
            (unsigned char)line[0] == 0xEF &&
            (unsigned char)line[1] == 0xBB &&
            (unsigned char)line[2] == 0xBF) {
            line = line.substr(3);
        }

        line = TrimString(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        if (line.front() == '[' && line.back() == ']') {
            section = TrimString(line.substr(1, line.size() - 2));
            for (size_t i = 0; i < section.size(); ++i) {
                if (section[i] >= 'A' && section[i] <= 'Z') {
                    section[i] = (char)(section[i] - 'A' + 'a');
                }
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = TrimString(line.substr(0, eq));
        std::string val = TrimString(line.substr(eq + 1));
        if (key.empty()) continue;

        if (section == "server") {
            if (key == "port") {
                int p = atoi(val.c_str());
                if (p > 0 && p < 65536) cfg.port = p;
            } else if (key == "bind_address") {
                if (!val.empty()) cfg.bind_address = val;
            } else if (key == "experiment_dir") {
                if (!val.empty()) {
                    std::wstring wval = Utf8ToWide(val);
                    if (wval.size() >= 2 && (wval[1] == L':' || (wval[0] == L'\\' && wval[1] == L'\\'))) {
                        cfg.experiment_dir = wval;
                    } else {
                        cfg.experiment_dir = base_dir + L"\\" + wval;
                    }
                }
            } else if (key == "quiet_during_experiment") {
                cfg.quiet_during_experiment = (val == "true" || val == "1" || val == "yes");
            }
        } else if (section == "broker") {
            if (key == "enabled") {
                cfg.broker_enabled = (val == "true" || val == "1" || val == "yes");
            } else if (key == "host") {
                cfg.broker_host = val;
            } else if (key == "port") {
                int p = atoi(val.c_str());
                if (p > 0 && p < 65536) cfg.broker_port = p;
            } else if (key == "agent_id") {
                if (!val.empty()) cfg.broker_agent_id = val;
            } else if (key == "poll_interval_ms") {
                int ms = atoi(val.c_str());
                if (ms >= 100) cfg.broker_poll_ms = ms;
            }
        } else if (section == "diagnostics") {
            if (!val.empty()) cfg.approved_diagnostics[key] = val;
        } else if (section == "programs") {
            if (!val.empty()) cfg.approved_programs[key] = val;
        }
    }

    if (port_override_ > 0 && port_override_ < 65536) {
        cfg.port = port_override_;
    }

    if (!EnsureDirectoryExists(cfg.experiment_dir)) {
        err = "Failed to create experiment directory: " + WideToUtf8(cfg.experiment_dir);
        return false;
    }
    return true;
}

bool ConfigManager::Initialize(const std::wstring& custom_config_path, int port_override, std::string& err) {
    ScopedLock guard(lock_);
    port_override_ = port_override;
    std::wstring path = custom_config_path.empty()
        ? (GetExeDirectoryW() + L"\\emlab_config.ini")
        : custom_config_path;

    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        if (!WriteDefaultConfigFile(path, err)) {
            return false;
        }
    }

    AgentConfig loaded;
    if (!ParseConfigFile(path, loaded, err)) {
        return false;
    }
    cfg_ = loaded;
    return true;
}

bool ConfigManager::Reload(std::string& err) {
    ScopedLock guard(lock_);
    AgentConfig loaded;
    if (!ParseConfigFile(cfg_.config_path, loaded, err)) {
        return false;
    }
    cfg_ = loaded;
    return true;
}

AgentConfig ConfigManager::GetSnapshot() const {
    ScopedLock guard(lock_);
    return cfg_;
}

int ConfigManager::GetPort() const {
    ScopedLock guard(lock_);
    return cfg_.port;
}

std::wstring ConfigManager::GetExperimentDirW() const {
    ScopedLock guard(lock_);
    return cfg_.experiment_dir;
}

std::string ConfigManager::GetExperimentDirUtf8() const {
    ScopedLock guard(lock_);
    return WideToUtf8(cfg_.experiment_dir);
}

std::string ConfigManager::GetConfigPathUtf8() const {
    ScopedLock guard(lock_);
    return WideToUtf8(cfg_.config_path);
}

bool ConfigManager::LookupDiagnostic(const std::string& name, std::string& cmd_out) const {
    ScopedLock guard(lock_);
    std::map<std::string, std::string>::const_iterator it = cfg_.approved_diagnostics.find(name);
    if (it == cfg_.approved_diagnostics.end()) return false;
    cmd_out = it->second;
    return true;
}

bool ConfigManager::LookupProgram(const std::string& name, std::string& cmd_out) const {
    ScopedLock guard(lock_);
    std::map<std::string, std::string>::const_iterator it = cfg_.approved_programs.find(name);
    if (it == cfg_.approved_programs.end()) return false;
    cmd_out = it->second;
    return true;
}

bool ConfigManager::ResolveExperimentFile(const std::string& filename_utf8,
                                          std::wstring& full_path_out,
                                          std::string& err) const {
    std::string clean = TrimString(filename_utf8);
    if (clean.empty() || clean.size() > 200) {
        err = "Filename must be 1..200 characters";
        return false;
    }
    if (clean == "." || clean == ".." || clean.find("..") != std::string::npos) {
        err = "Path traversal ('..') is forbidden";
        return false;
    }
    for (size_t i = 0; i < clean.size(); ++i) {
        char c = clean[i];
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || (unsigned char)c < 0x20) {
            err = "Filename must be a single safe basename inside experiment_dir";
            return false;
        }
    }
    std::wstring exp_dir = GetExperimentDirW();
    full_path_out = exp_dir + L"\\" + Utf8ToWide(clean);
    return true;
}

} // namespace emlab
