#include "common.h"
#include "config_manager.h"
#include "experiment_controller.h"
#include "net_server.h"
#include "poll_client.h"
#include "proc_runner.h"
#include "sys_monitor.h"
#include "workload_engine.h"

#include <commctrl.h>
#include <shellapi.h>

namespace {

enum ControlIds {
    IDC_BTN_START_SRV   = 1001,
    IDC_BTN_STOP_SRV    = 1002,
    IDC_BTN_RELOAD_CFG  = 1003,
    IDC_BTN_EMERGENCY   = 1004,
    IDC_LBL_IP          = 1010,
    IDC_LBL_CONN        = 1011,
    IDC_LBL_CPU         = 1012,
    IDC_LBL_EXP         = 1013,
    IDC_LBL_LASTOP      = 1014,
    IDC_EDT_OUTPUT      = 1020,
    IDC_EDT_LOG         = 1021,
    IDT_UI_TIMER        = 2001
};

struct AppRuntime {
    emlab::ConfigManager config;
    emlab::SysMonitor monitor;
    emlab::ProcRunner runner;
    emlab::WorkloadEngine workload;
    emlab::ExperimentController controller;
    emlab::NetServer server;
    emlab::PollClient poller;

    HWND hwndMain;
    HWND lblIp;
    HWND lblConn;
    HWND lblCpu;
    HWND lblExp;
    HWND lblLastOp;
    HWND lblOutHdr;
    HWND lblLogHdr;
    HWND btnStart;
    HWND btnStop;
    HWND btnReload;
    HWND btnEmergency;
    HWND edtOutput;
    HWND edtLog;

    HFONT fontTitle;
    HFONT fontBold;
    HFONT fontRegular;
    HFONT fontMono;
    HBRUSH brushBg;
    HBRUSH brushCard;
    HBRUSH brushEmergency;

    std::wstring cachedIpText;
    std::wstring cachedConnText;
    std::wstring cachedCpuText;
    std::wstring cachedExpText;
    std::wstring cachedLastOpText;
    std::wstring cachedOutText;
    std::wstring cachedLogText;

    AppRuntime()
        : controller(config, monitor, runner, workload),
          server(controller),
          poller(config, controller),
          hwndMain(NULL),
          lblIp(NULL), lblConn(NULL), lblCpu(NULL), lblExp(NULL), lblLastOp(NULL),
          lblOutHdr(NULL), lblLogHdr(NULL),
          btnStart(NULL), btnStop(NULL), btnReload(NULL), btnEmergency(NULL),
          edtOutput(NULL), edtLog(NULL),
          fontTitle(NULL), fontBold(NULL), fontRegular(NULL), fontMono(NULL),
          brushBg(NULL), brushCard(NULL), brushEmergency(NULL) {}
};

AppRuntime* g_app = NULL;

std::string NormalizeCrlf(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 32);
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') {
                out += "\r\n";
                ++i;
            } else {
                out += "\r\n";
            }
        } else if (s[i] == '\n') {
            out += "\r\n";
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

void SetTextIfChanged(HWND hwnd, std::wstring& cache, const std::wstring& next_val, bool scroll_bottom = false) {
    if (!hwnd || cache == next_val) return;
    cache = next_val;
    SetWindowTextW(hwnd, cache.c_str());
    if (scroll_bottom) {
        int len = GetWindowTextLengthW(hwnd);
        SendMessageW(hwnd, EM_SETSEL, (WPARAM)len, (LPARAM)len);
        SendMessageW(hwnd, EM_SCROLLCARET, 0, 0);
    }
}

void RefreshGuiWidgets(AppRuntime* app, bool sample_cpu_now) {
    if (!app || !app->hwndMain) return;

    char ip_buf[256];
    _snprintf(ip_buf, sizeof(ip_buf), "XP Host IPv4:  %s    (TCP Port: %d)",
              app->monitor.GetPrimaryIpDisplay().c_str(),
              app->server.GetBoundPort());
    SetTextIfChanged(app->lblIp, app->cachedIpText, emlab::Utf8ToWide(ip_buf));

    std::string conn_str;
    emlab::PollerStatus pstat = app->poller.GetStatus();
    if (pstat.enabled) {
        char pbuf[256];
        if (pstat.running && pstat.connected) {
            _snprintf(pbuf, sizeof(pbuf), "Debian Broker: CONNECTED (%s:%d) [Job: %s]",
                      pstat.broker_host.c_str(), pstat.broker_port,
                      pstat.current_job_id.empty() ? "idle" : pstat.current_job_id.c_str());
        } else if (pstat.running && !pstat.broker_host.empty()) {
            _snprintf(pbuf, sizeof(pbuf), "Debian Broker: RECONNECTING (%s:%d - %s)",
                      pstat.broker_host.c_str(), pstat.broker_port,
                      pstat.last_error.empty() ? "waiting" : pstat.last_error.c_str());
        } else {
            _snprintf(pbuf, sizeof(pbuf), "Debian Broker: INI HOST EMPTY (Direct TCP Listening)");
        }
        conn_str = "Connection Status:  " + std::string(pbuf) + " | Direct TCP: " + app->server.GetStatusText();
    } else {
        conn_str = "Connection Status:  " + app->server.GetStatusText();
    }
    SetTextIfChanged(app->lblConn, app->cachedConnText, emlab::Utf8ToWide(conn_str));

    bool wl_running = app->workload.IsRunning();
    bool quiet_mode = app->config.GetSnapshot().quiet_during_experiment;
    if (sample_cpu_now && !(wl_running && quiet_mode)) {
        emlab::ResourceMetrics m = app->monitor.SampleMetrics();
        char cpu_buf[256];
        _snprintf(cpu_buf, sizeof(cpu_buf),
                  "System Telemetry:  CPU: %.1f%%   |   Physical RAM: %llu / %llu MB (%u%% used)   |   Uptime: %u s",
                  m.cpu_percent,
                  (unsigned long long)(m.used_phys_bytes / 1048576ULL),
                  (unsigned long long)(m.total_phys_bytes / 1048576ULL),
                  (unsigned)m.memory_load_percent,
                  (unsigned)m.uptime_seconds);
        SetTextIfChanged(app->lblCpu, app->cachedCpuText, emlab::Utf8ToWide(cpu_buf));
    } else if (wl_running && quiet_mode) {
        SetTextIfChanged(app->lblCpu, app->cachedCpuText,
                         L"System Telemetry:  [Quiet EM Measurement Mode Active — periodic OS telemetry paused]");
    }

    std::string exp_str = "Experiment Status:  " + app->workload.GetGuiStatusBanner();
    SetTextIfChanged(app->lblExp, app->cachedExpText, emlab::Utf8ToWide(exp_str));

    emlab::GuiTelemetrySnapshot snap = app->controller.GetGuiSnapshot();
    std::string op_str = "Most Recent Operation:  " + snap.last_operation;
    SetTextIfChanged(app->lblLastOp, app->cachedLastOpText, emlab::Utf8ToWide(op_str));

    SetTextIfChanged(app->edtOutput, app->cachedOutText,
                     emlab::Utf8ToWide(NormalizeCrlf(snap.last_output)), false);

    std::string log_text;
    size_t start_idx = (snap.recent_logs.size() > 80) ? (snap.recent_logs.size() - 80) : 0;
    for (size_t i = start_idx; i < snap.recent_logs.size(); ++i) {
        const emlab::ActivityLogEntry& e = snap.recent_logs[i];
        log_text += "[" + e.timestamp + "] (" + e.source + ") " +
                    e.operation + " -> " + e.status + "  " + e.summary + "\r\n";
    }
    SetTextIfChanged(app->edtLog, app->cachedLogText, emlab::Utf8ToWide(log_text), true);

    EnableWindow(app->btnStart, !app->server.IsListening());
    EnableWindow(app->btnStop, app->server.IsListening());
}

void LayoutChildControls(AppRuntime* app, int w, int h) {
    if (!app) return;
    const int pad = 12;
    const int content_w = (w > 2 * pad) ? (w - 2 * pad) : 100;

    int y = 10;
    MoveWindow(app->lblIp,     pad, y, content_w, 26, TRUE); y += 28;
    MoveWindow(app->lblConn,   pad, y, content_w, 20, TRUE); y += 22;
    MoveWindow(app->lblCpu,    pad, y, content_w, 20, TRUE); y += 22;
    MoveWindow(app->lblExp,    pad, y, content_w, 22, TRUE); y += 28;

    // Control buttons row
    int bx = pad;
    MoveWindow(app->btnStart,  bx, y, 125, 32, TRUE); bx += 132;
    MoveWindow(app->btnStop,   bx, y, 125, 32, TRUE); bx += 132;
    MoveWindow(app->btnReload, bx, y, 130, 32, TRUE); bx += 142;
    int emg_w = (w - pad - bx > 220) ? (w - pad - bx) : 220;
    MoveWindow(app->btnEmergency, bx, y, emg_w, 32, TRUE);
    y += 40;

    MoveWindow(app->lblLastOp, pad, y, content_w, 20, TRUE); y += 24;

    int remaining_h = h - y - pad;
    if (remaining_h < 120) remaining_h = 120;
    int out_h = (remaining_h - 44) / 2;
    int log_h = remaining_h - 44 - out_h;

    MoveWindow(app->lblOutHdr, pad, y, content_w, 18, TRUE); y += 20;
    MoveWindow(app->edtOutput, pad, y, content_w, out_h, TRUE); y += out_h + 6;
    MoveWindow(app->lblLogHdr, pad, y, content_w, 18, TRUE); y += 18;
    MoveWindow(app->edtLog,    pad, y, content_w, log_h, TRUE);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    AppRuntime* app = g_app;

    switch (msg) {
        case WM_CREATE: {
            app->hwndMain = hwnd;
            app->brushBg = CreateSolidBrush(RGB(242, 245, 249));
            app->brushCard = CreateSolidBrush(RGB(255, 255, 255));
            app->brushEmergency = CreateSolidBrush(RGB(188, 34, 28));

            app->fontTitle = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
            app->fontBold = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
            app->fontRegular = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                           DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
            app->fontMono = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, L"Lucida Console");

            HINSTANCE hInst = ((LPCREATESTRUCTW)lParam)->hInstance;

            app->lblIp = CreateWindowExW(0, L"STATIC", L"XP Host IPv4: ...",
                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 100, 24, hwnd, (HMENU)IDC_LBL_IP, hInst, NULL);
            app->lblConn = CreateWindowExW(0, L"STATIC", L"Connection Status: ...",
                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_CONN, hInst, NULL);
            app->lblCpu = CreateWindowExW(0, L"STATIC", L"System Telemetry: ...",
                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_CPU, hInst, NULL);
            app->lblExp = CreateWindowExW(0, L"STATIC", L"Experiment Status: IDLE",
                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 100, 22, hwnd, (HMENU)IDC_LBL_EXP, hInst, NULL);

            app->btnStart = CreateWindowExW(0, L"BUTTON", L"Start Listener",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 120, 30, hwnd, (HMENU)IDC_BTN_START_SRV, hInst, NULL);
            app->btnStop = CreateWindowExW(0, L"BUTTON", L"Stop Listener",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 120, 30, hwnd, (HMENU)IDC_BTN_STOP_SRV, hInst, NULL);
            app->btnReload = CreateWindowExW(0, L"BUTTON", L"Reload Config",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 120, 30, hwnd, (HMENU)IDC_BTN_RELOAD_CFG, hInst, NULL);
            app->btnEmergency = CreateWindowExW(0, L"BUTTON", L"EMERGENCY CANCEL EXPERIMENT",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 260, 30, hwnd, (HMENU)IDC_BTN_EMERGENCY, hInst, NULL);

            app->lblLastOp = CreateWindowExW(0, L"STATIC", L"Most Recent Operation: None",
                WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 100, 20, hwnd, (HMENU)IDC_LBL_LASTOP, hInst, NULL);

            app->lblOutHdr = CreateWindowExW(0, L"STATIC", L"Execution Output (Latest Diagnostic / Workload Result):",
                WS_CHILD | WS_VISIBLE, 0, 0, 100, 18, hwnd, NULL, hInst, NULL);
            app->edtOutput = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
                0, 0, 100, 100, hwnd, (HMENU)IDC_EDT_OUTPUT, hInst, NULL);

            app->lblLogHdr = CreateWindowExW(0, L"STATIC", L"Activity Log (Timestamped Remote & Local Operations):",
                WS_CHILD | WS_VISIBLE, 0, 0, 100, 18, hwnd, NULL, hInst, NULL);
            app->edtLog = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
                0, 0, 100, 100, hwnd, (HMENU)IDC_EDT_LOG, hInst, NULL);

            SendMessageW(app->lblIp, WM_SETFONT, (WPARAM)app->fontTitle, TRUE);
            SendMessageW(app->lblConn, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->lblCpu, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);
            SendMessageW(app->lblExp, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->lblLastOp, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->lblOutHdr, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->lblLogHdr, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->btnStart, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);
            SendMessageW(app->btnStop, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);
            SendMessageW(app->btnReload, WM_SETFONT, (WPARAM)app->fontRegular, TRUE);
            SendMessageW(app->btnEmergency, WM_SETFONT, (WPARAM)app->fontBold, TRUE);
            SendMessageW(app->edtOutput, WM_SETFONT, (WPARAM)app->fontMono, TRUE);
            SendMessageW(app->edtLog, WM_SETFONT, (WPARAM)app->fontMono, TRUE);

            app->controller.SetNotifyHwnd(hwnd);
            app->poller.SetNotifyHwnd(hwnd);
            SetTimer(hwnd, IDT_UI_TIMER, 2000, NULL); // Gentle 0.5 Hz refresh when idle
            RefreshGuiWidgets(app, true);
            return 0;
        }

        case WM_SIZE: {
            LayoutChildControls(app, LOWORD(lParam), HIWORD(lParam));
            return 0;
        }

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 680;
            mmi->ptMinTrackSize.y = 480;
            return 0;
        }

        case WM_DRAWITEM: {
            LPDRAWITEMSTRUCT dis = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
            if (dis && dis->CtlID == IDC_BTN_EMERGENCY) {
                bool pressed = (dis->itemState & ODS_SELECTED) != 0;
                COLORREF bg = pressed ? RGB(140, 20, 16) : RGB(192, 36, 30);
                HBRUSH br = CreateSolidBrush(bg);
                FillRect(dis->hDC, &dis->rcItem, br);
                DeleteObject(br);

                FrameRect(dis->hDC, &dis->rcItem, (HBRUSH)GetStockObject(BLACK_BRUSH));
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, RGB(255, 255, 255));
                HGDIOBJ old_font = SelectObject(dis->hDC, app->fontBold);
                RECT trc = dis->rcItem;
                if (pressed) OffsetRect(&trc, 1, 1);
                DrawTextW(dis->hDC, L"EMERGENCY CANCEL EXPERIMENT", -1, &trc,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                SelectObject(dis->hDC, old_font);
                return TRUE;
            }
            break;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wParam;
            HWND hCtl = (HWND)lParam;
            if (hCtl == app->edtOutput || hCtl == app->edtLog) {
                SetBkColor(hdc, RGB(255, 255, 255));
                SetTextColor(hdc, RGB(20, 28, 38));
                return (LRESULT)app->brushCard;
            }
            SetBkMode(hdc, TRANSPARENT);
            if (hCtl == app->lblIp) {
                SetTextColor(hdc, RGB(15, 56, 112));
            } else if (hCtl == app->lblExp && app->workload.IsRunning()) {
                SetTextColor(hdc, RGB(180, 34, 28));
            } else if (hCtl == app->lblConn) {
                SetTextColor(hdc, app->server.IsListening() ? RGB(0, 112, 74) : RGB(160, 50, 30));
            } else {
                SetTextColor(hdc, RGB(30, 40, 52));
            }
            return (LRESULT)app->brushBg;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == IDC_BTN_START_SRV) {
                emlab::AgentConfig snap = app->config.GetSnapshot();
                std::string err;
                if (!app->server.Start(snap.bind_address, snap.port, err)) {
                    app->controller.AppendActivityLog("gui", "start_server", "error", err);
                    MessageBoxW(hwnd, emlab::Utf8ToWide("Failed to start listener:\n" + err).c_str(),
                                L"EMLabAgent Listener Error", MB_ICONERROR | MB_OK);
                }
                RefreshGuiWidgets(app, false);
                return 0;
            }
            if (id == IDC_BTN_STOP_SRV) {
                app->server.Stop();
                app->controller.AppendActivityLog("gui", "stop_server", "ok", "TCP listener stopped by user");
                RefreshGuiWidgets(app, false);
                return 0;
            }
            if (id == IDC_BTN_RELOAD_CFG) {
                std::string err;
                if (app->config.Reload(err)) {
                    app->controller.AppendActivityLog("gui", "reload_config", "ok", "Reloaded emlab_config.ini");
                } else {
                    app->controller.AppendActivityLog("gui", "reload_config", "error", err);
                    MessageBoxW(hwnd, emlab::Utf8ToWide("Config reload failed:\n" + err).c_str(),
                                L"Config Error", MB_ICONWARNING | MB_OK);
                }
                RefreshGuiWidgets(app, false);
                return 0;
            }
            if (id == IDC_BTN_EMERGENCY) {
                app->controller.EmergencyStopAll("local_gui_button");
                RefreshGuiWidgets(app, true);
                return 0;
            }
            break;
        }

        case WM_TIMER: {
            if (wParam == IDT_UI_TIMER) {
                RefreshGuiWidgets(app, true);
                return 0;
            }
            break;
        }

        case WM_EMLAB_REFRESH: {
            RefreshGuiWidgets(app, false);
            return 0;
        }

        case WM_CLOSE: {
            KillTimer(hwnd, IDT_UI_TIMER);
            app->controller.SetNotifyHwnd(NULL);
            app->poller.SetNotifyHwnd(NULL);
            app->controller.EmergencyStopAll("window_close");
            app->poller.Stop();
            app->server.Stop();
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            if (app->fontTitle) DeleteObject(app->fontTitle);
            if (app->fontBold) DeleteObject(app->fontBold);
            if (app->fontRegular) DeleteObject(app->fontRegular);
            if (app->fontMono) DeleteObject(app->fontMono);
            if (app->brushBg) DeleteObject(app->brushBg);
            if (app->brushCard) DeleteObject(app->brushCard);
            if (app->brushEmergency) DeleteObject(app->brushEmergency);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct CliArgs {
    bool headless;
    int port_override;
    std::wstring config_path;
    int max_runtime_sec;

    CliArgs() : headless(false), port_override(0), max_runtime_sec(0) {}
};

CliArgs ParseCommandLineW() {
    CliArgs out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return out;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--headless" || a == L"--no-gui" || a == L"-headless") {
            out.headless = true;
        } else if ((a == L"--port" || a == L"-p") && i + 1 < argc) {
            out.port_override = _wtoi(argv[++i]);
        } else if ((a == L"--config" || a == L"-c") && i + 1 < argc) {
            out.config_path = argv[++i];
        } else if (a == L"--max-runtime-sec" && i + 1 < argc) {
            out.max_runtime_sec = _wtoi(argv[++i]);
        }
    }
    LocalFree(argv);
    return out;
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        MessageBoxW(NULL, L"WSAStartup(2.2) failed.", L"EMLabAgent Error", MB_ICONERROR | MB_OK);
        return 1;
    }

    CliArgs cli = ParseCommandLineW();
    AppRuntime app;
    g_app = &app;

    std::string cfg_err;
    if (!app.config.Initialize(cli.config_path, cli.port_override, cfg_err)) {
        if (!cli.headless) {
            MessageBoxW(NULL, emlab::Utf8ToWide("Configuration error:\n" + cfg_err).c_str(),
                        L"EMLabAgent Error", MB_ICONERROR | MB_OK);
        }
        WSACleanup();
        return 2;
    }

    emlab::AgentConfig snap = app.config.GetSnapshot();
    std::string srv_err;
    bool srv_ok = app.server.Start(snap.bind_address, snap.port, srv_err);
    if (!srv_ok) {
        app.controller.AppendActivityLog("startup", "start_server", "error", srv_err);
    }

    std::string poller_err;
    if (snap.broker_enabled) {
        if (!app.poller.Start(poller_err)) {
            app.controller.AppendActivityLog("startup", "start_poller", "error", poller_err);
        } else {
            app.controller.AppendActivityLog("startup", "start_poller", "ok", "Outbound Debian poller active");
        }
    }

    if (cli.headless) {
        if (!srv_ok) {
            WSACleanup();
            return 3;
        }
        DWORD start_tick = GetTickCount();
        while (app.server.IsListening()) {
            Sleep(200);
            if (cli.max_runtime_sec > 0) {
                DWORD elapsed_s = (GetTickCount() - start_tick) / 1000;
                if ((int)elapsed_s >= cli.max_runtime_sec) {
                    break;
                }
            }
        }
        app.controller.EmergencyStopAll("headless_shutdown");
        app.poller.Stop();
        app.server.Stop();
        WSACleanup();
        return 0;
    }

    INITCOMMONCONTROLSEX icc;
    memset(&icc, 0, sizeof(icc));
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    const wchar_t* kClassName = L"EMLabAgentXPMainWindow";
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(242, 245, 249));
    wc.lpszClassName = kClassName;
    wc.hIconSm = LoadIconW(NULL, IDI_APPLICATION);

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"RegisterClassExW failed.", L"EMLabAgent Error", MB_ICONERROR | MB_OK);
        app.server.Stop();
        WSACleanup();
        return 4;
    }

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"EMLabAgent v1.0 — Math 350 Windows XP Remote Experiment Agent",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 800, 580,
        NULL, NULL, hInstance, NULL);

    if (!hwnd) {
        MessageBoxW(NULL, L"CreateWindowExW failed.", L"EMLabAgent Error", MB_ICONERROR | MB_OK);
        app.server.Stop();
        WSACleanup();
        return 5;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    if (!srv_ok) {
        MessageBoxW(hwnd,
                    emlab::Utf8ToWide("Warning: TCP listener could not bind port:\n" + srv_err +
                                      "\nYou can edit emlab_config.ini and click Start Listener.").c_str(),
                    L"EMLabAgent Port Warning", MB_ICONWARNING | MB_OK);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    DeleteObject(wc.hbrBackground);
    g_app = NULL;
    WSACleanup();
    return static_cast<int>(msg.wParam);
}
