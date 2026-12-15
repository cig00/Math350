#ifndef EMLAB_EXPERIMENT_CONTROLLER_H
#define EMLAB_EXPERIMENT_CONTROLLER_H

#include "common.h"
#include "config_manager.h"
#include "json_utils.h"
#include "proc_runner.h"
#include "sys_monitor.h"
#include "workload_engine.h"

#define WM_EMLAB_REFRESH (WM_APP + 10)

namespace emlab {

struct ActivityLogEntry {
    std::string timestamp;
    std::string source;
    std::string operation;
    std::string status;
    std::string summary;
};

struct GuiTelemetrySnapshot {
    std::string last_operation;
    std::string last_output;
    std::string last_client;
    std::vector<ActivityLogEntry> recent_logs;
};

class ExperimentController {
public:
    ExperimentController(ConfigManager& cfg,
                         SysMonitor& sys,
                         ProcRunner& proc,
                         WorkloadEngine& workload);

    void SetNotifyHwnd(HWND hwnd);
    void AppendActivityLog(const std::string& source,
                           const std::string& op,
                           const std::string& status,
                           const std::string& summary);

    JsonValue HandleRequestJson(const JsonValue& req, const std::string& client_addr);
    std::string HandleRawJsonString(const std::string& raw_json, const std::string& client_addr);

    JsonValue EmergencyStopAll(const std::string& triggered_by);
    GuiTelemetrySnapshot GetGuiSnapshot() const;

    ConfigManager& Config() { return cfg_; }
    SysMonitor& Monitor() { return sys_; }
    ProcRunner& Runner() { return proc_; }
    WorkloadEngine& Workload() { return workload_; }

private:
    bool HandleFileUpload(const JsonValue& params, JsonValue& data_out, std::string& err);
    bool HandleFileDownload(const JsonValue& params, JsonValue& data_out, std::string& stdout_out, std::string& err);
    bool HandleFileList(JsonValue& data_out, std::string& err);
    bool HandleFileDelete(const JsonValue& params, JsonValue& data_out, std::string& err);

    void NotifyGui(const std::string& last_op,
                   const std::string& last_out,
                   const std::string& client_addr);

    ConfigManager& cfg_;
    SysMonitor& sys_;
    ProcRunner& proc_;
    WorkloadEngine& workload_;

    mutable CritSec log_lock_;
    uint64_t next_req_seq_;
    HWND notify_hwnd_;
    std::string last_operation_;
    std::string last_output_;
    std::string last_client_;
    std::vector<ActivityLogEntry> logs_;
};

} // namespace emlab

#endif // EMLAB_EXPERIMENT_CONTROLLER_H
