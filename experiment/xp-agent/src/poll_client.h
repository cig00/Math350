#ifndef EMLAB_POLL_CLIENT_H
#define EMLAB_POLL_CLIENT_H

#include "common.h"
#include "config_manager.h"
#include "experiment_controller.h"
#include "json_utils.h"

namespace emlab {

struct PollerStatus {
    bool enabled;
    bool running;
    bool connected;
    std::string broker_host;
    int broker_port;
    std::string agent_id;
    std::string last_poll_utc;
    std::string last_error;
    std::string current_job_id;
    uint64_t total_jobs_executed;
};

class PollClient {
public:
    PollClient(ConfigManager& config, ExperimentController& controller);
    ~PollClient();

    bool Start(std::string& err);
    void Stop();

    bool IsRunning() const;
    PollerStatus GetStatus() const;
    void SetNotifyHwnd(HWND hwnd) { notify_hwnd_ = hwnd; }

    // Worker thread function
    void WorkerLoop();

private:
    bool HttpGet(const std::string& path, std::string& resp_body, int& status_code, std::string& err);
    bool HttpPost(const std::string& path, const std::string& json_body, std::string& resp_body, int& status_code, std::string& err);
    SOCKET ConnectToBroker(std::string& err);

    ConfigManager& config_;
    ExperimentController& controller_;
    mutable CritSec lock_;
    HANDLE thread_;
    volatile LONG running_flag_;
    HWND notify_hwnd_;

    PollerStatus status_;
    std::string last_executed_job_id_;
};

} // namespace emlab

#endif // EMLAB_POLL_CLIENT_H
