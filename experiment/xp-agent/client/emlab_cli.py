#!/usr/bin/env python3
"""
Command-Line Client for EMLabAgent.exe (Windows XP Remote Experiment Agent).

Examples:
  python client/emlab_cli.py --host 192.168.1.42 ping
  python client/emlab_cli.py --host 192.168.1.42 sysinfo
  python client/emlab_cli.py --host 192.168.1.42 diag ipconfig
  python client/emlab_cli.py --host 192.168.1.42 workload-start --mode modulated --duration 60 --freq 0.5 --threads 2
  python client/emlab_cli.py --host 192.168.1.42 workload-status
  python client/emlab_cli.py --host 192.168.1.42 workload-cancel
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

# Allow running directly as `python client/emlab_cli.py` or as module
THIS_DIR = Path(__file__).resolve().parent
if str(THIS_DIR.parent) not in sys.path:
    sys.path.insert(0, str(THIS_DIR.parent))

from client.emlab_client import DEFAULT_PORT, EMLabClient, EMLabError, EMLabResponse


def print_response(resp: EMLabResponse, json_only: bool = False) -> None:
    if json_only:
        print(json.dumps(resp.raw, indent=2))
        return

    print(
        f"[{resp.status.upper()}] op={resp.operation} id={resp.request_id} "
        f"exit={resp.exit_code} dur={resp.duration_ms:.2f}ms "
        f"({resp.start_timestamp} -> {resp.completion_timestamp})"
    )
    if resp.stderr:
        print("--- STDERR ---")
        print(resp.stderr.rstrip())
    if resp.stdout:
        print("--- STDOUT ---")
        print(resp.stdout.rstrip())
    if resp.data:
        print("--- DATA ---")
        print(json.dumps(resp.data, indent=2))


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="emlab_cli",
        description="Remote CLI controller for EMLabAgent.exe on Windows XP SP3",
    )
    p.add_argument("--host", default="127.0.0.1", help="Windows XP IPv4 address (default: 127.0.0.1)")
    p.add_argument("--port", type=int, default=DEFAULT_PORT, help=f"TCP port (default: {DEFAULT_PORT})")
    p.add_argument("--timeout", type=float, default=30.0, help="Socket timeout in seconds")
    p.add_argument("--transport", choices=["http", "raw", "broker"], default="http", help="Transport protocol (use 'broker' to route via Debian VM)")
    p.add_argument("--broker-url", default=None, help="Base URL of Debian Job Broker (e.g. http://34.x.y.z:8000)")
    p.add_argument("--json", action="store_true", help="Output raw JSON response envelope only")

    sub = p.add_subparsers(dest="cmd", required=True)

    sub.add_parser("ping", help="Check connectivity and agent status")
    sub.add_parser("sysinfo", help="Retrieve OS, processor, core count, MHz, and IPv4 info")
    sub.add_parser("metrics", help="Sample CPU and physical/virtual memory utilization")
    sub.add_parser("ps", help="List running processes on the Windows XP computer")
    sub.add_parser("config", help="List approved diagnostics, registered programs, and paths")
    sub.add_parser("reload-config", help="Reload emlab_config.ini on Windows XP")
    sub.add_parser("logs", help="Retrieve timestamped agent activity logs")

    p_diag = sub.add_parser("diag", help="Execute an approved diagnostic command")
    p_diag.add_argument("name", help="Diagnostic alias from [diagnostics] (e.g. ipconfig, ver, netstat)")
    p_diag.add_argument("--timeout-ms", type=int, default=15000, help="Execution timeout in ms")

    p_pstart = sub.add_parser("prog-start", help="Start a registered experimental program")
    p_pstart.add_argument("name", help="Program alias from [programs]")
    p_pstart.add_argument("--args", default="", help="Optional safe command-line arguments")

    p_pstop = sub.add_parser("prog-stop", help="Stop a running experimental program")
    p_pstop.add_argument("target", help="instance_id (e.g. prog-0001), program alias, PID, or 'all'")

    sub.add_parser("prog-list", help="List started experimental programs and their status")

    p_ws = sub.add_parser("workload-start", help="Start a controlled deterministic CPU workload")
    p_ws.add_argument("--mode", choices=["modulated", "continuous"], default="modulated")
    p_ws.add_argument("--duration", type=float, default=60.0, help="Total duration in seconds (default: 60)")
    p_ws.add_argument("--threads", type=int, default=0, help="Worker thread count (0 = all logical cores)")
    p_ws.add_argument("--freq", type=float, default=None, help="Modulation frequency in Hz (e.g. 0.5 -> 1s busy / 1s idle)")
    p_ws.add_argument("--duty", type=float, default=0.5, help="Duty cycle in (0,1) when --freq is used (default: 0.5)")
    p_ws.add_argument("--busy-ms", type=int, default=None, help="Explicit busy interval in milliseconds")
    p_ws.add_argument("--idle-ms", type=int, default=None, help="Explicit idle interval in milliseconds")
    p_ws.add_argument("--kernel", choices=["mixed", "int_alu", "fp_math", "mem_stream"], default="mixed")
    p_ws.add_argument("--id", default="", help="Optional custom experiment_id")
    p_ws.add_argument("--tag", default="", help="Optional experiment tag/notes")
    p_ws.add_argument("--wait", action="store_true", help="Wait until workload completes and print transitions")

    p_wstat = sub.add_parser("workload-status", help="Poll current or most recent CPU workload status")
    p_wstat.add_argument("--no-transitions", action="store_true", help="Omit full transition timestamp list")

    sub.add_parser("workload-cancel", help="Gracefully cancel active CPU workload")
    sub.add_parser("emergency-stop", help="Cancel active CPU workload AND stop all managed programs")

    sub.add_parser("files", help="List files inside the remote experiment directory")

    p_up = sub.add_parser("upload", help="Upload a local file into the remote experiment directory")
    p_up.add_argument("local_path", help="Local file to upload")
    p_up.add_argument("--remote-name", default="", help="Target filename in experiment_dir (defaults to basename)")

    p_dl = sub.add_parser("download", help="Download a file from the remote experiment directory")
    p_dl.add_argument("remote_name", help="Filename inside remote experiment_dir")
    p_dl.add_argument("--out", default="", help="Optional local output file path")

    p_rm = sub.add_parser("rm", help="Delete a file inside the remote experiment directory")
    p_rm.add_argument("remote_name", help="Filename inside remote experiment_dir")

    p_raw = sub.add_parser("raw", help="Send a custom JSON operation + params object")
    p_raw.add_argument("operation", help="Operation name")
    p_raw.add_argument("--params", default="{}", help="JSON object string for params")

    return p


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()

    client = EMLabClient(
        host=args.host,
        port=args.port,
        timeout=args.timeout,
        transport=args.transport,
        broker_url=args.broker_url,
    )

    try:
        if args.cmd == "ping":
            resp = client.ping()
        elif args.cmd == "sysinfo":
            resp = client.get_system_info()
        elif args.cmd == "metrics":
            resp = client.get_metrics()
        elif args.cmd == "ps":
            resp = client.list_processes()
        elif args.cmd == "config":
            resp = client.list_config()
        elif args.cmd == "reload-config":
            resp = client.reload_config()
        elif args.cmd == "logs":
            resp = client.get_logs()
        elif args.cmd == "diag":
            resp = client.run_diagnostic(args.name, timeout_ms=args.timeout_ms)
        elif args.cmd == "prog-start":
            resp = client.start_program(args.name, args=args.args)
        elif args.cmd == "prog-stop":
            resp = client.stop_program(args.target)
        elif args.cmd == "prog-list":
            resp = client.list_programs()
        elif args.cmd == "workload-start":
            freq = args.freq
            if args.mode == "modulated" and freq is None and args.busy_ms is None and args.idle_ms is None:
                freq = 0.5  # Default 0.5 Hz (1s busy / 1s idle)
            resp = client.start_workload(
                mode=args.mode,
                duration_sec=args.duration,
                threads=args.threads,
                modulation_hz=freq,
                duty_cycle=args.duty,
                busy_ms=args.busy_ms,
                idle_ms=args.idle_ms,
                kernel=args.kernel,
                experiment_id=args.id,
                tag=args.tag,
            )
            if resp.ok and args.wait:
                print_response(resp, json_only=args.json)
                resp = client.wait_for_workload(poll_interval_sec=0.5, include_transitions=True)
        elif args.cmd == "workload-status":
            resp = client.get_workload_status(include_transitions=not args.no_transitions)
        elif args.cmd == "workload-cancel":
            resp = client.cancel_workload()
        elif args.cmd == "emergency-stop":
            resp = client.emergency_stop()
        elif args.cmd == "files":
            resp = client.list_files()
        elif args.cmd == "upload":
            lp = Path(args.local_path)
            rname = args.remote_name or lp.name
            resp = client.upload_file(rname, local_path=lp)
        elif args.cmd == "download":
            dest = Path(args.out) if args.out else None
            resp = client.download_file(args.remote_name, dest_path=dest)
        elif args.cmd == "rm":
            resp = client.delete_file(args.remote_name)
        elif args.cmd == "raw":
            params = json.loads(args.params)
            resp = client.request(args.operation, params=params)
        else:
            parser.error(f"Unhandled subcommand {args.cmd}")
            return 2

        print_response(resp, json_only=args.json)
        return 0 if resp.ok else 1
    except EMLabError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
