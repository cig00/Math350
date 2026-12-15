#ifndef EMLAB_CONFIG_MANAGER_H
#define EMLAB_CONFIG_MANAGER_H

#include "common.h"

namespace emlab {

struct AgentConfig {
    int port;
    std::string bind_address;
    std::wstring config_path;
    std::wstring experiment_dir;
    bool quiet_during_experiment;

    // Outbound Broker (Debian VM) Polling Configuration
    bool broker_enabled;
    std::string broker_host;
    int broker_port;
    std::string broker_agent_id;
    int broker_poll_ms;

    std::map<std::string, std::string> approved_diagnostics;
    std::map<std::string, std::string> approved_programs;

    AgentConfig()
        : port(EMLAB_DEFAULT_PORT),
          bind_address("0.0.0.0"),
          quiet_during_experiment(true),
          broker_enabled(true),
          broker_host(""),
          broker_port(8000),
          broker_agent_id("winxp-lab"),
          broker_poll_ms(500) {}
};

class ConfigManager {
public:
    ConfigManager();

    bool Initialize(const std::wstring& custom_config_path, int port_override, std::string& err);
    bool Reload(std::string& err);

    AgentConfig GetSnapshot() const;
    int GetPort() const;
    std::wstring GetExperimentDirW() const;
    std::string GetExperimentDirUtf8() const;
    std::string GetConfigPathUtf8() const;

    bool LookupDiagnostic(const std::string& name, std::string& cmd_out) const;
    bool LookupProgram(const std::string& name, std::string& cmd_out) const;

    // Safely resolves a relative filename within experiment_dir (blocks "..", ":", "\\", "/").
    bool ResolveExperimentFile(const std::string& filename_utf8, std::wstring& full_path_out, std::string& err) const;

private:
    bool WriteDefaultConfigFile(const std::wstring& path, std::string& err);
    bool ParseConfigFile(const std::wstring& path, AgentConfig& cfg, std::string& err);
    bool EnsureDirectoryExists(const std::wstring& dir_path);

    mutable CritSec lock_;
    AgentConfig cfg_;
    int port_override_;
};

} // namespace emlab

#endif // EMLAB_CONFIG_MANAGER_H
