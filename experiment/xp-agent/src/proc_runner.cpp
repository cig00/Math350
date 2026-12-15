#include "proc_runner.h"
#include <tlhelp32.h>

namespace emlab {

namespace {

static const size_t kMaxCaptureBytes = 512 * 1024;

struct PipeReadCtx {
    HANDLE hPipe;
    std::string buffer;
};

DWORD WINAPI PipeReaderThreadProc(LPVOID param) {
    PipeReadCtx* ctx = static_cast<PipeReadCtx*>(param);
    char chunk[4096];
    DWORD bytes_read = 0;
    while (ReadFile(ctx->hPipe, chunk, sizeof(chunk), &bytes_read, NULL) && bytes_read > 0) {
        if (ctx->buffer.size() < kMaxCaptureBytes) {
            size_t remain = kMaxCaptureBytes - ctx->buffer.size();
            size_t to_add = (bytes_read < remain) ? bytes_read : remain;
            ctx->buffer.append(chunk, to_add);
            if (to_add < bytes_read) {
                ctx->buffer.append("\n...[output truncated at 512 KB]...\n");
            }
        }
    }
    return 0;
}

struct CloseWinCtx {
    DWORD target_pid;
    int count;
};

BOOL CALLBACK CloseWindowsByPidProc(HWND hwnd, LPARAM lParam) {
    CloseWinCtx* ctx = reinterpret_cast<CloseWinCtx*>(lParam);
    DWORD win_pid = 0;
    GetWindowThreadProcessId(hwnd, &win_pid);
    if (win_pid == ctx->target_pid) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        ctx->count++;
    }
    return TRUE;
}

void TerminateProcessTree(DWORD root_pid, HANDLE hRootProcess, UINT exit_code) {
    // Snapshot all processes via XP-native Toolhelp32 so child processes (e.g. spawned by cmd.exe)
    // are terminated too and do not hold inherited stdout/stderr pipes open.
    std::vector<DWORD> to_kill;
    to_kill.push_back(root_pid);

    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        struct ProcPair { DWORD pid; DWORD ppid; };
        std::vector<ProcPair> all;
        PROCESSENTRY32W pe;
        memset(&pe, 0, sizeof(pe));
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(hSnap, &pe)) {
            do {
                ProcPair pp = { pe.th32ProcessID, pe.th32ParentProcessID };
                all.push_back(pp);
            } while (Process32NextW(hSnap, &pe));
        }
        CloseHandle(hSnap);

        // Breadth-first expansion of descendants
        for (size_t idx = 0; idx < to_kill.size(); ++idx) {
            DWORD cur = to_kill[idx];
            for (size_t j = 0; j < all.size(); ++j) {
                if (all[j].ppid == cur && all[j].pid != 0 && all[j].pid != root_pid) {
                    bool seen = false;
                    for (size_t k = 0; k < to_kill.size(); ++k) {
                        if (to_kill[k] == all[j].pid) { seen = true; break; }
                    }
                    if (!seen) to_kill.push_back(all[j].pid);
                }
            }
        }
    }

    // Terminate descendants leaf-first, then root
    for (size_t i = to_kill.size(); i > 1; --i) {
        DWORD cpid = to_kill[i - 1];
        HANDLE hChild = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, cpid);
        if (hChild) {
            TerminateProcess(hChild, exit_code);
            WaitForSingleObject(hChild, 250);
            CloseHandle(hChild);
        }
    }
    if (hRootProcess) {
        TerminateProcess(hRootProcess, exit_code);
        WaitForSingleObject(hRootProcess, 500);
    }
}

} // namespace

ProcRunner::ProcRunner() : next_seq_(1) {}

ProcRunner::~ProcRunner() {
    StopAllManagedPrograms();
    ScopedLock guard(lock_);
    for (size_t i = 0; i < programs_.size(); ++i) {
        if (programs_[i].hProcess) {
            CloseHandle(programs_[i].hProcess);
            programs_[i].hProcess = NULL;
        }
    }
}

bool ProcRunner::HasUnsafeShellChars(const std::string& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '&' || c == '|' || c == ';' || c == '>' || c == '<' ||
            c == '`' || c == '\r' || c == '\n') {
            return true;
        }
    }
    return false;
}

CommandExecResult ProcRunner::RunCommandCapture(const std::string& command_utf8,
                                                const std::wstring& working_dir,
                                                uint32_t timeout_ms) {
    CommandExecResult res;
    res.command_line = command_utf8;
    res.start_timestamp = UtcNowIso8601();
    int64_t t0 = QpcNowTicks();

    if (timeout_ms < 100) timeout_ms = 100;
    if (timeout_ms > 120000) timeout_ms = 120000;

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hOutRead = NULL, hOutWrite = NULL;
    HANDLE hErrRead = NULL, hErrWrite = NULL;
    if (!CreatePipe(&hOutRead, &hOutWrite, &sa, 0)) {
        res.stderr_text = "CreatePipe(stdout) failed";
        res.completion_timestamp = UtcNowIso8601();
        res.duration_ms = QpcTicksToMs(QpcNowTicks() - t0);
        return res;
    }
    if (!CreatePipe(&hErrRead, &hErrWrite, &sa, 0)) {
        CloseHandle(hOutRead);
        CloseHandle(hOutWrite);
        res.stderr_text = "CreatePipe(stderr) failed";
        res.completion_timestamp = UtcNowIso8601();
        res.duration_ms = QpcTicksToMs(QpcNowTicks() - t0);
        return res;
    }

    SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNulIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = (hNulIn != INVALID_HANDLE_VALUE) ? hNulIn : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hOutWrite;
    si.hStdError = hErrWrite;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    std::wstring wcmd = Utf8ToWide(command_utf8);
    std::vector<wchar_t> cmd_buf(wcmd.begin(), wcmd.end());
    cmd_buf.push_back(L'\0');

    const wchar_t* cwd_ptr = working_dir.empty() ? NULL : working_dir.c_str();
    BOOL ok = CreateProcessW(NULL, &cmd_buf[0], NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, cwd_ptr, &si, &pi);

    CloseHandle(hOutWrite);
    CloseHandle(hErrWrite);
    if (hNulIn != INVALID_HANDLE_VALUE) CloseHandle(hNulIn);

    if (!ok) {
        DWORD err_code = GetLastError();
        CloseHandle(hOutRead);
        CloseHandle(hErrRead);
        char ebuf[128];
        _snprintf(ebuf, sizeof(ebuf), "CreateProcessW failed with Win32 error %lu", (unsigned long)err_code);
        res.stderr_text = ebuf;
        res.completion_timestamp = UtcNowIso8601();
        res.duration_ms = QpcTicksToMs(QpcNowTicks() - t0);
        return res;
    }

    res.launched = true;

    PipeReadCtx out_ctx; out_ctx.hPipe = hOutRead;
    PipeReadCtx err_ctx; err_ctx.hPipe = hErrRead;
    HANDLE hThreadOut = CreateThread(NULL, 0, PipeReaderThreadProc, &out_ctx, 0, NULL);
    HANDLE hThreadErr = CreateThread(NULL, 0, PipeReaderThreadProc, &err_ctx, 0, NULL);

    DWORD wait_rc = WaitForSingleObject(pi.hProcess, timeout_ms);
    if (wait_rc == WAIT_TIMEOUT) {
        res.timed_out = true;
        TerminateProcessTree(pi.dwProcessId, pi.hProcess, 124);
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(pi.hProcess, &exit_code)) {
        res.exit_code = static_cast<int>(exit_code);
    }

    if (hThreadOut) {
        WaitForSingleObject(hThreadOut, 2000);
        CloseHandle(hThreadOut);
    }
    if (hThreadErr) {
        WaitForSingleObject(hThreadErr, 2000);
        CloseHandle(hThreadErr);
    }

    CloseHandle(hOutRead);
    CloseHandle(hErrRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    res.stdout_text = out_ctx.buffer;
    res.stderr_text = err_ctx.buffer;
    if (res.timed_out) {
        if (!res.stderr_text.empty()) res.stderr_text += "\n";
        res.stderr_text += "Process timed out and was terminated.";
    }
    res.completion_timestamp = UtcNowIso8601();
    res.duration_ms = QpcTicksToMs(QpcNowTicks() - t0);
    return res;
}

void ProcRunner::RefreshEntryStateLocked(ManagedProgramEntry& e) {
    if (!e.exited && e.hProcess != NULL) {
        DWORD w = WaitForSingleObject(e.hProcess, 0);
        if (w == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(e.hProcess, &code);
            e.exit_code = code;
            e.exited = true;
            if (e.stop_timestamp.empty()) {
                e.stop_timestamp = UtcNowIso8601();
            }
            CloseHandle(e.hProcess);
            e.hProcess = NULL;
        }
    }
}

bool ProcRunner::StartManagedProgram(const std::string& alias,
                                     const std::string& base_cmd_utf8,
                                     const std::string& extra_args_utf8,
                                     const std::wstring& working_dir,
                                     JsonValue& out_info,
                                     std::string& err) {
    if (!extra_args_utf8.empty() && HasUnsafeShellChars(extra_args_utf8)) {
        err = "Rejected unsafe shell metacharacters in extra_args";
        return false;
    }

    std::string full_cmd = base_cmd_utf8;
    if (!extra_args_utf8.empty()) {
        full_cmd += " " + extra_args_utf8;
    }

    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    std::wstring wcmd = Utf8ToWide(full_cmd);
    std::vector<wchar_t> cmd_buf(wcmd.begin(), wcmd.end());
    cmd_buf.push_back(L'\0');

    const wchar_t* cwd_ptr = working_dir.empty() ? NULL : working_dir.c_str();
    BOOL ok = CreateProcessW(NULL, &cmd_buf[0], NULL, NULL, FALSE,
                             CREATE_NEW_PROCESS_GROUP, NULL, cwd_ptr, &si, &pi);
    if (!ok) {
        DWORD code = GetLastError();
        char buf[128];
        _snprintf(buf, sizeof(buf), "CreateProcessW failed (Win32 error %lu)", (unsigned long)code);
        err = buf;
        return false;
    }
    CloseHandle(pi.hThread);

    ScopedLock guard(lock_);
    char id_buf[64];
    _snprintf(id_buf, sizeof(id_buf), "prog-%04llu", (unsigned long long)(next_seq_++));

    ManagedProgramEntry entry;
    entry.instance_id = id_buf;
    entry.alias = alias;
    entry.command_line = full_cmd;
    entry.pid = pi.dwProcessId;
    entry.hProcess = pi.hProcess;
    entry.start_timestamp = UtcNowIso8601();
    entry.exited = false;
    entry.exit_code = 0;

    // Keep history bounded to 64 entries (prune oldest exited entries)
    if (programs_.size() >= 64) {
        for (size_t i = 0; i < programs_.size(); ++i) {
            RefreshEntryStateLocked(programs_[i]);
            if (programs_[i].exited) {
                programs_.erase(programs_.begin() + i);
                break;
            }
        }
    }
    programs_.push_back(entry);

    out_info = JsonValue::MakeObject();
    out_info.Set("instance_id", JsonValue::MakeString(entry.instance_id));
    out_info.Set("name", JsonValue::MakeString(entry.alias));
    out_info.Set("pid", JsonValue::MakeInt(entry.pid));
    out_info.Set("command_line", JsonValue::MakeString(entry.command_line));
    out_info.Set("start_timestamp", JsonValue::MakeString(entry.start_timestamp));
    out_info.Set("running", JsonValue::MakeBool(true));
    return true;
}

bool ProcRunner::StopManagedProgram(const std::string& target_id_or_alias,
                                    JsonValue& out_info,
                                    std::string& err) {
    ScopedLock guard(lock_);
    int stopped_count = 0;
    JsonValue stopped_arr = JsonValue::MakeArray();

    for (size_t i = 0; i < programs_.size(); ++i) {
        ManagedProgramEntry& e = programs_[i];
        RefreshEntryStateLocked(e);
        if (e.exited) continue;

        char pid_str[32];
        _snprintf(pid_str, sizeof(pid_str), "%lu", (unsigned long)e.pid);

        bool match = (target_id_or_alias == "all" ||
                      e.instance_id == target_id_or_alias ||
                      e.alias == target_id_or_alias ||
                      target_id_or_alias == pid_str);
        if (!match) continue;

        CloseWinCtx cctx;
        cctx.target_pid = e.pid;
        cctx.count = 0;
        EnumWindows(CloseWindowsByPidProc, reinterpret_cast<LPARAM>(&cctx));

        DWORD w = WaitForSingleObject(e.hProcess, (cctx.count > 0) ? 500 : 50);
        if (w != WAIT_OBJECT_0) {
            TerminateProcessTree(e.pid, e.hProcess, 1);
        }
        DWORD code = 0;
        GetExitCodeProcess(e.hProcess, &code);
        e.exit_code = code;
        e.exited = true;
        e.stop_timestamp = UtcNowIso8601();
        CloseHandle(e.hProcess);
        e.hProcess = NULL;

        JsonValue item = JsonValue::MakeObject();
        item.Set("instance_id", JsonValue::MakeString(e.instance_id));
        item.Set("name", JsonValue::MakeString(e.alias));
        item.Set("pid", JsonValue::MakeInt(e.pid));
        item.Set("exit_code", JsonValue::MakeInt(e.exit_code));
        item.Set("stop_timestamp", JsonValue::MakeString(e.stop_timestamp));
        stopped_arr.Push(item);
        stopped_count++;

        if (target_id_or_alias != "all" && e.instance_id == target_id_or_alias) {
            break;
        }
    }

    if (stopped_count == 0 && target_id_or_alias != "all") {
        err = "No running managed program matched '" + target_id_or_alias + "'";
        return false;
    }

    out_info = JsonValue::MakeObject();
    out_info.Set("stopped_count", JsonValue::MakeInt(stopped_count));
    out_info.Set("stopped", stopped_arr);
    return true;
}

int ProcRunner::StopAllManagedPrograms() {
    JsonValue dummy;
    std::string err;
    StopManagedProgram("all", dummy, err);
    return static_cast<int>(dummy.GetInt("stopped_count", 0));
}

JsonValue ProcRunner::ListManagedProgramsJson() {
    ScopedLock guard(lock_);
    JsonValue arr = JsonValue::MakeArray();
    for (size_t i = 0; i < programs_.size(); ++i) {
        ManagedProgramEntry& e = programs_[i];
        RefreshEntryStateLocked(e);
        JsonValue item = JsonValue::MakeObject();
        item.Set("instance_id", JsonValue::MakeString(e.instance_id));
        item.Set("name", JsonValue::MakeString(e.alias));
        item.Set("pid", JsonValue::MakeInt(e.pid));
        item.Set("command_line", JsonValue::MakeString(e.command_line));
        item.Set("running", JsonValue::MakeBool(!e.exited));
        item.Set("exit_code", e.exited ? JsonValue::MakeInt(e.exit_code) : JsonValue::MakeNull());
        item.Set("start_timestamp", JsonValue::MakeString(e.start_timestamp));
        item.Set("stop_timestamp", e.stop_timestamp.empty()
            ? JsonValue::MakeNull()
            : JsonValue::MakeString(e.stop_timestamp));
        arr.Push(item);
    }
    return arr;
}

} // namespace emlab
