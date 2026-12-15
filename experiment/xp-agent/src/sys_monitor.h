#ifndef EMLAB_SYS_MONITOR_H
#define EMLAB_SYS_MONITOR_H

#include "common.h"
#include "json_utils.h"

namespace emlab {

struct ResourceMetrics {
    double cpu_percent;
    uint64_t total_phys_bytes;
    uint64_t avail_phys_bytes;
    uint64_t used_phys_bytes;
    uint32_t memory_load_percent;
    uint64_t total_pagefile_bytes;
    uint64_t avail_pagefile_bytes;
    uint32_t uptime_seconds;
};

class SysMonitor {
public:
    SysMonitor();

    JsonValue GetSystemAndCpuInfoJson();
    ResourceMetrics SampleMetrics();
    JsonValue GetMetricsJson();
    JsonValue ListProcessesJson();
    std::vector<std::string> GetLocalIpv4List();
    std::string GetPrimaryIpDisplay();

private:
    bool ReadSystemCpuTimes(uint64_t& idle, uint64_t& kernel, uint64_t& user);

    CritSec cpu_lock_;
    bool has_prev_times_;
    uint64_t prev_idle_;
    uint64_t prev_kernel_;
    uint64_t prev_user_;
    double last_cpu_percent_;
};

} // namespace emlab

#endif // EMLAB_SYS_MONITOR_H
