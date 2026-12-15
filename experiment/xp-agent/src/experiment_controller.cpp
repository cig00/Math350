#include "experiment_controller.h"

namespace emlab {

ExperimentController::ExperimentController(ConfigManager& cfg,
                                           SysMonitor& sys,
                                           ProcRunner& proc,
                                           WorkloadEngine& workload)
    : cfg_(cfg),
      sys_(sys),
      proc_(proc),
      workload_(workload),
      next_req_seq_(1),
      notify_hwnd_(NULL),
      last_operation_("Agent initialized"),
      last_output_("Ready for remote experimental commands.") {}

void ExperimentController::SetNotifyHwnd(HWND hwnd) {
    ScopedLock guard(log_lock_);
    notify_hwnd_ = hwnd;
}

void ExperimentController::AppendActivityLog(const std::string& source,
                                             const std::string& op,
                                             const std::string& status,
                                             const std::string& summary) {
    HWND hwnd_to_ping = NULL;
    {
        ScopedLock guard(log_lock_);
        ActivityLogEntry e;
        e.timestamp = UtcNowIso8601();
        e.source = source;
        e.operation = op;
        e.status = status;
        e.summary = summary;
        if (logs_.size() >= 200) {
            logs_.erase(logs_.begin());
        }
        logs_.push_back(e);
        hwnd_to_ping = notify_hwnd_;
    }
    if (hwnd_to_ping && IsWindow(hwnd_to_ping)) {
        PostMessageW(hwnd_to_ping, WM_EMLAB_REFRESH, 0, 0);
    }
}

void ExperimentController::NotifyGui(const std::string& last_op,
                                     const std::string& last_out,
                                     const std::string& client_addr) {
    HWND hwnd_to_ping = NULL;
    {
        ScopedLock guard(log_lock_);
        last_operation_ = last_op;
        last_output_ = last_out;
        if (!client_addr.empty()) {
            last_client_ = client_addr;
        }
        hwnd_to_ping = notify_hwnd_;
    }
    if (hwnd_to_ping && IsWindow(hwnd_to_ping)) {
        PostMessageW(hwnd_to_ping, WM_EMLAB_REFRESH, 0, 0);
    }
}

GuiTelemetrySnapshot ExperimentController::GetGuiSnapshot() const {
    ScopedLock guard(log_lock_);
    GuiTelemetrySnapshot snap;
    snap.last_operation = last_operation_;
    snap.last_output = last_output_;
    snap.last_client = last_client_;
    snap.recent_logs = logs_;
    return snap;
}

JsonValue ExperimentController::EmergencyStopAll(const std::string& triggered_by) {
    JsonValue wl_sum;
    workload_.CancelWorkload(wl_sum);
    int stopped_progs = proc_.StopAllManagedPrograms();

    char msg[192];
    _snprintf(msg, sizeof(msg),
              "Emergency stop executed (%s): workload_cancelled=%s, programs_stopped=%d",
              triggered_by.c_str(),
              wl_sum.GetBool("was_running") ? "true" : "false",
              stopped_progs);
    AppendActivityLog(triggered_by, "emergency_stop", "ok", msg);
    NotifyGui("emergency_stop (" + triggered_by + ")", msg, triggered_by);

    JsonValue out = JsonValue::MakeObject();
    out.Set("workload", wl_sum);
    out.Set("stopped_programs_count", JsonValue::MakeInt(stopped_progs));
    out.Set("message", JsonValue::MakeString(msg));
    return out;
}

bool ExperimentController::HandleFileList(JsonValue& data_out, std::string& err) {
    std::wstring exp_dir = cfg_.GetExperimentDirW();
    std::wstring pattern = exp_dir + L"\\*";

    WIN32_FIND_DATAW fd;
    memset(&fd, 0, sizeof(fd));
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    JsonValue files = JsonValue::MakeArray();

    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                continue;
            }
            uint64_t fsize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) |
                             static_cast<uint64_t>(fd.nFileSizeLow);
            SYSTEMTIME st_utc;
            FileTimeToSystemTime(&fd.ftLastWriteTime, &st_utc);
            char tbuf[64];
            _snprintf(tbuf, sizeof(tbuf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                      (unsigned)st_utc.wYear, (unsigned)st_utc.wMonth, (unsigned)st_utc.wDay,
                      (unsigned)st_utc.wHour, (unsigned)st_utc.wMinute, (unsigned)st_utc.wSecond);

            JsonValue f = JsonValue::MakeObject();
            f.Set("filename", JsonValue::MakeString(WideToUtf8(fd.cFileName)));
            f.Set("size_bytes", JsonValue::MakeInt((int64_t)fsize));
            f.Set("modified_utc", JsonValue::MakeString(tbuf));
            files.Push(f);
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    data_out = JsonValue::MakeObject();
    data_out.Set("experiment_dir", JsonValue::MakeString(WideToUtf8(exp_dir)));
    data_out.Set("files", files);
    (void)err;
    return true;
}

bool ExperimentController::HandleFileUpload(const JsonValue& params,
                                            JsonValue& data_out,
                                            std::string& err) {
    std::string fname = params.GetString("filename");
    std::wstring full_path;
    if (!cfg_.ResolveExperimentFile(fname, full_path, err)) {
        return false;
    }

    std::vector<unsigned char> raw_bytes;
    if (params.HasKey("content_base64")) {
        std::string b64 = params.GetString("content_base64");
        if (!Base64Decode(b64, raw_bytes)) {
            err = "Invalid Base64 in content_base64";
            return false;
        }
    } else if (params.HasKey("content")) {
        std::string txt = params.GetString("content");
        raw_bytes.assign(txt.begin(), txt.end());
    } else {
        err = "upload_file requires either 'content' (UTF-8 string) or 'content_base64'";
        return false;
    }

    if (raw_bytes.size() > 16 * 1024 * 1024) {
        err = "File exceeds 16 MB transfer limit";
        return false;
    }

    HANDLE hFile = CreateFileW(full_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        err = "CreateFileW failed while writing '" + fname + "'";
        return false;
    }
    DWORD written = 0;
    BOOL ok = TRUE;
    if (!raw_bytes.empty()) {
        ok = WriteFile(hFile, &raw_bytes[0], (DWORD)raw_bytes.size(), &written, NULL);
    }
    CloseHandle(hFile);
    if (!ok || written != (DWORD)raw_bytes.size()) {
        err = "WriteFile incomplete for '" + fname + "'";
        return false;
    }

    data_out = JsonValue::MakeObject();
    data_out.Set("filename", JsonValue::MakeString(fname));
    data_out.Set("full_path", JsonValue::MakeString(WideToUtf8(full_path)));
    data_out.Set("bytes_written", JsonValue::MakeInt((int64_t)written));
    return true;
}

bool ExperimentController::HandleFileDownload(const JsonValue& params,
                                              JsonValue& data_out,
                                              std::string& stdout_out,
                                              std::string& err) {
    std::string fname = params.GetString("filename");
    std::wstring full_path;
    if (!cfg_.ResolveExperimentFile(fname, full_path, err)) {
        return false;
    }

    HANDLE hFile = CreateFileW(full_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        err = "File not found in experiment_dir: '" + fname + "'";
        return false;
    }

    DWORD size = GetFileSize(hFile, NULL);
    if (size == INVALID_FILE_SIZE || size > 16 * 1024 * 1024) {
        CloseHandle(hFile);
        err = "Invalid or oversized file (> 16 MB)";
        return false;
    }

    std::vector<unsigned char> buf;
    DWORD read_bytes = 0;
    if (size > 0) {
        buf.resize(size);
        if (!ReadFile(hFile, &buf[0], size, &read_bytes, NULL)) {
            CloseHandle(hFile);
            err = "ReadFile failed for '" + fname + "'";
            return false;
        }
        buf.resize(read_bytes);
    }
    CloseHandle(hFile);

    bool as_b64 = params.GetBool("as_base64", false);
    bool looks_text = true;
    for (size_t i = 0; i < buf.size(); ++i) {
        if (buf[i] == 0) { looks_text = false; break; }
    }

    data_out = JsonValue::MakeObject();
    data_out.Set("filename", JsonValue::MakeString(fname));
    data_out.Set("size_bytes", JsonValue::MakeInt((int64_t)buf.size()));
    data_out.Set("content_base64", JsonValue::MakeString(
        buf.empty() ? "" : Base64Encode(&buf[0], buf.size())));

    if (!as_b64 && looks_text) {
        std::string txt(buf.begin(), buf.end());
        data_out.Set("content", JsonValue::MakeString(txt));
        stdout_out = (txt.size() <= 4096) ? txt : (txt.substr(0, 4096) + "\n...[truncated]...");
    } else {
        data_out.Set("content", JsonValue::MakeNull());
    }
    return true;
}

bool ExperimentController::HandleFileDelete(const JsonValue& params,
                                            JsonValue& data_out,
                                            std::string& err) {
    std::string fname = params.GetString("filename");
    std::wstring full_path;
    if (!cfg_.ResolveExperimentFile(fname, full_path, err)) {
        return false;
    }
    if (!DeleteFileW(full_path.c_str())) {
        err = "DeleteFileW failed for '" + fname + "'";
        return false;
    }
    data_out = JsonValue::MakeObject();
    data_out.Set("filename", JsonValue::MakeString(fname));
    data_out.Set("deleted", JsonValue::MakeBool(true));
    return true;
}

JsonValue ExperimentController::HandleRequestJson(const JsonValue& req,
                                                  const std::string& client_addr) {
    std::string start_ts = UtcNowIso8601();
    int64_t t0 = QpcNowTicks();

    std::string req_id = req.GetString("request_id");
    if (req_id.empty()) {
        ScopedLock guard(log_lock_);
        char rbuf[64];
        _snprintf(rbuf, sizeof(rbuf), "req-%06llu", (unsigned long long)(next_req_seq_++));
        req_id = rbuf;
    }

    std::string op = req.GetString("operation");
    if (op.empty()) op = req.GetString("op");

    const JsonValue* params_ptr = req.Get("params");
    const JsonValue& params = (params_ptr && params_ptr->type == JSON_OBJECT) ? (*params_ptr) : req;

    std::string status = "ok";
    std::string stdout_text;
    std::string stderr_text;
    bool has_exit_code = false;
    int exit_code = 0;
    JsonValue data = JsonValue::MakeObject();

    if (op == "ping" || op == "health") {
        data.Set("agent", JsonValue::MakeString("EMLabAgent"));
        data.Set("version", JsonValue::MakeString(EMLAB_AGENT_VERSION));
        data.Set("port", JsonValue::MakeInt(cfg_.GetPort()));
        data.Set("ipv4", JsonValue::MakeString(sys_.GetPrimaryIpDisplay()));
        data.Set("workload_running", JsonValue::MakeBool(workload_.IsRunning()));
        data.Set("workload_banner", JsonValue::MakeString(workload_.GetGuiStatusBanner()));
        stdout_text = "pong";
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "get_system_info") {
        data = sys_.GetSystemAndCpuInfoJson();
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "get_metrics") {
        data = sys_.GetMetricsJson();
        data.Set("workload_running", JsonValue::MakeBool(workload_.IsRunning()));
        data.Set("workload_phase", workload_.GetStatusJson(false).Get("current_phase")
            ? *workload_.GetStatusJson(false).Get("current_phase")
            : JsonValue::MakeString("NONE"));
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "list_processes") {
        JsonValue procs = sys_.ListProcessesJson();
        data.Set("count", JsonValue::MakeInt((int64_t)procs.arr_val.size()));
        data.Set("processes", procs);
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "list_config") {
        AgentConfig snap = cfg_.GetSnapshot();
        data.Set("port", JsonValue::MakeInt(snap.port));
        data.Set("bind_address", JsonValue::MakeString(snap.bind_address));
        data.Set("config_path", JsonValue::MakeString(WideToUtf8(snap.config_path)));
        data.Set("experiment_dir", JsonValue::MakeString(WideToUtf8(snap.experiment_dir)));
        data.Set("quiet_during_experiment", JsonValue::MakeBool(snap.quiet_during_experiment));
        data.Set("broker_enabled", JsonValue::MakeBool(snap.broker_enabled));
        data.Set("broker_host", JsonValue::MakeString(snap.broker_host));
        data.Set("broker_port", JsonValue::MakeInt(snap.broker_port));
        data.Set("broker_agent_id", JsonValue::MakeString(snap.broker_agent_id));
        data.Set("broker_poll_ms", JsonValue::MakeInt(snap.broker_poll_ms));

        JsonValue diag_obj = JsonValue::MakeObject();
        for (std::map<std::string, std::string>::const_iterator it = snap.approved_diagnostics.begin();
             it != snap.approved_diagnostics.end(); ++it) {
            diag_obj.Set(it->first, JsonValue::MakeString(it->second));
        }
        data.Set("approved_diagnostics", diag_obj);

        JsonValue prog_obj = JsonValue::MakeObject();
        for (std::map<std::string, std::string>::const_iterator it = snap.approved_programs.begin();
             it != snap.approved_programs.end(); ++it) {
            prog_obj.Set(it->first, JsonValue::MakeString(it->second));
        }
        data.Set("approved_programs", prog_obj);
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "reload_config") {
        std::string err;
        if (cfg_.Reload(err)) {
            stdout_text = "Configuration reloaded successfully.";
            has_exit_code = true;
            exit_code = 0;
        } else {
            status = "error";
            stderr_text = err;
            has_exit_code = true;
            exit_code = 1;
        }
    } else if (op == "run_diagnostic") {
        std::string diag_name = params.GetString("name");
        uint32_t timeout_ms = static_cast<uint32_t>(params.GetInt("timeout_ms", 15000));
        std::string cmd_line;
        if (!cfg_.LookupDiagnostic(diag_name, cmd_line)) {
            status = "error";
            stderr_text = "Diagnostic '" + diag_name + "' is not in approved [diagnostics] list (see emlab_config.ini)";
            has_exit_code = true;
            exit_code = 126;
        } else {
            CommandExecResult r = proc_.RunCommandCapture(cmd_line, cfg_.GetExperimentDirW(), timeout_ms);
            start_ts = r.start_timestamp;
            stdout_text = r.stdout_text;
            stderr_text = r.stderr_text;
            has_exit_code = true;
            exit_code = r.exit_code;
            if (!r.launched) status = "error";
            else if (r.timed_out) status = "timeout";
            else status = (r.exit_code == 0) ? "ok" : "error";

            data.Set("diagnostic_name", JsonValue::MakeString(diag_name));
            data.Set("command_line", JsonValue::MakeString(cmd_line));
            data.Set("timed_out", JsonValue::MakeBool(r.timed_out));
        }
    } else if (op == "start_program") {
        std::string alias = params.GetString("name");
        std::string extra_args = params.GetString("args");
        std::string base_cmd;
        if (!cfg_.LookupProgram(alias, base_cmd)) {
            status = "error";
            stderr_text = "Program '" + alias + "' is not registered in [programs] (see emlab_config.ini)";
            has_exit_code = true;
            exit_code = 126;
        } else {
            std::string err;
            if (proc_.StartManagedProgram(alias, base_cmd, extra_args, cfg_.GetExperimentDirW(), data, err)) {
                stdout_text = "Started program '" + alias + "' (" + data.GetString("instance_id") + ")";
                has_exit_code = true;
                exit_code = 0;
            } else {
                status = "error";
                stderr_text = err;
                has_exit_code = true;
                exit_code = 1;
            }
        }
    } else if (op == "stop_program") {
        std::string target = params.GetString("target");
        if (target.empty()) target = params.GetString("instance_id");
        if (target.empty()) target = params.GetString("name");
        if (target.empty()) {
            status = "error";
            stderr_text = "stop_program requires 'target', 'instance_id', or 'name'";
        } else {
            std::string err;
            if (proc_.StopManagedProgram(target, data, err)) {
                stdout_text = "Stopped matching program(s) for '" + target + "'";
                has_exit_code = true;
                exit_code = 0;
            } else {
                status = "error";
                stderr_text = err;
                has_exit_code = true;
                exit_code = 1;
            }
        }
    } else if (op == "list_programs") {
        data.Set("programs", proc_.ListManagedProgramsJson());
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "start_workload") {
        WorkloadConfig wcfg;
        wcfg.experiment_id = params.GetString("experiment_id");
        wcfg.tag = params.GetString("tag");
        wcfg.mode = params.GetString("mode", "modulated");
        wcfg.kernel_name = params.GetString("kernel", "mixed");
        wcfg.threads = static_cast<int>(params.GetInt("threads", 0));

        if (params.HasKey("duration_ms")) {
            wcfg.duration_ms = params.GetInt("duration_ms", 10000);
        } else if (params.HasKey("duration_sec")) {
            wcfg.duration_ms = static_cast<int64_t>(params.GetNumber("duration_sec", 10.0) * 1000.0 + 0.5);
        } else {
            wcfg.duration_ms = 10000;
        }

        wcfg.busy_ms = params.GetInt("busy_ms", 0);
        wcfg.idle_ms = params.GetInt("idle_ms", 0);
        if (params.HasKey("busy_sec") && wcfg.busy_ms <= 0) {
            wcfg.busy_ms = static_cast<int64_t>(params.GetNumber("busy_sec", 0.0) * 1000.0 + 0.5);
        }
        if (params.HasKey("idle_sec") && wcfg.idle_ms <= 0) {
            wcfg.idle_ms = static_cast<int64_t>(params.GetNumber("idle_sec", 0.0) * 1000.0 + 0.5);
        }
        wcfg.modulation_hz = params.GetNumber("modulation_hz", 0.0);
        wcfg.duty_cycle = params.GetNumber("duty_cycle", 0.5);
        wcfg.save_logs_on_complete = params.GetBool("save_logs", true);
        wcfg.output_dir = cfg_.GetExperimentDirW();

        // If neither modulation_hz nor busy/idle was supplied and mode wasn't explicitly set, default intelligently
        if (!params.HasKey("mode") && wcfg.busy_ms <= 0 && wcfg.idle_ms <= 0 && wcfg.modulation_hz <= 0.0) {
            wcfg.mode = "continuous";
        }

        std::string err;
        if (workload_.StartWorkload(wcfg, data, err)) {
            stdout_text = "Workload started: " + data.GetString("experiment_id");
            has_exit_code = true;
            exit_code = 0;
        } else {
            status = "error";
            stderr_text = err;
            has_exit_code = true;
            exit_code = 1;
        }
    } else if (op == "get_workload_status") {
        bool inc_tr = params.GetBool("include_transitions", true);
        data = workload_.GetStatusJson(inc_tr);
        stdout_text = workload_.GetGuiStatusBanner();
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "cancel_workload") {
        workload_.CancelWorkload(data);
        status = "ok";
        stdout_text = "Workload cancelled (or already idle).";
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "emergency_stop") {
        data = EmergencyStopAll("remote:" + client_addr);
        stdout_text = data.GetString("message");
        has_exit_code = true;
        exit_code = 0;
    } else if (op == "list_files") {
        std::string err;
        if (!HandleFileList(data, err)) {
            status = "error";
            stderr_text = err;
        }
        has_exit_code = true;
        exit_code = (status == "ok") ? 0 : 1;
    } else if (op == "upload_file") {
        std::string err;
        if (HandleFileUpload(params, data, err)) {
            stdout_text = "Uploaded '" + data.GetString("filename") + "'";
            has_exit_code = true;
            exit_code = 0;
        } else {
            status = "error";
            stderr_text = err;
            has_exit_code = true;
            exit_code = 1;
        }
    } else if (op == "download_file") {
        std::string err;
        if (HandleFileDownload(params, data, stdout_text, err)) {
            has_exit_code = true;
            exit_code = 0;
        } else {
            status = "error";
            stderr_text = err;
            has_exit_code = true;
            exit_code = 1;
        }
    } else if (op == "delete_file") {
        std::string err;
        if (HandleFileDelete(params, data, err)) {
            stdout_text = "Deleted '" + data.GetString("filename") + "'";
            has_exit_code = true;
            exit_code = 0;
        } else {
            status = "error";
            stderr_text = err;
            has_exit_code = true;
            exit_code = 1;
        }
    } else if (op == "get_logs") {
        GuiTelemetrySnapshot snap = GetGuiSnapshot();
        JsonValue larr = JsonValue::MakeArray();
        for (size_t i = 0; i < snap.recent_logs.size(); ++i) {
            const ActivityLogEntry& le = snap.recent_logs[i];
            JsonValue item = JsonValue::MakeObject();
            item.Set("timestamp", JsonValue::MakeString(le.timestamp));
            item.Set("source", JsonValue::MakeString(le.source));
            item.Set("operation", JsonValue::MakeString(le.operation));
            item.Set("status", JsonValue::MakeString(le.status));
            item.Set("summary", JsonValue::MakeString(le.summary));
            larr.Push(item);
        }
        data.Set("logs", larr);
        has_exit_code = true;
        exit_code = 0;
    } else {
        status = "error";
        stderr_text = "Unknown operation: '" + op + "'";
        has_exit_code = true;
        exit_code = 2;
    }

    std::string end_ts = UtcNowIso8601();
    double dur_ms = QpcTicksToMs(QpcNowTicks() - t0);

    // Log non-polling operations (skip noisy status polls during active quiet measurements)
    bool quiet_poll = workload_.IsRunning() && cfg_.GetSnapshot().quiet_during_experiment &&
                      (op == "get_workload_status" || op == "get_metrics" || op == "ping" || op == "health");
    if (!quiet_poll) {
        std::string op_label = op + " [" + req_id + "] <- " + (client_addr.empty() ? "local" : client_addr);
        std::string disp_out = !stderr_text.empty()
            ? ("[STDERR] " + stderr_text + (stdout_text.empty() ? "" : ("\r\n[STDOUT] " + stdout_text)))
            : (!stdout_text.empty() ? stdout_text : SerializeJson(data));
        if (disp_out.size() > 4096) {
            disp_out = disp_out.substr(0, 4096) + "\r\n...[truncated]...";
        }
        AppendActivityLog(client_addr.empty() ? "local" : client_addr, op, status, req_id);
        NotifyGui(op_label, disp_out, client_addr);
    }

    JsonValue resp = JsonValue::MakeObject();
    resp.Set("request_id", JsonValue::MakeString(req_id));
    resp.Set("operation", JsonValue::MakeString(op));
    resp.Set("status", JsonValue::MakeString(status));
    resp.Set("stdout", JsonValue::MakeString(stdout_text));
    resp.Set("stderr", JsonValue::MakeString(stderr_text));
    resp.Set("exit_code", has_exit_code ? JsonValue::MakeInt(exit_code) : JsonValue::MakeNull());
    resp.Set("start_timestamp", JsonValue::MakeString(start_ts));
    resp.Set("completion_timestamp", JsonValue::MakeString(end_ts));
    resp.Set("duration_ms", JsonValue::MakeNumber(dur_ms));
    resp.Set("data", data);
    return resp;
}

std::string ExperimentController::HandleRawJsonString(const std::string& raw_json,
                                                      const std::string& client_addr) {
    JsonValue req;
    std::string parse_err;
    if (!ParseJson(raw_json, req, parse_err) || req.type != JSON_OBJECT) {
        std::string now = UtcNowIso8601();
        JsonValue resp = JsonValue::MakeObject();
        resp.Set("request_id", JsonValue::MakeString("req-parse-error"));
        resp.Set("operation", JsonValue::MakeString("invalid_json"));
        resp.Set("status", JsonValue::MakeString("error"));
        resp.Set("stdout", JsonValue::MakeString(""));
        resp.Set("stderr", JsonValue::MakeString("JSON parse error: " + parse_err));
        resp.Set("exit_code", JsonValue::MakeInt(400));
        resp.Set("start_timestamp", JsonValue::MakeString(now));
        resp.Set("completion_timestamp", JsonValue::MakeString(now));
        resp.Set("duration_ms", JsonValue::MakeNumber(0.0));
        resp.Set("data", JsonValue::MakeObject());
        return SerializeJson(resp);
    }
    JsonValue resp = HandleRequestJson(req, client_addr);
    return SerializeJson(resp);
}

} // namespace emlab
