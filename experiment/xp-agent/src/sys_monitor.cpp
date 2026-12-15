#include "sys_monitor.h"
#include <tlhelp32.h>

namespace emlab {

namespace {

typedef BOOL (WINAPI *PFN_GetSystemTimes)(LPFILETIME, LPFILETIME, LPFILETIME);
typedef void (WINAPI *PFN_GetNativeSystemInfo)(LPSYSTEM_INFO);

typedef struct _EMLAB_PROCESS_MEMORY_COUNTERS {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
} EMLAB_PROCESS_MEMORY_COUNTERS;

typedef BOOL (WINAPI *PFN_GetProcessMemoryInfo)(HANDLE, EMLAB_PROCESS_MEMORY_COUNTERS*, DWORD);

// Minimal IP_ADAPTER_INFO layout for dynamic iphlpapi.dll!GetAdaptersInfo (XP SP3 native)
typedef struct _EMLAB_IP_ADDR_STRING {
    struct _EMLAB_IP_ADDR_STRING* Next;
    char IpAddress[16];
    char IpMask[16];
    DWORD Context;
} EMLAB_IP_ADDR_STRING;

typedef struct _EMLAB_IP_ADAPTER_INFO {
    struct _EMLAB_IP_ADAPTER_INFO* Next;
    DWORD ComboIndex;
    char AdapterName[260];
    char Description[132];
    UINT AddressLength;
    BYTE Address[8];
    DWORD Index;
    UINT Type;
    UINT DhcpEnabled;
    EMLAB_IP_ADDR_STRING* CurrentIpAddress;
    EMLAB_IP_ADDR_STRING IpAddressList;
    // Remaining fields unused; allocate generous buffer per adapter via pOutBufLen.
} EMLAB_IP_ADAPTER_INFO;

typedef DWORD (WINAPI *PFN_GetAdaptersInfo)(EMLAB_IP_ADAPTER_INFO*, PULONG);

uint64_t FileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) |
           static_cast<uint64_t>(ft.dwLowDateTime);
}

std::string ReadRegStringW(HKEY root, const wchar_t* subkey, const wchar_t* valname) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return std::string();
    }
    wchar_t buf[512];
    DWORD type = 0;
    DWORD cb = sizeof(buf) - sizeof(wchar_t);
    std::string out;
    if (RegQueryValueExW(hKey, valname, NULL, &type, (LPBYTE)buf, &cb) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        buf[cb / sizeof(wchar_t)] = L'\0';
        out = TrimString(WideToUtf8(buf));
    }
    RegCloseKey(hKey);
    return out;
}

bool ReadRegDwordW(HKEY root, const wchar_t* subkey, const wchar_t* valname, DWORD& out_val) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD val = 0;
    DWORD cb = sizeof(val);
    bool ok = (RegQueryValueExW(hKey, valname, NULL, &type, (LPBYTE)&val, &cb) == ERROR_SUCCESS &&
               type == REG_DWORD);
    RegCloseKey(hKey);
    if (ok) out_val = val;
    return ok;
}

} // namespace

SysMonitor::SysMonitor()
    : has_prev_times_(false),
      prev_idle_(0),
      prev_kernel_(0),
      prev_user_(0),
      last_cpu_percent_(0.0) {
    uint64_t i = 0, k = 0, u = 0;
    if (ReadSystemCpuTimes(i, k, u)) {
        has_prev_times_ = true;
        prev_idle_ = i;
        prev_kernel_ = k;
        prev_user_ = u;
    }
}

bool SysMonitor::ReadSystemCpuTimes(uint64_t& idle, uint64_t& kernel, uint64_t& user) {
    static PFN_GetSystemTimes s_pfn = NULL;
    static bool s_checked = false;
    if (!s_checked) {
        HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
        if (hK32) {
            s_pfn = (PFN_GetSystemTimes)GetProcAddress(hK32, "GetSystemTimes");
        }
        s_checked = true;
    }
    if (!s_pfn) return false;
    FILETIME ft_idle, ft_kernel, ft_user;
    if (!s_pfn(&ft_idle, &ft_kernel, &ft_user)) return false;
    idle = FileTimeToU64(ft_idle);
    kernel = FileTimeToU64(ft_kernel);
    user = FileTimeToU64(ft_user);
    return true;
}

ResourceMetrics SysMonitor::SampleMetrics() {
    ResourceMetrics m;
    memset(&m, 0, sizeof(m));
    m.uptime_seconds = static_cast<uint32_t>(GetTickCount() / 1000);

    {
        ScopedLock guard(cpu_lock_);
        uint64_t idle = 0, kernel = 0, user = 0;
        if (ReadSystemCpuTimes(idle, kernel, user)) {
            if (has_prev_times_) {
                uint64_t d_idle = (idle >= prev_idle_) ? (idle - prev_idle_) : 0;
                uint64_t d_kernel = (kernel >= prev_kernel_) ? (kernel - prev_kernel_) : 0;
                uint64_t d_user = (user >= prev_user_) ? (user - prev_user_) : 0;
                uint64_t d_sys = d_kernel + d_user;
                // Only update if at least ~5 ms of ticks elapsed, else reuse last sample
                if (d_sys > 50000) {
                    uint64_t d_busy = (d_sys > d_idle) ? (d_sys - d_idle) : 0;
                    double pct = (static_cast<double>(d_busy) * 100.0) / static_cast<double>(d_sys);
                    if (pct < 0.0) pct = 0.0;
                    if (pct > 100.0) pct = 100.0;
                    last_cpu_percent_ = pct;
                    prev_idle_ = idle;
                    prev_kernel_ = kernel;
                    prev_user_ = user;
                }
            } else {
                has_prev_times_ = true;
                prev_idle_ = idle;
                prev_kernel_ = kernel;
                prev_user_ = user;
            }
        }
        m.cpu_percent = last_cpu_percent_;
    }

    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        m.total_phys_bytes = ms.ullTotalPhys;
        m.avail_phys_bytes = ms.ullAvailPhys;
        m.used_phys_bytes = (ms.ullTotalPhys > ms.ullAvailPhys)
            ? (ms.ullTotalPhys - ms.ullAvailPhys) : 0;
        m.memory_load_percent = ms.dwMemoryLoad;
        m.total_pagefile_bytes = ms.ullTotalPageFile;
        m.avail_pagefile_bytes = ms.ullAvailPageFile;
    }
    return m;
}

JsonValue SysMonitor::GetMetricsJson() {
    ResourceMetrics m = SampleMetrics();
    JsonValue obj = JsonValue::MakeObject();
    obj.Set("cpu_percent", JsonValue::MakeNumber(m.cpu_percent));
    obj.Set("memory_load_percent", JsonValue::MakeInt(m.memory_load_percent));
    obj.Set("total_phys_mb", JsonValue::MakeNumber((double)m.total_phys_bytes / 1048576.0));
    obj.Set("avail_phys_mb", JsonValue::MakeNumber((double)m.avail_phys_bytes / 1048576.0));
    obj.Set("used_phys_mb", JsonValue::MakeNumber((double)m.used_phys_bytes / 1048576.0));
    obj.Set("total_phys_bytes", JsonValue::MakeInt((int64_t)m.total_phys_bytes));
    obj.Set("avail_phys_bytes", JsonValue::MakeInt((int64_t)m.avail_phys_bytes));
    obj.Set("uptime_seconds", JsonValue::MakeInt(m.uptime_seconds));
    return obj;
}

JsonValue SysMonitor::GetSystemAndCpuInfoJson() {
    JsonValue info = JsonValue::MakeObject();

    // Hostname & User
    wchar_t comp[256] = {0};
    DWORD comp_len = 255;
    if (GetComputerNameW(comp, &comp_len)) {
        info.Set("hostname", JsonValue::MakeString(WideToUtf8(comp)));
    }
    wchar_t usr[256] = {0};
    DWORD usr_len = 255;
    if (GetUserNameW(usr, &usr_len)) {
        info.Set("username", JsonValue::MakeString(WideToUtf8(usr)));
    }

    // OS Version (GetVersionExW is native and exact on Windows XP SP3)
    OSVERSIONINFOEXW osvi;
    memset(&osvi, 0, sizeof(osvi));
    osvi.dwOSVersionInfoSize = sizeof(osvi);
#pragma warning(push)
#pragma warning(disable: 4996)
    BOOL ver_ok = GetVersionExW((LPOSVERSIONINFOW)&osvi);
#pragma warning(pop)

    JsonValue os_obj = JsonValue::MakeObject();
    std::string reg_prod = ReadRegStringW(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
        L"ProductName");
    if (!reg_prod.empty()) {
        os_obj.Set("product_name", JsonValue::MakeString(reg_prod));
    }
    if (ver_ok) {
        os_obj.Set("major", JsonValue::MakeInt(osvi.dwMajorVersion));
        os_obj.Set("minor", JsonValue::MakeInt(osvi.dwMinorVersion));
        os_obj.Set("build", JsonValue::MakeInt(osvi.dwBuildNumber));
        os_obj.Set("service_pack", JsonValue::MakeString(WideToUtf8(osvi.szCSDVersion)));
        os_obj.Set("service_pack_major", JsonValue::MakeInt(osvi.wServicePackMajor));
        os_obj.Set("service_pack_minor", JsonValue::MakeInt(osvi.wServicePackMinor));
        os_obj.Set("is_windows_xp", JsonValue::MakeBool(osvi.dwMajorVersion == 5 && (osvi.dwMinorVersion == 1 || osvi.dwMinorVersion == 2)));
    }
    os_obj.Set("agent_binary_bits", JsonValue::MakeInt((int64_t)(sizeof(void*) * 8)));
    info.Set("os", os_obj);

    // Processor Info
    SYSTEM_INFO si;
    memset(&si, 0, sizeof(si));
    HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
    PFN_GetNativeSystemInfo pfnNative = hK32
        ? (PFN_GetNativeSystemInfo)GetProcAddress(hK32, "GetNativeSystemInfo")
        : NULL;
    if (pfnNative) {
        pfnNative(&si);
    } else {
        GetSystemInfo(&si);
    }

    std::string arch = "unknown";
    switch (si.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_INTEL: arch = "x86"; break;
        case PROCESSOR_ARCHITECTURE_AMD64: arch = "x64"; break;
        case PROCESSOR_ARCHITECTURE_ARM:   arch = "arm"; break;
        default: arch = "other"; break;
    }

    std::string cpu_name = ReadRegStringW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"ProcessorNameString");
    std::string cpu_vendor = ReadRegStringW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"VendorIdentifier");
    std::string cpu_ident = ReadRegStringW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"Identifier");
    DWORD cpu_mhz = 0;
    bool has_mhz = ReadRegDwordW(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"~MHz",
        cpu_mhz);

    JsonValue cpu_obj = JsonValue::MakeObject();
    cpu_obj.Set("architecture", JsonValue::MakeString(arch));
    cpu_obj.Set("logical_cores", JsonValue::MakeInt(si.dwNumberOfProcessors));
    cpu_obj.Set("name", JsonValue::MakeString(cpu_name.empty() ? cpu_ident : cpu_name));
    cpu_obj.Set("vendor", JsonValue::MakeString(cpu_vendor));
    cpu_obj.Set("identifier", JsonValue::MakeString(cpu_ident));
    cpu_obj.Set("frequency_mhz", has_mhz ? JsonValue::MakeInt(cpu_mhz) : JsonValue::MakeNull());
    cpu_obj.Set("processor_level", JsonValue::MakeInt(si.wProcessorLevel));
    cpu_obj.Set("processor_revision", JsonValue::MakeInt(si.wProcessorRevision));
    cpu_obj.Set("page_size_bytes", JsonValue::MakeInt(si.dwPageSize));
    cpu_obj.Set("qpc_frequency_hz", JsonValue::MakeInt(QpcFreq()));
    info.Set("cpu", cpu_obj);

    // Network IPs
    JsonValue ip_arr = JsonValue::MakeArray();
    std::vector<std::string> ips = GetLocalIpv4List();
    for (size_t i = 0; i < ips.size(); ++i) {
        ip_arr.Push(JsonValue::MakeString(ips[i]));
    }
    info.Set("ipv4_addresses", ip_arr);
    info.Set("agent_version", JsonValue::MakeString(EMLAB_AGENT_VERSION));
    info.Set("exe_directory", JsonValue::MakeString(WideToUtf8(GetExeDirectoryW())));
    info.Set("metrics", GetMetricsJson());
    return info;
}

JsonValue SysMonitor::ListProcessesJson() {
    JsonValue arr = JsonValue::MakeArray();
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap == INVALID_HANDLE_VALUE) {
        return arr;
    }

    static HMODULE s_hPsapi = NULL;
    static PFN_GetProcessMemoryInfo s_pfnMem = NULL;
    static bool s_psapi_checked = false;
    if (!s_psapi_checked) {
        s_hPsapi = LoadLibraryW(L"psapi.dll");
        if (s_hPsapi) {
            s_pfnMem = (PFN_GetProcessMemoryInfo)GetProcAddress(s_hPsapi, "GetProcessMemoryInfo");
        }
        s_psapi_checked = true;
    }

    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(hSnap, &pe)) {
        do {
            JsonValue p = JsonValue::MakeObject();
            p.Set("pid", JsonValue::MakeInt(pe.th32ProcessID));
            p.Set("parent_pid", JsonValue::MakeInt(pe.th32ParentProcessID));
            p.Set("threads", JsonValue::MakeInt(pe.cntThreads));
            p.Set("name", JsonValue::MakeString(WideToUtf8(pe.szExeFile)));

            int64_t ws_kb = -1;
            if (s_pfnMem && pe.th32ProcessID != 0) {
                HANDLE hProc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
                if (hProc) {
                    EMLAB_PROCESS_MEMORY_COUNTERS pmc;
                    memset(&pmc, 0, sizeof(pmc));
                    pmc.cb = sizeof(pmc);
                    if (s_pfnMem(hProc, &pmc, sizeof(pmc))) {
                        ws_kb = static_cast<int64_t>(pmc.WorkingSetSize / 1024);
                    }
                    CloseHandle(hProc);
                }
            }
            if (ws_kb >= 0) {
                p.Set("working_set_kb", JsonValue::MakeInt(ws_kb));
            } else {
                p.Set("working_set_kb", JsonValue::MakeNull());
            }
            arr.Push(p);
        } while (Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
    return arr;
}

std::vector<std::string> SysMonitor::GetLocalIpv4List() {
    std::vector<std::string> ips;

    // 1. Try iphlpapi.dll!GetAdaptersInfo (present on all Windows XP installs)
    static HMODULE s_hIpHlp = NULL;
    static PFN_GetAdaptersInfo s_pfnAdapters = NULL;
    static bool s_checked = false;
    if (!s_checked) {
        s_hIpHlp = LoadLibraryW(L"iphlpapi.dll");
        if (s_hIpHlp) {
            s_pfnAdapters = (PFN_GetAdaptersInfo)GetProcAddress(s_hIpHlp, "GetAdaptersInfo");
        }
        s_checked = true;
    }

    if (s_pfnAdapters) {
        ULONG out_len = 16384;
        std::vector<unsigned char> buf(out_len);
        DWORD rc = s_pfnAdapters((EMLAB_IP_ADAPTER_INFO*)&buf[0], &out_len);
        if (rc == ERROR_BUFFER_OVERFLOW && out_len < 1024 * 1024) {
            buf.resize(out_len);
            rc = s_pfnAdapters((EMLAB_IP_ADAPTER_INFO*)&buf[0], &out_len);
        }
        if (rc == NO_ERROR) {
            EMLAB_IP_ADAPTER_INFO* cur = (EMLAB_IP_ADAPTER_INFO*)&buf[0];
            while (cur) {
                EMLAB_IP_ADDR_STRING* addr = &cur->IpAddressList;
                while (addr) {
                    std::string ip = TrimString(addr->IpAddress);
                    if (!ip.empty() && ip != "0.0.0.0" && ip != "127.0.0.1") {
                        bool dup = false;
                        for (size_t i = 0; i < ips.size(); ++i) {
                            if (ips[i] == ip) { dup = true; break; }
                        }
                        if (!dup) ips.push_back(ip);
                    }
                    addr = addr->Next;
                }
                cur = cur->Next;
            }
        }
    }

    // 2. Fallback to Winsock gethostname + gethostbyname (XP native)
    if (ips.empty()) {
        char host[256] = {0};
        if (gethostname(host, sizeof(host) - 1) == 0) {
            struct hostent* he = gethostbyname(host);
            if (he && he->h_addrtype == AF_INET) {
                for (int i = 0; he->h_addr_list[i] != NULL; ++i) {
                    struct in_addr in;
                    memcpy(&in, he->h_addr_list[i], sizeof(in));
                    const char* s = inet_ntoa(in);
                    if (s && strcmp(s, "127.0.0.1") != 0 && strcmp(s, "0.0.0.0") != 0) {
                        ips.push_back(std::string(s));
                    }
                }
            }
        }
    }

    if (ips.empty()) {
        ips.push_back("127.0.0.1");
    }
    return ips;
}

std::string SysMonitor::GetPrimaryIpDisplay() {
    std::vector<std::string> ips = GetLocalIpv4List();
    std::string out;
    for (size_t i = 0; i < ips.size() && i < 3; ++i) {
        if (i > 0) out += ", ";
        out += ips[i];
    }
    return out;
}

} // namespace emlab
