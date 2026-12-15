#ifndef EMLAB_NET_SERVER_H
#define EMLAB_NET_SERVER_H

#include "common.h"
#include "experiment_controller.h"

namespace emlab {

class NetServer {
public:
    explicit NetServer(ExperimentController& controller);
    ~NetServer();

    bool Start(const std::string& bind_addr, int port, std::string& err);
    void Stop();

    bool IsListening() const;
    int GetBoundPort() const;
    std::string GetStatusText() const;
    uint64_t GetTotalRequestsHandled() const;

    void RunAcceptLoop();
    void ServeClientSocket(SOCKET client_sock, const std::string& client_ip);

private:
    ExperimentController& controller_;
    mutable CritSec lock_;
    SOCKET listen_sock_;
    HANDLE hListenThread_;
    volatile LONG running_flag_;
    std::string bind_addr_;
    int port_;
    uint64_t total_requests_;
    std::string last_client_ip_;
};

} // namespace emlab

#endif // EMLAB_NET_SERVER_H
