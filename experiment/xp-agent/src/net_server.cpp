#include "net_server.h"
#include <ctype.h>

namespace emlab {

namespace {

static const size_t kMaxRequestBytes = 24 * 1024 * 1024; // 24 MB ceiling for Base64 uploads

DWORD WINAPI AcceptThreadThunk(LPVOID param) {
    NetServer* srv = static_cast<NetServer*>(param);
    srv->RunAcceptLoop();
    return 0;
}

struct ClientWorkerArg {
    NetServer* srv;
    SOCKET sock;
    std::string client_ip;
};

DWORD WINAPI ClientWorkerThunk(LPVOID param) {
    ClientWorkerArg* arg = static_cast<ClientWorkerArg*>(param);
    arg->srv->ServeClientSocket(arg->sock, arg->client_ip);
    delete arg;
    return 0;
}

bool SendAllBytes(SOCKET s, const char* data, size_t len) {
    size_t sent_total = 0;
    while (sent_total < len) {
        int chunk = (len - sent_total > 65536) ? 65536 : static_cast<int>(len - sent_total);
        int rc = send(s, data + sent_total, chunk, 0);
        if (rc <= 0) return false;
        sent_total += static_cast<size_t>(rc);
    }
    return true;
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] >= 'A' && out[i] <= 'Z') out[i] = (char)(out[i] - 'A' + 'a');
    }
    return out;
}

} // namespace

NetServer::NetServer(ExperimentController& controller)
    : controller_(controller),
      listen_sock_(INVALID_SOCKET),
      hListenThread_(NULL),
      running_flag_(0),
      bind_addr_("0.0.0.0"),
      port_(EMLAB_DEFAULT_PORT),
      total_requests_(0) {}

NetServer::~NetServer() {
    Stop();
}

bool NetServer::IsListening() const {
    return InterlockedCompareExchange(const_cast<volatile LONG*>(&running_flag_), 0, 0) != 0;
}

int NetServer::GetBoundPort() const {
    ScopedLock guard(lock_);
    return port_;
}

uint64_t NetServer::GetTotalRequestsHandled() const {
    ScopedLock guard(lock_);
    return total_requests_;
}

std::string NetServer::GetStatusText() const {
    ScopedLock guard(lock_);
    char buf[192];
    if (IsListening()) {
        if (last_client_ip_.empty()) {
            _snprintf(buf, sizeof(buf), "LISTENING on %s:%d (Waiting for VM client)",
                      bind_addr_.c_str(), port_);
        } else {
            _snprintf(buf, sizeof(buf), "LISTENING on %s:%d | Last client: %s (%llu reqs)",
                      bind_addr_.c_str(), port_, last_client_ip_.c_str(),
                      (unsigned long long)total_requests_);
        }
    } else {
        _snprintf(buf, sizeof(buf), "STOPPED (Port %d offline)", port_);
    }
    buf[sizeof(buf) - 1] = '\0';
    return std::string(buf);
}

bool NetServer::Start(const std::string& bind_addr, int port, std::string& err) {
    if (IsListening()) {
        return true;
    }
    Stop();

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        err = "socket() failed";
        return false;
    }

    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    if (bind_addr.empty() || bind_addr == "0.0.0.0" || bind_addr == "*") {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else {
        // XP-compatible IPv4 parse via inet_addr (avoids Vista+ inet_pton!)
        unsigned long ip_num = inet_addr(bind_addr.c_str());
        if (ip_num == INADDR_NONE) {
            closesocket(s);
            err = "Invalid IPv4 bind address: " + bind_addr;
            return false;
        }
        addr.sin_addr.s_addr = ip_num;
    }

    if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        int werr = WSAGetLastError();
        closesocket(s);
        char ebuf[128];
        _snprintf(ebuf, sizeof(ebuf), "bind(%s:%d) failed (WSA error %d)",
                  bind_addr.c_str(), port, werr);
        err = ebuf;
        return false;
    }

    // Read actual port if port == 0 (ephemeral port in automated tests)
    int namelen = sizeof(addr);
    if (getsockname(s, (sockaddr*)&addr, &namelen) == 0) {
        port = static_cast<int>(ntohs(addr.sin_port));
    }

    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        int werr = WSAGetLastError();
        closesocket(s);
        char ebuf[128];
        _snprintf(ebuf, sizeof(ebuf), "listen() failed (WSA error %d)", werr);
        err = ebuf;
        return false;
    }

    {
        ScopedLock guard(lock_);
        listen_sock_ = s;
        bind_addr_ = bind_addr.empty() ? "0.0.0.0" : bind_addr;
        port_ = port;
        InterlockedExchange(&running_flag_, 1);
        hListenThread_ = CreateThread(NULL, 0, AcceptThreadThunk, this, 0, NULL);
        if (!hListenThread_) {
            InterlockedExchange(&running_flag_, 0);
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
            err = "CreateThread failed for TCP accept loop";
            return false;
        }
    }

    char msg[128];
    _snprintf(msg, sizeof(msg), "TCP server listening on %s:%d", bind_addr_.c_str(), port_);
    controller_.AppendActivityLog("server", "start_server", "ok", msg);
    return true;
}

void NetServer::Stop() {
    InterlockedExchange(&running_flag_, 0);
    SOCKET s_to_close = INVALID_SOCKET;
    HANDLE t_to_join = NULL;
    {
        ScopedLock guard(lock_);
        s_to_close = listen_sock_;
        listen_sock_ = INVALID_SOCKET;
        t_to_join = hListenThread_;
        hListenThread_ = NULL;
    }
    if (s_to_close != INVALID_SOCKET) {
        closesocket(s_to_close);
    }
    if (t_to_join != NULL) {
        WaitForSingleObject(t_to_join, 3000);
        CloseHandle(t_to_join);
    }
}

void NetServer::RunAcceptLoop() {
    while (IsListening()) {
        SOCKET ls = INVALID_SOCKET;
        {
            ScopedLock guard(lock_);
            ls = listen_sock_;
        }
        if (ls == INVALID_SOCKET) break;

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ls, &rfds);
        timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 400000; // 400 ms blocking select(): 0.00% idle CPU, zero busy-wait

        int sel = select(0, &rfds, NULL, NULL, &tv);
        if (!IsListening()) break;
        if (sel <= 0) continue;

        sockaddr_in caddr;
        memset(&caddr, 0, sizeof(caddr));
        int clen = sizeof(caddr);
        SOCKET cs = accept(ls, (sockaddr*)&caddr, &clen);
        if (cs == INVALID_SOCKET) {
            if (!IsListening()) break;
            continue;
        }

        const char* ip_cstr = inet_ntoa(caddr.sin_addr); // XP-native IPv4 formatter
        std::string client_ip = ip_cstr ? ip_cstr : "unknown";

        ClientWorkerArg* arg = new ClientWorkerArg();
        arg->srv = this;
        arg->sock = cs;
        arg->client_ip = client_ip;
        HANDLE hClient = CreateThread(NULL, 0, ClientWorkerThunk, arg, 0, NULL);
        if (hClient) {
            CloseHandle(hClient);
        } else {
            closesocket(cs);
            delete arg;
        }
    }
}

void NetServer::ServeClientSocket(SOCKET client_sock, const std::string& client_ip) {
    DWORD rw_timeout_ms = 125000; // 125 s socket timeout (> max 120 s command timeout)
    setsockopt(client_sock, SOL_SOCKET, SO_RCVTIMEO, (const char*)&rw_timeout_ms, sizeof(rw_timeout_ms));
    setsockopt(client_sock, SOL_SOCKET, SO_SNDTIMEO, (const char*)&rw_timeout_ms, sizeof(rw_timeout_ms));
    BOOL nodelay = TRUE;
    setsockopt(client_sock, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof(nodelay));

    std::string buf;
    buf.reserve(4096);
    char chunk[4096];

    // Peek/read initial bytes to determine whether client speaks raw NDJSON ("{...\n") or HTTP/1.1
    bool mode_decided = false;
    bool is_raw_json = false;
    bool headers_done = false;
    size_t header_end_pos = 0;
    size_t content_length = 0;
    std::string http_method;
    std::string http_path;

    while (buf.size() < kMaxRequestBytes) {
        int n = recv(client_sock, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        buf.append(chunk, static_cast<size_t>(n));

        if (!mode_decided) {
            size_t i = 0;
            while (i < buf.size() && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')) {
                ++i;
            }
            if (i < buf.size()) {
                mode_decided = true;
                is_raw_json = (buf[i] == '{');
            }
        }

        if (mode_decided && is_raw_json) {
            size_t nl = buf.find('\n');
            if (nl != std::string::npos) {
                std::string json_line = TrimString(buf.substr(0, nl));
                std::string resp_json = controller_.HandleRawJsonString(json_line, client_ip);
                resp_json += "\n";
                {
                    ScopedLock guard(lock_);
                    total_requests_++;
                    last_client_ip_ = client_ip;
                }
                SendAllBytes(client_sock, resp_json.data(), resp_json.size());
                shutdown(client_sock, SD_BOTH);
                closesocket(client_sock);
                return;
            }
        } else if (mode_decided && !is_raw_json) {
            if (!headers_done) {
                size_t hdr_sep = buf.find("\r\n\r\n");
                size_t sep_len = 4;
                if (hdr_sep == std::string::npos) {
                    hdr_sep = buf.find("\n\n");
                    sep_len = 2;
                }
                if (hdr_sep != std::string::npos) {
                    headers_done = true;
                    header_end_pos = hdr_sep + sep_len;
                    std::string hdr_block = buf.substr(0, hdr_sep);

                    // Parse request line + Content-Length
                    size_t line_end = hdr_block.find('\n');
                    std::string req_line = TrimString(
                        (line_end == std::string::npos) ? hdr_block : hdr_block.substr(0, line_end));
                    size_t sp1 = req_line.find(' ');
                    if (sp1 != std::string::npos) {
                        http_method = req_line.substr(0, sp1);
                        size_t sp2 = req_line.find(' ', sp1 + 1);
                        http_path = (sp2 == std::string::npos)
                            ? req_line.substr(sp1 + 1)
                            : req_line.substr(sp1 + 1, sp2 - sp1 - 1);
                    }

                    size_t cur = (line_end == std::string::npos) ? hdr_block.size() : (line_end + 1);
                    while (cur < hdr_block.size()) {
                        size_t next_nl = hdr_block.find('\n', cur);
                        std::string hline = TrimString(
                            (next_nl == std::string::npos) ? hdr_block.substr(cur) : hdr_block.substr(cur, next_nl - cur));
                        cur = (next_nl == std::string::npos) ? hdr_block.size() : (next_nl + 1);
                        size_t colon = hline.find(':');
                        if (colon != std::string::npos) {
                            std::string hname = ToLowerAscii(TrimString(hline.substr(0, colon)));
                            std::string hval = TrimString(hline.substr(colon + 1));
                            if (hname == "content-length") {
                                long long cl = _atoi64(hval.c_str());
                                if (cl > 0 && cl <= (long long)kMaxRequestBytes) {
                                    content_length = static_cast<size_t>(cl);
                                }
                            }
                        }
                    }
                }
            }

            if (headers_done && (buf.size() - header_end_pos) >= content_length) {
                std::string body = buf.substr(header_end_pos, content_length);
                std::string resp_body;

                if (http_method == "GET") {
                    JsonValue syn = JsonValue::MakeObject();
                    if (http_path == "/api/v1/system" || http_path == "/system") {
                        syn.Set("operation", JsonValue::MakeString("get_system_info"));
                    } else if (http_path == "/api/v1/metrics" || http_path == "/metrics") {
                        syn.Set("operation", JsonValue::MakeString("get_metrics"));
                    } else if (http_path == "/api/v1/workload" || http_path == "/workload") {
                        syn.Set("operation", JsonValue::MakeString("get_workload_status"));
                    } else {
                        syn.Set("operation", JsonValue::MakeString("health"));
                    }
                    resp_body = SerializeJson(controller_.HandleRequestJson(syn, client_ip));
                } else {
                    resp_body = controller_.HandleRawJsonString(body, client_ip);
                }

                {
                    ScopedLock guard(lock_);
                    total_requests_++;
                    last_client_ip_ = client_ip;
                }

                char http_hdr[256];
                _snprintf(http_hdr, sizeof(http_hdr),
                          "HTTP/1.1 200 OK\r\n"
                          "Content-Type: application/json; charset=utf-8\r\n"
                          "Content-Length: %u\r\n"
                          "Connection: close\r\n"
                          "Cache-Control: no-store\r\n"
                          "\r\n",
                          (unsigned)resp_body.size());
                SendAllBytes(client_sock, http_hdr, strlen(http_hdr));
                SendAllBytes(client_sock, resp_body.data(), resp_body.size());
                shutdown(client_sock, SD_BOTH);
                closesocket(client_sock);
                return;
            }
        }
    }

    // Handle raw JSON without trailing newline if client half-closed (shutdown(SD_SEND))
    if (mode_decided && is_raw_json && !TrimString(buf).empty()) {
        std::string resp_json = controller_.HandleRawJsonString(TrimString(buf), client_ip) + "\n";
        {
            ScopedLock guard(lock_);
            total_requests_++;
            last_client_ip_ = client_ip;
        }
        SendAllBytes(client_sock, resp_json.data(), resp_json.size());
    }

    shutdown(client_sock, SD_BOTH);
    closesocket(client_sock);
}

} // namespace emlab
