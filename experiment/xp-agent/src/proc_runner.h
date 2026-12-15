#ifndef EMLAB_PROC_RUNNER_H
#define EMLAB_PROC_RUNNER_H

#include "common.h"
#include "config_manager.h"
#include "json_utils.h"

namespace emlab {

struct CommandExecResult {
    bool launched;
    bool timed_out;
    int exit_code;
    std::string command_line;
    std::string stdout_text;
    std::string stderr_text;
    std::string start_timestamp;
    std::string completion_timestamp;
    double duration_ms;

    CommandExecResult()
        : launched(false), timed_out(false), exit_code(-1), duration_ms(0.0) {}
};

struct ManagedProgramEntry {
    std::string instance_id;
    std::string alias;
    std::string command_line;
    DWORD pid;
    HANDLE hProcess;
    std::string start_timestamp;
    std::string stop_timestamp;
    bool exited;
    DWORD exit_code;

    ManagedProgramEntry()
        : pid(0), hProcess(NULL), exited(false), exit_code(0) {}
};

class ProcRunner {
public:
    ProcRunner();
    ~ProcRunner();

    CommandExecResult RunCommandCapture(const std::string& command_utf8,
                                        const std::wstring& working_dir,
                                        uint32_t timeout_ms);

    bool StartManagedProgram(const std::string& alias,
                             const std::string& base_cmd_utf8,
                             const std::string& extra_args_utf8,
                             const std::wstring& working_dir,
                             JsonValue& out_info,
                             std::string& err);

    bool StopManagedProgram(const std::string& target_id_or_alias,
                            JsonValue& out_info,
                            std::string& err);

    int StopAllManagedPrograms();
    JsonValue ListManagedProgramsJson();

private:
    void RefreshEntryStateLocked(ManagedProgramEntry& e);
    static bool HasUnsafeShellChars(const std::string& s);

    CritSec lock_;
    uint64_t next_seq_;
    std::vector<ManagedProgramEntry> programs_;
};

} // namespace emlab

#endif // EMLAB_PROC_RUNNER_H
