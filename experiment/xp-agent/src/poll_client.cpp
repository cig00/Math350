#include "poll_client.h"

namespace emlab {

static DWORD WINAPI PollClientThreadProc(LPVOID param) {
    PollClient* self = static_cast<PollClient*>(param);
    self->WorkerLoop();
    return 0;
}

PollClient::PollClient(ConfigManager& config, ExperimentController& controller)
    : config_(config),
      controller_(controller),
      thread_(NULL),
      running_flag_(0),
      notify_hwnd_(NULL) {
    status_.enabled = false;
    status_.running = false;
    status_.connected = false;
    status_.broker_host = "";
    status_.broker_port = 8000;
    status_.agent_id = "winxp-lab";
    status_.total_jobs_executed = 0;
}

PollClient::~PollClient() {
    Stop();
}

bool PollClient::Start(std::string& err) {
    ScopedLock guard(lock_);
    if (running_flag_) {
        return true;
    }

    AgentConfig snap = config_.GetSnapshot();
    if (!snap.broker_enabled) {
        status_.enabled = false;
        status_.running = false;
        return true; // Not enabled in ini, normal
    }

    status_.enabled = true;
    status_.broker_host = snap.broker_host;
    status_.broker_port = snap.broker_port;
    status_.agent_id = snap.broker_agent_id;

    InterlockedExchange(&running_flag_, 1);
    status_.running = true;

    thread_ = CreateThread(NULL, 0, PollClientThreadProc, this, 0, NULL);
    if (!thread_) {
        InterlockedExchange(&running_flag_, 0);
        status_.running = false;
        err = "CreateThread failed for PollClient";
        return false;
    }

    return true;
}

void PollClient::Stop() {
    HANDLE h = NULL;
    {
        ScopedLock guard(lock_);
        if (!running_flag_) return;
        InterlockedExchange(&running_flag_, 0);
        h = thread_;
        thread_ = NULL;
    }
    if (h) {
        WaitForSingleObject(h, 3000);
        CloseHandle(h);
    }
    {
        ScopedLock guard(lock_);
        status_.running = false;
        status_.connected = false;
    }
}

bool PollClient::IsRunning() const {
    return InterlockedCompareExchange(const_cast<volatile LONG*>(&running_flag_), 0, 0) != 0;
}

PollerStatus PollClient::GetStatus() const {
    ScopedLock guard(lock_);
    return status_;
}

SOCKET PollClient::ConnectToBroker(std::string& err) {
    AgentConfig snap = config_.GetSnapshot();
    std::string host = snap.broker_host;
    int port = snap.broker_port;

    if (host.empty()) {
        err = "Broker host is empty";
        return INVALID_SOCKET;
    }

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        err = "socket() creation failed";
        return INVALID_SOCKET;
    }

    // Set 4 second send and recv timeouts
    DWORD timeout_ms = 4000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout_ms, sizeof(timeout_ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeout_ms, sizeof(timeout_ms));

    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((u_short)port);

    // Resolve IPv4 address
    unsigned long ip = inet_addr(host.c_str());
    if (ip != INADDR_NONE) {
        sa.sin_addr.s_addr = ip;
    } else {
        struct hostent* he = gethostbyname(host.c_str());
        if (!he || !he->h_addr_list[0]) {
            closesocket(s);
            err = "DNS resolution failed for broker host: " + host;
            return INVALID_SOCKET;
        }
        memcpy(&sa.sin_addr, he->h_addr_list[0], he->h_length);
    }

    if (connect(s, (sockaddr*)&sa, sizeof(sa)) != 0) {
        int werr = WSAGetLastError();
        closesocket(s);
        char buf[64];
        _snprintf(buf, sizeof(buf), "connect() failed (wsa=%d)", werr);
        err = buf;
        return INVALID_SOCKET;
    }

    return s;
}

static bool SendAll(SOCKET s, const char* data, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(s, data + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += n;
    }
    return true;
}

static bool ReadHttpResponse(SOCKET s, std::string& body_out, int& status_code, std::string& err) {
    std::string resp;
    char buf[2048];
    while (true) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n > 0) {
            resp.append(buf, n);
            // Check if we have complete headers
            size_t hdr_end = resp.find("\r\n\r\n");
            if (hdr_end != std::string::npos) {
                // If Content-Length present, check if we received all bytes
                size_t cl_pos = resp.find("Content-Length: ");
                if (cl_pos == std::string::npos) cl_pos = resp.find("content-length: ");
                if (cl_pos != std::string::npos && cl_pos < hdr_end) {
                    size_t val_start = cl_pos + 16;
                    size_t val_end = resp.find("\r\n", val_start);
                    int cl = atoi(resp.substr(val_start, val_end - val_start).c_str());
                    if ((int)(resp.size() - (hdr_end + 4)) >= cl) {
                        break; // All content-length received
                    }
                }
            }
        } else if (n == 0) {
            break; // Connection closed by peer
        } else {
            int werr = WSAGetLastError();
            if (resp.find("\r\n\r\n") != std::string::npos) {
                break; // We at least have data
            }
            char ebuf[64];
            _snprintf(ebuf, sizeof(ebuf), "recv failed (wsa=%d)", werr);
            err = ebuf;
            return false;
        }
    }

    size_t pos = resp.find("\r\n\r\n");
    if (pos == std::string::npos) {
        err = "Malformed HTTP response (no header terminator)";
        return false;
    }

    std::string headers = resp.substr(0, pos);
    body_out = resp.substr(pos + 4);

    status_code = 0;
    size_t first_line_end = headers.find("\r\n");
    std::string first_line = (first_line_end == std::string::npos) ? headers : headers.substr(0, first_line_end);
    // e.g. "HTTP/1.1 200 OK"
    size_t sp1 = first_line.find(' ');
    if (sp1 != std::string::npos) {
        status_code = atoi(first_line.c_str() + sp1 + 1);
    }

    return true;
}

bool PollClient::HttpGet(const std::string& path, std::string& resp_body, int& status_code, std::string& err) {
    SOCKET s = ConnectToBroker(err);
    if (s == INVALID_SOCKET) return false;

    AgentConfig snap = config_.GetSnapshot();
    char req[1024];
    _snprintf(req, sizeof(req),
              "GET %s HTTP/1.1\r\n"
              "Host: %s:%d\r\n"
              "User-Agent: EMLabAgent-XP/1.1\r\n"
              "Accept: application/json\r\n"
              "Connection: close\r\n\r\n",
              path.c_str(), snap.broker_host.c_str(), snap.broker_port);

    if (!SendAll(s, req, (int)strlen(req))) {
        closesocket(s);
        err = "Failed sending HTTP GET request";
        return false;
    }

    bool ok = ReadHttpResponse(s, resp_body, status_code, err);
    closesocket(s);
    return ok;
}

bool PollClient::HttpPost(const std::string& path, const std::string& json_body, std::string& resp_body, int& status_code, std::string& err) {
    SOCKET s = ConnectToBroker(err);
    if (s == INVALID_SOCKET) return false;

    AgentConfig snap = config_.GetSnapshot();
    char req[1024];
    _snprintf(req, sizeof(req),
              "POST %s HTTP/1.1\r\n"
              "Host: %s:%d\r\n"
              "User-Agent: EMLabAgent-XP/1.1\r\n"
              "Content-Type: application/json\r\n"
              "Content-Length: %u\r\n"
              "Connection: close\r\n\r\n",
              path.c_str(), snap.broker_host.c_str(), snap.broker_port, (unsigned)json_body.size());

    if (!SendAll(s, req, (int)strlen(req)) || !SendAll(s, json_body.c_str(), (int)json_body.size())) {
        closesocket(s);
        err = "Failed sending HTTP POST request";
        return false;
    }

    bool ok = ReadHttpResponse(s, resp_body, status_code, err);
    closesocket(s);
    return ok;
}

void PollClient::WorkerLoop() {
    DWORD last_heartbeat_tick = 0;

    while (InterlockedCompareExchange(&running_flag_, 0, 0) != 0) {
        AgentConfig snap = config_.GetSnapshot();
        if (!snap.broker_enabled) {
            Sleep(1000);
            continue;
        }

        DWORD now_tick = GetTickCount();

        // 1. Send periodic heartbeat every 15 seconds
        if (now_tick - last_heartbeat_tick >= 15000 || last_heartbeat_tick == 0) {
            char hnbuf[256] = "WINDOWS-XP";
            DWORD hnlen = sizeof(hnbuf);
            GetComputerNameA(hnbuf, &hnlen);

            JsonValue hb = JsonValue::MakeObject();
            hb.Set("agent_id", JsonValue::MakeString(snap.broker_agent_id));
            hb.Set("hostname", JsonValue::MakeString(hnbuf));
            hb.Set("version", JsonValue::MakeString(EMLAB_AGENT_VERSION));
            hb.Set("os_desc", JsonValue::MakeString("Windows XP SP3 (x86)"));
            
            std::string resp;
            int sc = 0;
            std::string err;
            if (HttpPost("/api/agent/heartbeat", SerializeJson(hb), resp, sc, err) && sc == 200) {
                ScopedLock guard(lock_);
                status_.connected = true;
                status_.last_error = "";
            } else {
                ScopedLock guard(lock_);
                status_.connected = false;
                char sc_buf[32];
                _snprintf(sc_buf, sizeof(sc_buf), "HTTP %d", sc);
                status_.last_error = err.empty() ? sc_buf : err;
            }
            last_heartbeat_tick = now_tick;
        }

        // 2. Poll for pending experimental jobs
        std::string poll_url = "/api/agent/poll?agent_id=" + snap.broker_agent_id;
        std::string poll_resp;
        int poll_code = 0;
        std::string poll_err;

        bool poll_ok = HttpGet(poll_url, poll_resp, poll_code, poll_err);

        {
            ScopedLock guard(lock_);
            status_.last_poll_utc = UtcNowIso8601();
            if (poll_ok && poll_code == 200) {
                status_.connected = true;
                status_.last_error = "";
            } else {
                status_.connected = false;
                char sc_buf[32];
                _snprintf(sc_buf, sizeof(sc_buf), "HTTP %d", poll_code);
                status_.last_error = poll_err.empty() ? sc_buf : poll_err;
            }
        }

        if (poll_ok && poll_code == 200) {
            JsonValue job_json;
            std::string jerr;
            if (ParseJson(poll_resp, job_json, jerr) && job_json.type == JSON_OBJECT) {
                bool job_avail = job_json.GetBool("job_available", false);
                std::string job_id = job_json.GetString("job_id");

                if (job_avail && !job_id.empty()) {
                    // Prevent accidental duplicate execution of same job ID
                    if (job_id == last_executed_job_id_) {
                        // Already handled, ignore
                    } else {
                        {
                            ScopedLock guard(lock_);
                            status_.current_job_id = job_id;
                        }

                        // Reconstruct standard EMLabAgent request payload
                        JsonValue exec_req = JsonValue::MakeObject();
                        exec_req.Set("request_id", JsonValue::MakeString(job_id));
                        exec_req.Set("operation", JsonValue::MakeString(job_json.GetString("operation")));
                        if (job_json.HasKey("params")) {
                            exec_req.Set("params", *job_json.Get("params"));
                        }

                        // Execute registered experimental operation via ExperimentController!
                        JsonValue res_envelope = controller_.HandleRequestJson(
                            exec_req, "broker@" + snap.broker_host);

                        last_executed_job_id_ = job_id;

                        // Submit execution results back to Debian Broker
                        JsonValue submit_payload = JsonValue::MakeObject();
                        submit_payload.Set("agent_id", JsonValue::MakeString(snap.broker_agent_id));
                        submit_payload.Set("job_id", JsonValue::MakeString(job_id));
                        submit_payload.Set("status", JsonValue::MakeString(res_envelope.GetString("status")));
                        submit_payload.Set("stdout", JsonValue::MakeString(res_envelope.GetString("stdout")));
                        submit_payload.Set("stderr", JsonValue::MakeString(res_envelope.GetString("stderr")));
                        if (res_envelope.HasKey("exit_code")) {
                            submit_payload.Set("exit_code", *res_envelope.Get("exit_code"));
                        }
                        submit_payload.Set("start_timestamp", JsonValue::MakeString(res_envelope.GetString("start_timestamp")));
                        submit_payload.Set("completion_timestamp", JsonValue::MakeString(res_envelope.GetString("completion_timestamp")));
                        if (res_envelope.HasKey("duration_ms")) {
                            submit_payload.Set("duration_ms", *res_envelope.Get("duration_ms"));
                        }
                        if (res_envelope.HasKey("data")) {
                            submit_payload.Set("data", *res_envelope.Get("data"));
                        }
                        submit_payload.Set("raw", res_envelope);

                        std::string sub_resp;
                        int sub_code = 0;
                        std::string sub_err;
                        HttpPost("/api/agent/result", SerializeJson(submit_payload), sub_resp, sub_code, sub_err);

                        {
                            ScopedLock guard(lock_);
                            status_.current_job_id = "";
                            status_.total_jobs_executed++;
                        }

                        if (notify_hwnd_) {
                            PostMessageW(notify_hwnd_, WM_EMLAB_REFRESH, 0, 0);
                        }
                    }
                }
            }
        }

        // Adaptive polling interval:
        // If an experiment workload is actively running and quiet_during_experiment is true,
        // sleep longer (e.g. 3.0 seconds) to minimize RF emissions and CPU cycles.
        // Otherwise, poll every broker_poll_ms (e.g. 500 ms).
        int sleep_ms = snap.broker_poll_ms;
        if (controller_.Workload().IsRunning() && snap.quiet_during_experiment) {
            sleep_ms = (sleep_ms < 2000) ? 2000 : sleep_ms;
        }
        if (sleep_ms < 100) sleep_ms = 100;

        // Interruptible sleep loop
        int waited = 0;
        while (waited < sleep_ms && InterlockedCompareExchange(&running_flag_, 0, 0) != 0) {
            Sleep(50);
            waited += 50;
        }
    }
}

} // namespace emlab
