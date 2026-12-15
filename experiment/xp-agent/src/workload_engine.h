#ifndef EMLAB_WORKLOAD_ENGINE_H
#define EMLAB_WORKLOAD_ENGINE_H

#include "common.h"
#include "json_utils.h"

namespace emlab {

enum WorkloadKernelType {
    KERNEL_MIXED = 0,
    KERNEL_INT_ALU = 1,
    KERNEL_FP_MATH = 2,
    KERNEL_MEM_STREAM = 3
};

struct WorkloadConfig {
    std::string experiment_id;
    std::string tag;
    std::string mode;          // "continuous" or "modulated"
    std::string kernel_name;   // "mixed", "int_alu", "fp_math", "mem_stream"
    WorkloadKernelType kernel;
    int threads;
    int64_t duration_ms;
    int64_t busy_ms;
    int64_t idle_ms;
    double modulation_hz;
    double duty_cycle;
    bool save_logs_on_complete;
    std::wstring output_dir;

    WorkloadConfig()
        : mode("continuous"),
          kernel_name("mixed"),
          kernel(KERNEL_MIXED),
          threads(1),
          duration_ms(10000),
          busy_ms(1000),
          idle_ms(0),
          modulation_hz(0.0),
          duty_cycle(1.0),
          save_logs_on_complete(true) {}
};

struct WorkloadTransition {
    uint32_t seq;
    std::string phase;         // "BUSY", "IDLE", "COMPLETED", "CANCELLED"
    std::string utc_timestamp;
    double target_ms;
    double actual_ms;
    int64_t jitter_us;
    uint64_t total_chunks;
};

class WorkloadEngine {
public:
    WorkloadEngine();
    ~WorkloadEngine();

    bool StartWorkload(const WorkloadConfig& raw_cfg, JsonValue& out_summary, std::string& err);
    bool CancelWorkload(JsonValue& out_summary);
    bool IsRunning() const;

    JsonValue GetStatusJson(bool include_transitions) const;
    std::string GetGuiStatusBanner() const;

    // Exposed for worker/coordinator static thread thunks
    void RunCoordinator();
    void RunWorker(int worker_index);

private:
    void JoinActiveRunThreads();
    void RecordTransition(const char* phase, int64_t start_qpc, double target_ms);
    uint64_t SumWorkerChunks() const;
    void SaveCompletedArtifacts();

    mutable CritSec state_lock_;
    HANDLE hCancelEvent_;
    HANDLE hBusyGate_;
    HANDLE hCoordThread_;
    std::vector<HANDLE> worker_threads_;

    volatile LONG running_flag_;
    volatile LONG phase_busy_flag_;
    volatile LONG stop_workers_flag_;

    uint64_t next_exp_seq_;
    WorkloadConfig active_cfg_;
    std::string state_name_;   // "idle", "running", "completed", "cancelled"
    std::string current_phase_; // "NONE", "BUSY", "IDLE"
    std::string start_utc_;
    std::string end_utc_;
    int64_t start_qpc_;
    int64_t end_qpc_;
    std::string saved_json_file_;
    std::string saved_csv_file_;

    struct WorkerSlot {
        WorkloadEngine* engine;
        int index;
        volatile LONG64 chunks;
        volatile uint64_t sink;
        std::vector<uint32_t> mem_buf;
    };
    std::vector<WorkerSlot*> worker_slots_;
    std::vector<WorkloadTransition> transitions_;
};

} // namespace emlab

#endif // EMLAB_WORKLOAD_ENGINE_H
