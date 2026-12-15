#!/usr/bin/env python3
"""
Comprehensive Automated Validation Suite for EMLabAgent.exe & Python/CLI Clients.

Covers:
  1. PE32 header & static import-table audit for 32-bit Windows XP SP3 (NT 5.01 x86)
     compatibility (zero external runtime DLLs, zero Vista+ statically imported symbols).
  2. Dual-transport communication protocol (HTTP/1.1 JSON + raw TCP NDJSON).
  3. System/CPU inspection, CPU/RAM metrics, and running process enumeration.
  4. Approved diagnostic execution, stdout/stderr/exit_code capture, live config reload,
     allowlist enforcement, and process timeout handling.
  5. Registered experimental program lifecycle (start, list, stop).
  6. Native modulated & continuous CPU workloads, autonomous transition timestamping,
     transition jitter bounds, and post-experiment CSV/JSON artifact generation.
  7. Graceful workload cancellation and full emergency stop.
  8. Experiment directory file upload/download/list/delete and path-traversal jail.
  9. Command-line client (`emlab_cli.py`) end-to-end execution.
"""

from __future__ import annotations

import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Dict, List, Set, Tuple

PROJECT_DIR = Path(__file__).resolve().parent.parent
if str(PROJECT_DIR) not in sys.path:
    sys.path.insert(0, str(PROJECT_DIR))

from client.emlab_client import EMLabClient

AGENT_EXE = PROJECT_DIR / "EMLabAgent.exe"
CLI_SCRIPT = PROJECT_DIR / "client" / "emlab_cli.py"

# Base system DLLs guaranteed present on a clean 32-bit Windows XP SP3 install
XP_SP3_ALLOWED_DLLS: Set[str] = {
    "kernel32.dll",
    "user32.dll",
    "gdi32.dll",
    "advapi32.dll",
    "shell32.dll",
    "comctl32.dll",
    "ws2_32.dll",
}

# Vista+ (NT 6.0+) APIs that MUST NOT appear as static imports on Windows XP SP3
VISTA_PLUS_FORBIDDEN_IMPORTS: Set[str] = {
    "GetTickCount64",
    "InitializeCriticalSectionEx",
    "AcquireSRWLockExclusive",
    "AcquireSRWLockShared",
    "ReleaseSRWLockExclusive",
    "ReleaseSRWLockShared",
    "SleepConditionVariableCS",
    "SleepConditionVariableSRW",
    "WakeConditionVariable",
    "WakeAllConditionVariable",
    "InitOnceExecuteOnce",
    "CancelIoEx",
    "CreateEventExA",
    "CreateEventExW",
    "CreateMutexExW",
    "CreateSemaphoreExW",
    "CreateWaitableTimerExW",
    "GetSystemTimePreciseAsFileTime",
    "SetThreadStackGuarantee",
    "LCMapStringEx",
    "CompareStringEx",
    "GetLocaleInfoEx",
    "IsValidLocaleName",
    "RegGetValueA",
    "RegGetValueW",
    "K32GetProcessMemoryInfo",
    "K32EnumProcesses",
    "inet_pton",
    "InetPtonW",
    "inet_ntop",
    "InetNtopW",
    "WSAPoll",
    "BCryptGenRandom",
    "SHGetKnownFolderPath",
}


def parse_pe32_headers_and_imports(exe_path: Path) -> Tuple[Dict[str, int], Dict[str, List[str]]]:
    """Minimal pure-Python PE32 header and import-directory parser."""
    data = exe_path.read_bytes()
    if data[:2] != b"MZ":
        raise AssertionError("Not a valid MZ executable")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise AssertionError("Missing PE\\0\\0 signature")

    machine, num_sections, _, _, _, opt_hdr_size, characteristics = struct.unpack_from(
        "<HHIIIHH", data, pe_off + 4
    )
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic != 0x010B:
        raise AssertionError(f"Expected PE32 magic 0x010B (32-bit), got 0x{magic:04X}")

    os_major, os_minor = struct.unpack_from("<HH", data, opt_off + 40)
    sub_major, sub_minor = struct.unpack_from("<HH", data, opt_off + 48)
    subsystem, dll_chars = struct.unpack_from("<HH", data, opt_off + 68)
    import_rva, import_size = struct.unpack_from("<II", data, opt_off + 96 + 8)

    sec_off = opt_off + opt_hdr_size
    sections = []
    for i in range(num_sections):
        s_base = sec_off + i * 40
        name = data[s_base : s_base + 8].rstrip(b"\x00").decode("ascii", errors="replace")
        vsize, vrva, raw_size, raw_ptr = struct.unpack_from("<IIII", data, s_base + 8)
        sections.append((name, vrva, max(vsize, raw_size), raw_ptr))

    def rva_to_off(rva: int) -> int:
        for _, vrva, span, raw_ptr in sections:
            if vrva <= rva < vrva + span:
                return raw_ptr + (rva - vrva)
        raise ValueError(f"Cannot map RVA 0x{rva:X}")

    def read_cstr(off: int) -> str:
        end = data.index(b"\x00", off)
        return data[off:end].decode("ascii", errors="replace")

    imports: Dict[str, List[str]] = {}
    if import_rva and import_size:
        desc_off = rva_to_off(import_rva)
        while True:
            ilt_rva, _, _, name_rva, iat_rva = struct.unpack_from("<IIIII", data, desc_off)
            desc_off += 20
            if ilt_rva == 0 and name_rva == 0 and iat_rva == 0:
                break
            dll_name = read_cstr(rva_to_off(name_rva))
            thunk_rva = ilt_rva if ilt_rva != 0 else iat_rva
            thunk_off = rva_to_off(thunk_rva)
            funcs: List[str] = []
            while True:
                entry = struct.unpack_from("<I", data, thunk_off)[0]
                thunk_off += 4
                if entry == 0:
                    break
                if entry & 0x80000000:
                    funcs.append(f"ordinal_{entry & 0xFFFF}")
                else:
                    hint_name_off = rva_to_off(entry)
                    funcs.append(read_cstr(hint_name_off + 2))
            imports[dll_name] = funcs

    headers = {
        "machine": machine,
        "characteristics": characteristics,
        "magic": magic,
        "os_major": os_major,
        "os_minor": os_minor,
        "sub_major": sub_major,
        "sub_minor": sub_minor,
        "subsystem": subsystem,
        "dll_characteristics": dll_chars,
    }
    return headers, imports


def find_free_tcp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


class TestEMLabAgentSuite(unittest.TestCase):
    proc: subprocess.Popen
    temp_dir: Path
    port: int
    client: EMLabClient

    @classmethod
    def setUpClass(cls) -> None:
        if not AGENT_EXE.exists():
            raise RuntimeError(f"EMLabAgent.exe not found at {AGENT_EXE}. Build it first.")

        cls.temp_dir = Path(tempfile.mkdtemp(prefix="emlab_xp_test_"))
        cls.agent_copy = cls.temp_dir / "EMLabAgent.exe"
        shutil.copy2(AGENT_EXE, cls.agent_copy)

        cls.port = find_free_tcp_port()
        cls.proc = subprocess.Popen(
            [
                str(cls.agent_copy),
                "--headless",
                "--port",
                str(cls.port),
                "--max-runtime-sec",
                "120",
            ],
            cwd=str(cls.temp_dir),
        )
        cls.client = EMLabClient(host="127.0.0.1", port=cls.port, timeout=15.0)

        # Wait for listener readiness
        deadline = time.monotonic() + 8.0
        ready = False
        while time.monotonic() < deadline:
            try:
                r = cls.client.ping()
                if r.ok:
                    ready = True
                    break
            except Exception:
                time.sleep(0.1)
        if not ready:
            cls.tearDownClass()
            raise RuntimeError("EMLabAgent.exe failed to become ready in headless test mode")

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "proc") and cls.proc is not None:
            if cls.proc.poll() is None:
                try:
                    cls.client.emergency_stop()
                except Exception:
                    pass
                cls.proc.terminate()
                try:
                    cls.proc.wait(timeout=5.0)
                except subprocess.TimeoutExpired:
                    cls.proc.kill()
        if hasattr(cls, "temp_dir") and cls.temp_dir.exists():
            shutil.rmtree(cls.temp_dir, ignore_errors=True)

    def test_01_pe_xp_binary_compatibility(self) -> None:
        headers, imports = parse_pe32_headers_and_imports(AGENT_EXE)

        # 1. 32-bit x86 machine + PE32 + Windows GUI subsystem + OS/Subsystem 5.01 (Windows XP)
        self.assertEqual(headers["machine"], 0x014C, "Binary must be 32-bit IMAGE_FILE_MACHINE_I386")
        self.assertEqual(headers["magic"], 0x010B, "Binary must be 32-bit PE32")
        self.assertEqual(headers["subsystem"], 2, "Binary must use WINDOWS_GUI subsystem (no console flash)")
        self.assertEqual((headers["os_major"], headers["os_minor"]), (5, 1), "OS version must be 5.01 (Windows XP)")
        self.assertEqual(
            (headers["sub_major"], headers["sub_minor"]),
            (5, 1),
            "Subsystem version must be 5.01 so Windows XP SP3 loads the executable",
        )

        # 2. Only standard Windows XP SP3 system DLLs allowed (zero external CRT/Redist DLLs)
        imported_dlls_lower = {dll.lower() for dll in imports.keys()}
        unexpected_dlls = imported_dlls_lower - XP_SP3_ALLOWED_DLLS
        self.assertEqual(
            unexpected_dlls,
            set(),
            f"Unexpected non-XP or external runtime DLL dependencies found: {unexpected_dlls}",
        )

        # 3. Audit every statically imported symbol against Vista+ APIs
        bad_symbols = []
        for dll, funcs in imports.items():
            for fn in funcs:
                if fn in VISTA_PLUS_FORBIDDEN_IMPORTS:
                    bad_symbols.append(f"{dll}!{fn}")
        self.assertEqual(
            bad_symbols,
            [],
            f"Found Vista+ static imports that would fail on Windows XP SP3: {bad_symbols}",
        )

    def test_02_http_and_raw_tcp_transports(self) -> None:
        # Auto-generated portable files next to executable
        self.assertTrue((self.temp_dir / "emlab_config.ini").exists())
        self.assertTrue((self.temp_dir / "experiments").is_dir())

        for transport in ("http", "raw"):
            cli = EMLabClient(host="127.0.0.1", port=self.port, transport=transport)
            resp = cli.request("ping", request_id=f"test-{transport}-01", raise_on_error=True)
            self.assertEqual(resp.request_id, f"test-{transport}-01")
            self.assertEqual(resp.status, "ok")
            self.assertEqual(resp.stdout, "pong")
            self.assertEqual(resp.stderr, "")
            self.assertEqual(resp.exit_code, 0)
            self.assertTrue(resp.start_timestamp.endswith("Z"))
            self.assertTrue(resp.completion_timestamp.endswith("Z"))
            self.assertGreaterEqual(resp.duration_ms, 0.0)
            self.assertEqual(resp.data["agent"], "EMLabAgent")

    def test_03_sysinfo_metrics_and_processes(self) -> None:
        info = self.client.get_system_info().raise_for_status()
        self.assertEqual(info.data["os"]["agent_binary_bits"], 32)
        self.assertGreaterEqual(info.data["cpu"]["logical_cores"], 1)
        self.assertGreater(info.data["cpu"]["qpc_frequency_hz"], 1000)
        self.assertTrue(len(info.data["ipv4_addresses"]) >= 1)

        metrics = self.client.get_metrics().raise_for_status()
        self.assertGreater(metrics.data["total_phys_mb"], 64.0)
        self.assertGreaterEqual(metrics.data["cpu_percent"], 0.0)
        self.assertLessEqual(metrics.data["cpu_percent"], 100.0)

        procs = self.client.list_processes().raise_for_status()
        self.assertGreater(procs.data["count"], 5)
        pids = {p["pid"] for p in procs.data["processes"]}
        self.assertIn(self.proc.pid, pids)

    def test_04_diagnostics_allowlist_and_timeout(self) -> None:
        # Approved built-in diagnostic
        r_ver = self.client.run_diagnostic("ver").raise_for_status()
        self.assertIn("Windows", r_ver.stdout)
        self.assertEqual(r_ver.exit_code, 0)

        # Unapproved command must be rejected
        r_bad = self.client.run_diagnostic("unapproved_shell_cmd")
        self.assertEqual(r_bad.status, "error")
        self.assertEqual(r_bad.exit_code, 126)

        # Extend local config with custom error & timeout diagnostics and hot-reload
        cfg_file = self.temp_dir / "emlab_config.ini"
        orig_cfg = cfg_file.read_text(encoding="utf-8")
        extra_cfg = (
            orig_cfg.replace(
                "[programs]",
                "test_stderr_7 = cmd.exe /c echo diag_err_line 1>&2 & exit /b 7\r\n"
                "test_slow_timeout = cmd.exe /c ping -n 6 127.0.0.1 >nul\r\n\r\n[programs]",
            )
        )
        cfg_file.write_text(extra_cfg, encoding="utf-8")
        self.client.reload_config().raise_for_status()

        # Verify stderr + nonzero exit code capture
        r_err = self.client.run_diagnostic("test_stderr_7")
        self.assertEqual(r_err.status, "error")
        self.assertEqual(r_err.exit_code, 7)
        self.assertIn("diag_err_line", r_err.stderr)

        # Verify timeout enforcement & clean termination
        r_to = self.client.run_diagnostic("test_slow_timeout", timeout_ms=450)
        self.assertEqual(r_to.status, "timeout")
        self.assertTrue(r_to.data.get("timed_out"))
        self.assertLess(r_to.duration_ms, 3000.0)

    def test_05_managed_experimental_programs(self) -> None:
        started = self.client.start_program("cmd_sleep_5s").raise_for_status()
        inst_id = started.data["instance_id"]
        self.assertTrue(started.data["running"])
        self.assertGreater(started.data["pid"], 0)

        listed = self.client.list_programs().raise_for_status()
        matching = [p for p in listed.data["programs"] if p["instance_id"] == inst_id]
        self.assertEqual(len(matching), 1)
        self.assertTrue(matching[0]["running"])

        stopped = self.client.stop_program(inst_id).raise_for_status()
        self.assertEqual(stopped.data["stopped_count"], 1)

        listed_after = self.client.list_programs().raise_for_status()
        matching_after = [p for p in listed_after.data["programs"] if p["instance_id"] == inst_id]
        self.assertFalse(matching_after[0]["running"])

    def test_06_modulated_workload_and_transitions(self) -> None:
        # 1.6-second square-wave workload at 2.5 Hz (200 ms BUSY / 200 ms IDLE -> 4 full cycles = 8 phases + COMPLETED)
        start = self.client.start_workload(
            mode="modulated",
            duration_ms=1600,
            modulation_hz=2.5,
            duty_cycle=0.5,
            threads=2,
            kernel="mixed",
            experiment_id="unit_mod_2p5hz",
            tag="automated_test",
        ).raise_for_status()
        self.assertEqual(start.data["busy_ms"], 200)
        self.assertEqual(start.data["idle_ms"], 200)

        # Sleep locally without network polling during the experiment, then query completion
        time.sleep(2.1)
        final = self.client.wait_for_workload(poll_interval_sec=0.2, timeout_sec=5.0, include_transitions=True)
        self.assertEqual(final.data["state"], "completed")
        self.assertGreater(final.data["total_work_chunks"], 100)

        transitions = final.data["transitions"]
        phases = [t["phase"] for t in transitions]
        self.assertEqual(phases[0], "BUSY")
        self.assertEqual(phases[1], "IDLE")
        self.assertEqual(phases[2], "BUSY")
        self.assertEqual(phases[-1], "COMPLETED")
        self.assertEqual(len(transitions), 9)  # 4*(BUSY, IDLE) + COMPLETED

        # Verify drift-free transition accuracy (each transition within 35 ms even on shared VM)
        for tr in transitions:
            self.assertLess(abs(tr["jitter_us"]), 35000, f"Excessive transition jitter: {tr}")

        # Verify post-run CSV & JSON artifacts saved to experiments/
        csv_name = final.data["saved_csv_file"]
        json_name = final.data["saved_json_file"]
        self.assertTrue((self.temp_dir / "experiments" / csv_name).exists())
        self.assertTrue((self.temp_dir / "experiments" / json_name).exists())

    def test_07_workload_cancellation_and_emergency_stop(self) -> None:
        self.client.start_workload(
            mode="continuous",
            duration_sec=30.0,
            threads=2,
            kernel="int_alu",
            experiment_id="unit_cancel_test",
        ).raise_for_status()
        time.sleep(0.30)
        mid = self.client.get_workload_status(include_transitions=False).raise_for_status()
        self.assertTrue(mid.data["running"])

        t0 = time.monotonic()
        cancelled = self.client.cancel_workload().raise_for_status()
        cancel_latency = time.monotonic() - t0
        self.assertLess(cancel_latency, 1.0)
        self.assertEqual(cancelled.data["state"], "cancelled")
        self.assertFalse(cancelled.data["running"])

        # Test combined emergency_stop (active workload + active program)
        self.client.start_program("cmd_sleep_5s").raise_for_status()
        self.client.start_workload(mode="modulated", duration_sec=20.0, modulation_hz=0.5, threads=1).raise_for_status()
        time.sleep(0.20)
        emg = self.client.emergency_stop().raise_for_status()
        self.assertTrue(emg.data["workload"]["was_running"])
        self.assertGreaterEqual(emg.data["stopped_programs_count"], 1)

    def test_08_file_transfer_and_path_jail(self) -> None:
        # Text config upload/download
        cfg_json = json.dumps({"center_freq_mhz": 100.0, "mod_hz": 0.5}, indent=2)
        self.client.upload_file("exp_plan.json", content=cfg_json).raise_for_status()
        dl_txt = self.client.download_file("exp_plan.json").raise_for_status()
        self.assertEqual(dl_txt.data["content"], cfg_json)

        # Binary file upload/download
        raw_bin = bytes(range(256)) * 16
        self.client.upload_file("iq_ snippet.bin".replace(" ", "_"), content=raw_bin).raise_for_status()
        out_bin_path = self.temp_dir / "downloaded.bin"
        self.client.download_file("iq__snippet.bin", dest_path=out_bin_path).raise_for_status()
        self.assertEqual(out_bin_path.read_bytes(), raw_bin)

        listing = self.client.list_files().raise_for_status()
        names = {f["filename"] for f in listing.data["files"]}
        self.assertIn("exp_plan.json", names)
        self.assertIn("iq__snippet.bin", names)

        self.client.delete_file("iq__snippet.bin").raise_for_status()

        # Path traversal attempts MUST fail
        bad1 = self.client.upload_file("../escape.txt", content="nope")
        self.assertEqual(bad1.status, "error")
        bad2 = self.client.download_file("..\\emlab_config.ini")
        self.assertEqual(bad2.status, "error")

    def test_09_cli_client_end_to_end(self) -> None:
        res = subprocess.run(
            [
                sys.executable,
                str(CLI_SCRIPT),
                "--host",
                "127.0.0.1",
                "--port",
                str(self.port),
                "--json",
                "sysinfo",
            ],
            capture_output=True,
            text=True,
            timeout=15.0,
        )
        self.assertEqual(res.returncode, 0, msg=res.stderr)
        parsed = json.loads(res.stdout)
        self.assertEqual(parsed["status"], "ok")
        self.assertEqual(parsed["data"]["os"]["agent_binary_bits"], 32)


if __name__ == "__main__":
    unittest.main(verbosity=2)
