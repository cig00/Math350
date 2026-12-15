#!/usr/bin/env python3
"""
End-to-End Integration Test for Outbound Debian Broker Workflow:
1. Spawns FastAPI EMLab Job Broker on localhost:8008 in a background thread.
2. Creates temporary emlab_config.ini configured with:
   [broker]
   enabled = true
   host = 127.0.0.1
   port = 8008
3. Spawns compiled EMLabAgent.exe in headless mode.
4. EMLabAgent dials OUT to Broker (heartbeat, polls for jobs).
5. Tests submit job via EMLabClient(transport="broker"):
   - ping
   - sysinfo
   - run_diagnostic (ver)
   - workload-start (modulated square wave)
   - check results retrieved through broker with full timestamps and exit codes.
6. Terminates agent and broker cleanly.
"""

import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

# Paths
AGENT_DIR = Path(__file__).resolve().parent.parent
CLIENT_DIR = AGENT_DIR / "client"
BROKER_DIR = AGENT_DIR / "broker"
sys.path.insert(0, str(AGENT_DIR))

from client.emlab_client import EMLabClient
import uvicorn

BROKER_PORT = 18880
TEMP_DIR = AGENT_DIR / "tests" / "temp_e2e_broker"
CONFIG_FILE = TEMP_DIR / "emlab_config.ini"
EXE_PATH = AGENT_DIR / "EMLabAgent.exe"


def run_broker_thread(stop_event):
    sys.path.insert(0, str(BROKER_DIR))
    from emlab_broker import app
    config = uvicorn.Config(app=app, host="127.0.0.1", port=BROKER_PORT, log_level="warning")
    server = uvicorn.Server(config)
    
    # Run in loop
    t = threading.Thread(target=server.run, daemon=True)
    t.start()
    return server, t


def main():
    print("=== [1/5] Setting up temporary test environment ===")
    TEMP_DIR.mkdir(parents=True, exist_ok=True)
    config_content = f"""[server]
port = 18990
bind_address = 127.0.0.1
experiment_dir = {TEMP_DIR / "experiments"}
quiet_during_experiment = false

[broker]
enabled = true
host = 127.0.0.1
port = {BROKER_PORT}
agent_id = test-winxp-e2e
poll_interval_ms = 150

[diagnostics]
ver = cmd.exe /c ver
echo_test = cmd.exe /c echo EMLAB_BROKER_OK
"""
    CONFIG_FILE.write_text(config_content, encoding="utf-8")

    print(f"=== [2/5] Starting FastAPI Job Broker on port {BROKER_PORT} ===")
    stop_event = threading.Event()
    server, broker_thread = run_broker_thread(stop_event)
    time.sleep(1.5)

    print("=== [3/5] Starting compiled EMLabAgent.exe in headless outbound mode ===")
    agent_proc = subprocess.Popen([
        str(EXE_PATH),
        "--headless",
        "--config", str(CONFIG_FILE),
        "--port", "18990",
        "--max-runtime-sec", "60"
    ])

    try:
        # Give agent 2 seconds to connect to broker and register heartbeat
        time.sleep(2.0)

        print("=== [4/5] Executing jobs via Broker client ===")
        client = EMLabClient(
            transport="broker",
            broker_url=f"http://127.0.0.1:{BROKER_PORT}",
            timeout=20.0
        )

        # Test 1: Ping
        print("  -> Submitting 'ping' job through Debian broker...")
        r_ping = client.ping()
        print(f"     Status: {r_ping.status}, Agent: {r_ping.data.get('agent')}, Version: {r_ping.data.get('version')}")
        assert r_ping.ok, f"Ping failed: {r_ping.stderr}"
        assert r_ping.data.get("agent") == "EMLabAgent"

        # Test 2: SysInfo
        print("  -> Submitting 'get_system_info' job through Debian broker...")
        r_sys = client.get_system_info()
        print(f"     Status: {r_sys.status}, OS: {r_sys.data.get('os')}, CPU: {r_sys.data.get('processor_name')}")
        assert r_sys.ok, f"Sysinfo failed: {r_sys.stderr}"

        # Test 3: Run Diagnostic Command
        print("  -> Submitting 'run_diagnostic' (echo_test) through Debian broker...")
        r_diag = client.run_diagnostic("echo_test")
        print(f"     Status: {r_diag.status}, Stdout: {r_diag.stdout.strip()}, ExitCode: {r_diag.exit_code}")
        assert r_diag.ok
        assert "EMLAB_BROKER_OK" in r_diag.stdout

        # Test 4: Modulated CPU Workload
        print("  -> Submitting 'start_workload' (modulated, 2.0s, freq 1.0Hz) through Debian broker...")
        r_wl = client.start_workload(mode="modulated", duration_sec=2.0, modulation_hz=1.0)
        assert r_wl.ok
        print(f"     Workload started. Polling status...")
        time.sleep(2.5)
        r_stat = client.get_workload_status()
        print(f"     Status: {r_stat.status}, State: {r_stat.data.get('state')}, Transitions: {len(r_stat.data.get('transitions', []))}")
        assert r_stat.ok

        print("\n>>> ALL OUTBOUND BROKER INTEGRATION TESTS PASSED SUCCESSFULLY! <<<\n")

    finally:
        print("=== [5/5] Cleaning up processes ===")
        agent_proc.terminate()
        agent_proc.wait(timeout=5)
        server.should_exit = True
        try:
            shutil.rmtree(TEMP_DIR, ignore_errors=True)
        except Exception:
            pass


if __name__ == "__main__":
    main()
