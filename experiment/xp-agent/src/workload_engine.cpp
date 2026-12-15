#include "workload_engine.h"
#include <math.h>

namespace emlab {

namespace {

typedef UINT (WINAPI *PFN_timeBeginPeriod)(UINT);
typedef UINT (WINAPI *PFN_timeEndPeriod)(UINT);

struct HighResTimerPeriodGuard {
    PFN_timeEndPeriod pfn_end;
    bool active;

    HighResTimerPeriodGuard() : pfn_end(NULL), active(false) {
        static HMODULE s_hWinMm = NULL;
        static PFN_timeBeginPeriod s_begin = NULL;
        static PFN_timeEndPeriod s_end = NULL;
        static bool s_loaded = false;
        if (!s_loaded) {
            s_hWinMm = LoadLibraryW(L"winmm.dll");
            if (s_hWinMm) {
                s_begin = (PFN_timeBeginPeriod)GetProcAddress(s_hWinMm, "timeBeginPeriod");
                s_end = (PFN_timeEndPeriod)GetProcAddress(s_hWinMm, "timeEndPeriod");
            }
            s_loaded = true;
        }
        if (s_begin && s_end) {
            if (s_begin(1) == 0) {
                pfn_end = s_end;
                active = true;
            }
        }
    }

    ~HighResTimerPeriodGuard() {
        if (active && pfn_end) {
            pfn_end(1);
        }
    }
};

DWORD WINAPI CoordinatorThreadThunk(LPVOID param) {
    WorkloadEngine* eng = static_cast<WorkloadEngine*>(param);
    eng->RunCoordinator();
    return 0;
}

struct WorkerThunkArg {
    WorkloadEngine* eng;
    int idx;
};

DWORD WINAPI WorkerThreadThunk(LPVOID param) {
    WorkerThunkArg* arg = static_cast<WorkerThunkArg*>(param);
    WorkloadEngine* eng = arg->eng;
    int idx = arg->idx;
    delete arg;
    eng->RunWorker(idx);
    return 0;
}

} // namespace

WorkloadEngine::WorkloadEngine()
    : hCancelEvent_(NULL),
      hBusyGate_(NULL),
      hCoordThread_(NULL),
      running_flag_(0),
      phase_busy_flag_(0),
      stop_workers_flag_(0),
      next_exp_seq_(1),
      state_name_("idle"),
      current_phase_("NONE"),
      start_qpc_(0),
      end_qpc_(0) {
    hCancelEvent_ = CreateEventW(NULL, TRUE, FALSE, NULL);
    hBusyGate_ = CreateEventW(NULL, TRUE, FALSE, NULL);
}

WorkloadEngine::~WorkloadEngine() {
    JsonValue dummy;
    CancelWorkload(dummy);
    JoinActiveRunThreads();
    for (size_t i = 0; i < worker_slots_.size(); ++i) {
        delete worker_slots_[i];
    }
    worker_slots_.clear();
    if (hCancelEvent_) CloseHandle(hCancelEvent_);
    if (hBusyGate_) CloseHandle(hBusyGate_);
}

void WorkloadEngine::JoinActiveRunThreads() {
    HANDLE coord_to_join = NULL;
    {
        ScopedLock guard(state_lock_);
        coord_to_join = hCoordThread_;
        hCoordThread_ = NULL;
    }
    if (coord_to_join) {
        WaitForSingleObject(coord_to_join, 5000);
        CloseHandle(coord_to_join);
    }
}

bool WorkloadEngine::IsRunning() const {
    return InterlockedCompareExchange(const_cast<volatile LONG*>(&running_flag_), 0, 0) != 0;
}

bool WorkloadEngine::StartWorkload(const WorkloadConfig& raw_cfg,
                                   JsonValue& out_summary,
                                   std::string& err) {
    if (IsRunning()) {
        err = "A CPU workload experiment is already running. Cancel or wait for it first.";
        return false;
    }
    // Clean up previous coordinator thread handle if any
    JoinActiveRunThreads();

    WorkloadConfig cfg = raw_cfg;

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int max_cores = (si.dwNumberOfProcessors > 0) ? (int)si.dwNumberOfProcessors : 1;
    if (cfg.threads <= 0) cfg.threads = max_cores;
    if (cfg.threads > 64) cfg.threads = 64;

    if (cfg.duration_ms < 50 || cfg.duration_ms > 86400000LL) {
        err = "duration_ms must be between 50 ms and 86,400,000 ms (24 hours)";
        return false;
    }

    // Normalize mode & timing parameters
    if (cfg.mode == "alternating" || cfg.mode == "square" || cfg.mode == "square_wave") {
        cfg.mode = "modulated";
    }
    if (cfg.mode != "continuous" && cfg.mode != "modulated") {
        err = "mode must be 'continuous' or 'modulated'";
        return false;
    }

    if (cfg.mode == "continuous") {
        cfg.busy_ms = cfg.duration_ms;
        cfg.idle_ms = 0;
        cfg.modulation_hz = 0.0;
        cfg.duty_cycle = 1.0;
    } else {
        if (cfg.modulation_hz > 0.0 && (raw_cfg.busy_ms <= 0 || raw_cfg.idle_ms <= 0)) {
            if (cfg.modulation_hz > 500.0) {
                err = "modulation_hz must be <= 500 Hz for reliable OS thread gating";
                return false;
            }
            double dc = (cfg.duty_cycle > 0.01 && cfg.duty_cycle < 0.99) ? cfg.duty_cycle : 0.5;
            double period_ms = 1000.0 / cfg.modulation_hz;
            cfg.busy_ms = static_cast<int64_t>(floor(period_ms * dc + 0.5));
            cfg.idle_ms = static_cast<int64_t>(floor(period_ms - (double)cfg.busy_ms + 0.5));
            if (cfg.busy_ms < 1) cfg.busy_ms = 1;
            if (cfg.idle_ms < 1) cfg.idle_ms = 1;
        }
        if (cfg.busy_ms < 1 || cfg.idle_ms < 1) {
            err = "modulated workload requires busy_ms >= 1 and idle_ms >= 1 (or modulation_hz > 0)";
            return false;
        }
        double period_s = static_cast<double>(cfg.busy_ms + cfg.idle_ms) / 1000.0;
        cfg.modulation_hz = 1.0 / period_s;
        cfg.duty_cycle = static_cast<double>(cfg.busy_ms) / static_cast<double>(cfg.busy_ms + cfg.idle_ms);
    }

    if (cfg.kernel_name == "int_alu") cfg.kernel = KERNEL_INT_ALU;
    else if (cfg.kernel_name == "fp_math") cfg.kernel = KERNEL_FP_MATH;
    else if (cfg.kernel_name == "mem_stream") cfg.kernel = KERNEL_MEM_STREAM;
    else { cfg.kernel_name = "mixed"; cfg.kernel = KERNEL_MIXED; }

    {
        ScopedLock guard(state_lock_);
        if (cfg.experiment_id.empty()) {
            SYSTEMTIME st;
            GetSystemTime(&st);
            char idbuf[96];
            _snprintf(idbuf, sizeof(idbuf), "exp_%04u%02u%02u_%02u%02u%02u_%03llu",
                      (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
                      (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
                      (unsigned long long)(next_exp_seq_++));
            cfg.experiment_id = idbuf;
        }

        active_cfg_ = cfg;
        state_name_ = "running";
        current_phase_ = "STARTING";
        start_utc_ = UtcNowIso8601();
        end_utc_.clear();
        start_qpc_ = QpcNowTicks();
        end_qpc_ = 0;
        saved_json_file_.clear();
        saved_csv_file_.clear();

        // Pre-allocate transition buffer so zero allocations occur during EM measurement
        size_t est_transitions = 16;
        if (cfg.mode == "modulated" && (cfg.busy_ms + cfg.idle_ms) > 0) {
            est_transitions += static_cast<size_t>((cfg.duration_ms / (cfg.busy_ms + cfg.idle_ms)) * 2 + 16);
        }
        if (est_transitions > 200000) est_transitions = 200000;
        transitions_.clear();
        transitions_.reserve(est_transitions);

        for (size_t i = 0; i < worker_slots_.size(); ++i) {
            delete worker_slots_[i];
        }
        worker_slots_.clear();
        for (int i = 0; i < cfg.threads; ++i) {
            WorkerSlot* slot = new WorkerSlot();
            slot->engine = this;
            slot->index = i;
            slot->chunks = 0;
            slot->sink = 0x9E3779B97F4A7C15ULL ^ (uint64_t)(i + 1);
            if (cfg.kernel == KERNEL_MEM_STREAM || cfg.kernel == KERNEL_MIXED) {
                slot->mem_buf.resize(16384, (uint32_t)(0xA5A50000U + i)); // 64 KB private buffer
            }
            worker_slots_.push_back(slot);
        }

        ResetEvent(hCancelEvent_);
        ResetEvent(hBusyGate_);
        InterlockedExchange(&stop_workers_flag_, 0);
        InterlockedExchange(&phase_busy_flag_, 0);
        InterlockedExchange(&running_flag_, 1);

        hCoordThread_ = CreateThread(NULL, 0, CoordinatorThreadThunk, this, 0, NULL);
        if (!hCoordThread_) {
            InterlockedExchange(&running_flag_, 0);
            state_name_ = "error";
            err = "CreateThread failed for workload coordinator";
            return false;
        }
    }

    out_summary = JsonValue::MakeObject();
    out_summary.Set("experiment_id", JsonValue::MakeString(cfg.experiment_id));
    out_summary.Set("mode", JsonValue::MakeString(cfg.mode));
    out_summary.Set("kernel", JsonValue::MakeString(cfg.kernel_name));
    out_summary.Set("threads", JsonValue::MakeInt(cfg.threads));
    out_summary.Set("duration_ms", JsonValue::MakeInt(cfg.duration_ms));
    out_summary.Set("busy_ms", JsonValue::MakeInt(cfg.busy_ms));
    out_summary.Set("idle_ms", JsonValue::MakeInt(cfg.idle_ms));
    out_summary.Set("modulation_hz", JsonValue::MakeNumber(cfg.modulation_hz));
    out_summary.Set("duty_cycle", JsonValue::MakeNumber(cfg.duty_cycle));
    out_summary.Set("start_utc", JsonValue::MakeString(start_utc_));
    return true;
}

bool WorkloadEngine::CancelWorkload(JsonValue& out_summary) {
    bool was_running = IsRunning();
    if (was_running) {
        SetEvent(hCancelEvent_);
    }
    JoinActiveRunThreads();
    out_summary = GetStatusJson(false);
    out_summary.Set("was_running", JsonValue::MakeBool(was_running));
    return true;
}

uint64_t WorkloadEngine::SumWorkerChunks() const {
    uint64_t sum = 0;
    for (size_t i = 0; i < worker_slots_.size(); ++i) {
        sum += static_cast<uint64_t>(worker_slots_[i]->chunks);
    }
    return sum;
}

void WorkloadEngine::RecordTransition(const char* phase, int64_t start_qpc, double target_ms) {
    int64_t now_qpc = QpcNowTicks();
    std::string utc = UtcNowIso8601();
    double actual_ms = QpcTicksToMs(now_qpc - start_qpc);
    int64_t actual_us = QpcTicksToUs(now_qpc - start_qpc);
    int64_t target_us = static_cast<int64_t>(floor(target_ms * 1000.0 + 0.5));

    ScopedLock guard(state_lock_);
    current_phase_ = phase;
    if (transitions_.size() < 200000) {
        WorkloadTransition tr;
        tr.seq = static_cast<uint32_t>(transitions_.size());
        tr.phase = phase;
        tr.utc_timestamp = utc;
        tr.target_ms = target_ms;
        tr.actual_ms = actual_ms;
        tr.jitter_us = actual_us - target_us;
        tr.total_chunks = SumWorkerChunks();
        transitions_.push_back(tr);
    }
}

void WorkloadEngine::RunCoordinator() {
    HighResTimerPeriodGuard timer_1ms;
    // Elevate coordinator above worker threads so BUSY->IDLE transitions preempt
    // saturated cores immediately with sub-millisecond accuracy.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    int num_threads = 0;
    int64_t duration_ms = 0;
    int64_t busy_ms = 0;
    int64_t idle_ms = 0;
    std::string mode;
    {
        ScopedLock guard(state_lock_);
        num_threads = active_cfg_.threads;
        duration_ms = active_cfg_.duration_ms;
        busy_ms = active_cfg_.busy_ms;
        idle_ms = active_cfg_.idle_ms;
        mode = active_cfg_.mode;
    }

    // Spawn worker threads (initially parked on hBusyGate_)
    worker_threads_.clear();
    for (int i = 0; i < num_threads; ++i) {
        WorkerThunkArg* warg = new WorkerThunkArg();
        warg->eng = this;
        warg->idx = i;
        HANDLE hW = CreateThread(NULL, 0, WorkerThreadThunk, warg, 0, NULL);
        if (hW) {
            worker_threads_.push_back(hW);
        } else {
            delete warg;
        }
    }

    const int64_t freq = QpcFreq();
    const int64_t t0 = QpcNowTicks();
    {
        ScopedLock guard(state_lock_);
        start_qpc_ = t0;
        start_utc_ = UtcNowIso8601();
    }

    auto wait_until_ms = [&](double target_ms) -> bool {
        int64_t target_ticks = t0 + static_cast<int64_t>((target_ms / 1000.0) * static_cast<double>(freq));
        for (;;) {
            if (WaitForSingleObject(hCancelEvent_, 0) == WAIT_OBJECT_0) {
                return false;
            }
            int64_t now = QpcNowTicks();
            int64_t rem_ticks = target_ticks - now;
            if (rem_ticks <= 0) {
                return true;
            }
            double rem_ms = QpcTicksToMs(rem_ticks);
            if (rem_ms > 2.2) {
                DWORD sleep_ms = static_cast<DWORD>(rem_ms - 1.5);
                if (sleep_ms > 250) sleep_ms = 250;
                if (WaitForSingleObject(hCancelEvent_, sleep_ms) == WAIT_OBJECT_0) {
                    return false;
                }
            } else {
                SwitchToThread();
            }
        }
    };

    bool cancelled = false;
    double cursor_ms = 0.0;
    const double end_target_ms = static_cast<double>(duration_ms);

    if (mode == "continuous") {
        InterlockedExchange(&phase_busy_flag_, 1);
        SetEvent(hBusyGate_);
        RecordTransition("BUSY", t0, 0.0);

        if (!wait_until_ms(end_target_ms)) {
            cancelled = true;
        }
    } else {
        while (cursor_ms < end_target_ms) {
            // BUSY phase
            InterlockedExchange(&phase_busy_flag_, 1);
            SetEvent(hBusyGate_);
            RecordTransition("BUSY", t0, cursor_ms);

            double next_ms = cursor_ms + static_cast<double>(busy_ms);
            if (next_ms > end_target_ms) next_ms = end_target_ms;
            if (!wait_until_ms(next_ms)) {
                cancelled = true;
                break;
            }
            cursor_ms = next_ms;
            if (cursor_ms >= end_target_ms) break;

            // IDLE phase (0% CPU: reset gate so workers block in kernel WaitForMultipleObjects)
            ResetEvent(hBusyGate_);
            InterlockedExchange(&phase_busy_flag_, 0);
            RecordTransition("IDLE", t0, cursor_ms);

            next_ms = cursor_ms + static_cast<double>(idle_ms);
            if (next_ms > end_target_ms) next_ms = end_target_ms;
            if (!wait_until_ms(next_ms)) {
                cancelled = true;
                break;
            }
            cursor_ms = next_ms;
        }
    }

    // Stop and join all workers cleanly
    InterlockedExchange(&phase_busy_flag_, 0);
    InterlockedExchange(&stop_workers_flag_, 1);
    SetEvent(hBusyGate_); // Wake any parked workers so they observe stop_workers_flag_

    for (size_t i = 0; i < worker_threads_.size(); ++i) {
        WaitForSingleObject(worker_threads_[i], 3000);
        CloseHandle(worker_threads_[i]);
    }
    worker_threads_.clear();
    ResetEvent(hBusyGate_);

    int64_t t_end = QpcNowTicks();
    double actual_end_ms = QpcTicksToMs(t_end - t0);
    RecordTransition(cancelled ? "CANCELLED" : "COMPLETED", t0, cancelled ? actual_end_ms : end_target_ms);

    bool do_save = false;
    {
        ScopedLock guard(state_lock_);
        end_qpc_ = t_end;
        end_utc_ = UtcNowIso8601();
        state_name_ = cancelled ? "cancelled" : "completed";
        current_phase_ = "NONE";
        do_save = active_cfg_.save_logs_on_complete && !active_cfg_.output_dir.empty();
    }

    if (do_save) {
        SaveCompletedArtifacts();
    }

    InterlockedExchange(&running_flag_, 0);
}

void WorkloadEngine::RunWorker(int worker_index) {
    // Run compute workers at BELOW_NORMAL so they saturate 100% of available CPU
    // during BUSY phases while never starving the transition coordinator, TCP socket
    // listener, or Win32 GUI Emergency Cancel button (critical on single-core XP PCs).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    WorkerSlot* slot = NULL;
    WorkloadKernelType kernel = KERNEL_MIXED;
    {
        ScopedLock guard(state_lock_);
        if (worker_index < 0 || worker_index >= (int)worker_slots_.size()) return;
        slot = worker_slots_[worker_index];
        kernel = active_cfg_.kernel;
    }

    uint64_t acc_int = slot->sink;
    double acc_fp = 1.000001 + 0.001 * (double)(worker_index + 1);
    uint32_t* mem = slot->mem_buf.empty() ? NULL : &slot->mem_buf[0];
    const size_t mem_mask = slot->mem_buf.empty() ? 0 : (slot->mem_buf.size() - 1);
    size_t mem_idx = (size_t)(worker_index * 97) & mem_mask;

    for (;;) {
        WaitForSingleObject(hBusyGate_, INFINITE);
        if (InterlockedCompareExchange(&stop_workers_flag_, 0, 0) != 0) {
            break;
        }
        if (InterlockedCompareExchange(&phase_busy_flag_, 0, 0) == 0) {
            continue;
        }

        // Execute deterministic 2048-iteration micro-chunk (~5-15 us)
        switch (kernel) {
            case KERNEL_INT_ALU:
                for (int k = 0; k < 2048; ++k) {
                    acc_int ^= (acc_int << 13);
                    acc_int ^= (acc_int >> 7);
                    acc_int = acc_int * 6364136223846793005ULL + 1442695040888963407ULL;
                }
                break;

            case KERNEL_FP_MATH:
                for (int k = 0; k < 1024; ++k) {
                    acc_fp = acc_fp * 1.0000001192092896 - 0.0000000596046448;
                    acc_fp = (acc_fp > 2.0) ? (acc_fp * 0.5) : (acc_fp + 0.0000001);
                }
                acc_int ^= static_cast<uint64_t>(acc_fp * 1000000.0);
                break;

            case KERNEL_MEM_STREAM:
                if (mem) {
                    for (int k = 0; k < 2048; ++k) {
                        mem_idx = (mem_idx + 17) & mem_mask;
                        uint32_t v = mem[mem_idx];
                        v = (v * 1664525U) + 1013904223U;
                        mem[mem_idx] = v;
                        acc_int += v;
                    }
                }
                break;

            case KERNEL_MIXED:
            default:
                for (int k = 0; k < 1024; ++k) {
                    acc_int ^= (acc_int << 13);
                    acc_int = acc_int * 2862933555777941757ULL + 3037000493ULL;
                    acc_fp = acc_fp * 1.000000119 - 0.000000059;
                    if (acc_fp > 2.0) acc_fp *= 0.5;
                    if (mem) {
                        mem_idx = (mem_idx + 33) & mem_mask;
                        mem[mem_idx] ^= static_cast<uint32_t>(acc_int);
                    }
                }
                acc_int ^= static_cast<uint64_t>(acc_fp * 10000.0);
                break;
        }

        slot->sink = acc_int;
        slot->chunks += 1;
    }
}

void WorkloadEngine::SaveCompletedArtifacts() {
    JsonValue status_json;
    std::wstring out_dir;
    std::string exp_id;
    std::vector<WorkloadTransition> trans_copy;
    {
        ScopedLock guard(state_lock_);
        out_dir = active_cfg_.output_dir;
        exp_id = active_cfg_.experiment_id;
        trans_copy = transitions_;
    }

    std::string json_name = "workload_" + exp_id + ".json";
    std::string csv_name = "workload_" + exp_id + ".csv";
    {
        ScopedLock guard(state_lock_);
        saved_json_file_ = json_name;
        saved_csv_file_ = csv_name;
    }

    status_json = GetStatusJson(true);
    std::string json_text = SerializeJson(status_json);

    std::wstring json_path = out_dir + L"\\" + Utf8ToWide(json_name);
    HANDLE hJ = CreateFileW(json_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hJ != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hJ, json_text.data(), (DWORD)json_text.size(), &wr, NULL);
        CloseHandle(hJ);
    }

    std::string csv = "seq,phase,utc_timestamp,target_ms,actual_ms,jitter_us,total_chunks\r\n";
    for (size_t i = 0; i < trans_copy.size(); ++i) {
        const WorkloadTransition& tr = trans_copy[i];
        char row[256];
        _snprintf(row, sizeof(row), "%u,%s,%s,%.3f,%.3f,%lld,%llu\r\n",
                  (unsigned)tr.seq,
                  tr.phase.c_str(),
                  tr.utc_timestamp.c_str(),
                  tr.target_ms,
                  tr.actual_ms,
                  (long long)tr.jitter_us,
                  (unsigned long long)tr.total_chunks);
        csv += row;
    }

    std::wstring csv_path = out_dir + L"\\" + Utf8ToWide(csv_name);
    HANDLE hC = CreateFileW(csv_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hC != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(hC, csv.data(), (DWORD)csv.size(), &wr, NULL);
        CloseHandle(hC);
    }
}

JsonValue WorkloadEngine::GetStatusJson(bool include_transitions) const {
    ScopedLock guard(state_lock_);
    JsonValue obj = JsonValue::MakeObject();
    bool running = IsRunning();
    obj.Set("running", JsonValue::MakeBool(running));
    obj.Set("state", JsonValue::MakeString(state_name_));
    obj.Set("current_phase", JsonValue::MakeString(current_phase_));
    obj.Set("experiment_id", JsonValue::MakeString(active_cfg_.experiment_id));
    obj.Set("tag", JsonValue::MakeString(active_cfg_.tag));
    obj.Set("mode", JsonValue::MakeString(active_cfg_.mode));
    obj.Set("kernel", JsonValue::MakeString(active_cfg_.kernel_name));
    obj.Set("threads", JsonValue::MakeInt(active_cfg_.threads));
    obj.Set("duration_ms", JsonValue::MakeInt(active_cfg_.duration_ms));
    obj.Set("busy_ms", JsonValue::MakeInt(active_cfg_.busy_ms));
    obj.Set("idle_ms", JsonValue::MakeInt(active_cfg_.idle_ms));
    obj.Set("modulation_hz", JsonValue::MakeNumber(active_cfg_.modulation_hz));
    obj.Set("duty_cycle", JsonValue::MakeNumber(active_cfg_.duty_cycle));
    obj.Set("start_utc", start_utc_.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(start_utc_));
    obj.Set("end_utc", end_utc_.empty() ? JsonValue::MakeNull() : JsonValue::MakeString(end_utc_));

    double elapsed_ms = 0.0;
    if (start_qpc_ > 0) {
        int64_t ref_end = running ? QpcNowTicks() : (end_qpc_ > 0 ? end_qpc_ : QpcNowTicks());
        elapsed_ms = QpcTicksToMs(ref_end - start_qpc_);
    }
    double pct = (active_cfg_.duration_ms > 0)
        ? ((elapsed_ms * 100.0) / static_cast<double>(active_cfg_.duration_ms))
        : 0.0;
    if (pct > 100.0 && !running && state_name_ == "completed") pct = 100.0;

    obj.Set("elapsed_ms", JsonValue::MakeNumber(elapsed_ms));
    obj.Set("progress_percent", JsonValue::MakeNumber(pct));
    obj.Set("total_work_chunks", JsonValue::MakeInt((int64_t)SumWorkerChunks()));
    obj.Set("transition_count", JsonValue::MakeInt((int64_t)transitions_.size()));
    obj.Set("saved_json_file", saved_json_file_.empty()
        ? JsonValue::MakeNull() : JsonValue::MakeString(saved_json_file_));
    obj.Set("saved_csv_file", saved_csv_file_.empty()
        ? JsonValue::MakeNull() : JsonValue::MakeString(saved_csv_file_));

    if (include_transitions) {
        JsonValue tarr = JsonValue::MakeArray();
        for (size_t i = 0; i < transitions_.size(); ++i) {
            const WorkloadTransition& tr = transitions_[i];
            JsonValue item = JsonValue::MakeObject();
            item.Set("seq", JsonValue::MakeInt(tr.seq));
            item.Set("phase", JsonValue::MakeString(tr.phase));
            item.Set("utc_timestamp", JsonValue::MakeString(tr.utc_timestamp));
            item.Set("target_ms", JsonValue::MakeNumber(tr.target_ms));
            item.Set("actual_ms", JsonValue::MakeNumber(tr.actual_ms));
            item.Set("jitter_us", JsonValue::MakeInt(tr.jitter_us));
            item.Set("total_chunks", JsonValue::MakeInt((int64_t)tr.total_chunks));
            tarr.Push(item);
        }
        obj.Set("transitions", tarr);
    }
    return obj;
}

std::string WorkloadEngine::GetGuiStatusBanner() const {
    ScopedLock guard(state_lock_);
    if (state_name_ == "idle" || active_cfg_.experiment_id.empty()) {
        return "IDLE (No active experiment)";
    }
    char buf[256];
    if (IsRunning()) {
        double elapsed_s = (start_qpc_ > 0) ? (QpcTicksToMs(QpcNowTicks() - start_qpc_) / 1000.0) : 0.0;
        double total_s = static_cast<double>(active_cfg_.duration_ms) / 1000.0;
        if (active_cfg_.mode == "modulated") {
            _snprintf(buf, sizeof(buf),
                      "RUNNING [%s] %s | %d thr | %.3g Hz (%lldms/%lldms) | %.1fs / %.1fs",
                      current_phase_.c_str(), active_cfg_.experiment_id.c_str(),
                      active_cfg_.threads, active_cfg_.modulation_hz,
                      (long long)active_cfg_.busy_ms, (long long)active_cfg_.idle_ms,
                      elapsed_s, total_s);
        } else {
            _snprintf(buf, sizeof(buf),
                      "RUNNING [%s] %s | %d thr | CONTINUOUS (%s) | %.1fs / %.1fs",
                      current_phase_.c_str(), active_cfg_.experiment_id.c_str(),
                      active_cfg_.threads, active_cfg_.kernel_name.c_str(),
                      elapsed_s, total_s);
        }
    } else {
        double elapsed_s = (start_qpc_ > 0 && end_qpc_ >= start_qpc_)
            ? (QpcTicksToMs(end_qpc_ - start_qpc_) / 1000.0) : 0.0;
        _snprintf(buf, sizeof(buf), "%s: %s (%.2fs, %u transitions)",
                  (state_name_ == "cancelled") ? "CANCELLED" : "COMPLETED",
                  active_cfg_.experiment_id.c_str(),
                  elapsed_s,
                  (unsigned)transitions_.size());
    }
    buf[sizeof(buf) - 1] = '\0';
    return std::string(buf);
}

} // namespace emlab
