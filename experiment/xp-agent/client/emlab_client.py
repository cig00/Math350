#!/usr/bin/env python3
"""
Programmatic Python client for EMLabAgent.exe (Windows XP Remote Experiment Agent).

Uses only the Python 3 standard library so it runs without external pip dependencies
on both the Windows FEM workstation VM and the future Linux RTL-SDR acquisition VM,
and can be wrapped directly inside an MCP tool server.
"""

from __future__ import annotations

import base64
import json
import socket
import time
import urllib.error
import urllib.request
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, List, Optional, Union

DEFAULT_PORT = 18350


class EMLabError(RuntimeError):
    """Raised when an EMLabAgent operation returns an error or transport fails."""

    def __init__(self, message: str, response: Optional["EMLabResponse"] = None) -> None:
        super().__init__(message)
        self.response = response


@dataclass
class EMLabResponse:
    """Structured response envelope returned by every EMLabAgent operation."""

    request_id: str
    operation: str
    status: str
    stdout: str
    stderr: str
    exit_code: Optional[int]
    start_timestamp: str
    completion_timestamp: str
    duration_ms: float
    data: Dict[str, Any]
    raw: Dict[str, Any]

    @property
    def ok(self) -> bool:
        return self.status == "ok"

    def raise_for_status(self) -> "EMLabResponse":
        if not self.ok:
            detail = self.stderr or self.stdout or f"status={self.status}"
            raise EMLabError(
                f"Operation '{self.operation}' [{self.request_id}] failed ({self.status}): {detail}",
                response=self,
            )
        return self

    @classmethod
    def from_dict(cls, payload: Dict[str, Any]) -> "EMLabResponse":
        return cls(
            request_id=str(payload.get("request_id", "")),
            operation=str(payload.get("operation", "")),
            status=str(payload.get("status", "error")),
            stdout=str(payload.get("stdout", "")),
            stderr=str(payload.get("stderr", "")),
            exit_code=payload.get("exit_code"),
            start_timestamp=str(payload.get("start_timestamp", "")),
            completion_timestamp=str(payload.get("completion_timestamp", "")),
            duration_ms=float(payload.get("duration_ms", 0.0)),
            data=payload.get("data") if isinstance(payload.get("data"), dict) else {},
            raw=payload,
        )


class EMLabClient:
    """Reusable client for remote experimental control of EMLabAgent.exe.

    Supports two connection topologies:
    1. Direct connection ('http' or 'raw'): Directly targets Windows XP IP & port.
    2. Broker connection ('broker'): Submits jobs to the Debian Google Cloud VM Job Broker
       and polls until the Windows XP agent (which dials out to Debian) executes it
       and posts results back.
    """

    def __init__(
        self,
        host: str = "127.0.0.1",
        port: int = DEFAULT_PORT,
        timeout: float = 30.0,
        transport: str = "http",
        broker_url: Optional[str] = None,
    ) -> None:
        if transport not in ("http", "raw", "broker"):
            raise ValueError("transport must be 'http', 'raw', or 'broker'")
        self.host = host
        self.port = int(port)
        self.timeout = float(timeout)
        self.transport = transport
        self.broker_url = broker_url or (f"http://{host}:{port}" if transport == "broker" else None)

    @property
    def base_url(self) -> str:
        if self.transport == "broker" and self.broker_url:
            return self.broker_url.rstrip("/")
        return f"http://{self.host}:{self.port}"

    def request(
        self,
        operation: str,
        params: Optional[Dict[str, Any]] = None,
        request_id: Optional[str] = None,
        timeout: Optional[float] = None,
        raise_on_error: bool = False,
    ) -> EMLabResponse:
        req_id = request_id or f"py-{uuid.uuid4().hex[:12]}"
        envelope: Dict[str, Any] = {
            "request_id": req_id,
            "operation": operation,
            "params": params or {},
        }
        eff_timeout = float(timeout if timeout is not None else self.timeout)

        if self.transport == "broker":
            raw_dict = self._send_broker(envelope, eff_timeout)
        elif self.transport == "http":
            raw_dict = self._send_http(envelope, eff_timeout)
        else:
            raw_dict = self._send_raw_tcp(envelope, eff_timeout)

        resp = EMLabResponse.from_dict(raw_dict)
        if raise_on_error:
            resp.raise_for_status()
        return resp

    def _send_broker(self, envelope: Dict[str, Any], timeout: float) -> Dict[str, Any]:
        """Submits an experimental job to the Debian broker and waits for XP completion."""
        job_id = envelope["request_id"]
        submit_payload = {
            "job_id": job_id,
            "operation": envelope["operation"],
            "params": envelope["params"],
            "timeout_sec": timeout,
        }
        body = json.dumps(submit_payload).encode("utf-8")
        req = urllib.request.Request(
            url=f"{self.base_url}/api/jobs",
            data=body,
            headers={
                "Content-Type": "application/json; charset=utf-8",
                "Accept": "application/json",
            },
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=10.0) as resp:
                resp_data = json.loads(resp.read().decode("utf-8"))
        except (urllib.error.URLError, OSError) as exc:
            raise EMLabError(f"Failed to submit job to Debian broker at {self.base_url}: {exc}") from exc

        # Poll broker for job completion
        start_t = time.time()
        poll_interval = 0.25
        while time.time() - start_t < timeout:
            status_req = urllib.request.Request(
                url=f"{self.base_url}/api/jobs/{job_id}",
                headers={"Accept": "application/json"},
                method="GET",
            )
            try:
                with urllib.request.urlopen(status_req, timeout=5.0) as st_resp:
                    st_data = json.loads(st_resp.read().decode("utf-8"))
                    job_st = st_data.get("status")
                    if job_st in ("completed", "failed", "timeout", "cancelled"):
                        res_obj = st_data.get("result")
                        if isinstance(res_obj, dict):
                            return res_obj
                        return {
                            "request_id": job_id,
                            "operation": envelope["operation"],
                            "status": "error" if job_st != "completed" else "ok",
                            "stdout": "",
                            "stderr": st_data.get("error_msg") or f"Broker status: {job_st}",
                            "exit_code": 1 if job_st != "completed" else 0,
                            "start_timestamp": st_data.get("assigned_at") or "",
                            "completion_timestamp": st_data.get("completed_at") or "",
                            "duration_ms": 0.0,
                            "data": {},
                            "raw": st_data,
                        }
            except Exception:
                pass
            time.sleep(poll_interval)
            if poll_interval < 1.0:
                poll_interval += 0.1

        raise EMLabError(f"Broker job '{job_id}' timed out after {timeout:.1f}s waiting for XP execution")

        resp = EMLabResponse.from_dict(raw_dict)
        if raise_on_error:
            resp.raise_for_status()
        return resp

    def _send_http(self, envelope: Dict[str, Any], timeout: float) -> Dict[str, Any]:
        body = json.dumps(envelope).encode("utf-8")
        req = urllib.request.Request(
            url=f"{self.base_url}/api/v1/op",
            data=body,
            headers={
                "Content-Type": "application/json; charset=utf-8",
                "Accept": "application/json",
                "Connection": "close",
            },
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                resp_bytes = resp.read()
        except (urllib.error.URLError, OSError) as exc:
            raise EMLabError(f"HTTP connection to {self.host}:{self.port} failed: {exc}") from exc

        try:
            return json.loads(resp_bytes.decode("utf-8", errors="replace"))
        except json.JSONDecodeError as exc:
            raise EMLabError(f"Invalid JSON response from agent: {exc}") from exc

    def _send_raw_tcp(self, envelope: Dict[str, Any], timeout: float) -> Dict[str, Any]:
        line = (json.dumps(envelope) + "\n").encode("utf-8")
        chunks: List[bytes] = []
        try:
            with socket.create_connection((self.host, self.port), timeout=timeout) as sock:
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                sock.sendall(line)
                while True:
                    data = sock.recv(65536)
                    if not data:
                        break
                    chunks.append(data)
                    if b"\n" in data:
                        break
        except OSError as exc:
            raise EMLabError(f"Raw TCP connection to {self.host}:{self.port} failed: {exc}") from exc

        raw_text = b"".join(chunks).decode("utf-8", errors="replace").strip()
        try:
            return json.loads(raw_text)
        except json.JSONDecodeError as exc:
            raise EMLabError(f"Invalid raw TCP JSON response from agent: {exc}") from exc

    # ------------------------------------------------------------------
    # System & Monitoring Operations
    # ------------------------------------------------------------------
    def ping(self) -> EMLabResponse:
        return self.request("ping")

    def health(self) -> EMLabResponse:
        return self.request("health")

    def get_system_info(self) -> EMLabResponse:
        return self.request("get_system_info")

    def get_metrics(self) -> EMLabResponse:
        return self.request("get_metrics")

    def list_processes(self) -> EMLabResponse:
        return self.request("list_processes")

    def list_config(self) -> EMLabResponse:
        return self.request("list_config")

    def reload_config(self) -> EMLabResponse:
        return self.request("reload_config")

    def get_logs(self) -> EMLabResponse:
        return self.request("get_logs")

    # ------------------------------------------------------------------
    # Approved Diagnostics & Experimental Programs
    # ------------------------------------------------------------------
    def run_diagnostic(self, name: str, timeout_ms: int = 15000) -> EMLabResponse:
        http_timeout = max(self.timeout, (timeout_ms / 1000.0) + 5.0)
        return self.request(
            "run_diagnostic",
            {"name": name, "timeout_ms": int(timeout_ms)},
            timeout=http_timeout,
        )

    def start_program(self, name: str, args: str = "") -> EMLabResponse:
        params: Dict[str, Any] = {"name": name}
        if args:
            params["args"] = args
        return self.request("start_program", params)

    def stop_program(self, target: str) -> EMLabResponse:
        return self.request("stop_program", {"target": target})

    def list_programs(self) -> EMLabResponse:
        return self.request("list_programs")

    # ------------------------------------------------------------------
    # Deterministic Native CPU Workload Control
    # ------------------------------------------------------------------
    def start_workload(
        self,
        mode: str = "modulated",
        duration_sec: Optional[float] = None,
        duration_ms: Optional[int] = None,
        threads: int = 0,
        modulation_hz: Optional[float] = None,
        duty_cycle: float = 0.5,
        busy_ms: Optional[int] = None,
        idle_ms: Optional[int] = None,
        kernel: str = "mixed",
        experiment_id: str = "",
        tag: str = "",
        save_logs: bool = True,
    ) -> EMLabResponse:
        params: Dict[str, Any] = {
            "mode": mode,
            "threads": int(threads),
            "kernel": kernel,
            "duty_cycle": float(duty_cycle),
            "save_logs": bool(save_logs),
        }
        if duration_ms is not None:
            params["duration_ms"] = int(duration_ms)
        elif duration_sec is not None:
            params["duration_sec"] = float(duration_sec)
        else:
            params["duration_sec"] = 10.0

        if busy_ms is not None:
            params["busy_ms"] = int(busy_ms)
        if idle_ms is not None:
            params["idle_ms"] = int(idle_ms)
        if modulation_hz is not None:
            params["modulation_hz"] = float(modulation_hz)
        if experiment_id:
            params["experiment_id"] = experiment_id
        if tag:
            params["tag"] = tag
        return self.request("start_workload", params)

    def get_workload_status(self, include_transitions: bool = True) -> EMLabResponse:
        return self.request(
            "get_workload_status",
            {"include_transitions": bool(include_transitions)},
        )

    def wait_for_workload(
        self,
        poll_interval_sec: float = 1.0,
        timeout_sec: Optional[float] = None,
        include_transitions: bool = True,
    ) -> EMLabResponse:
        """
        Polls workload status gently until completion or cancellation.
        Note: During active EM measurements, consider sleeping for the scheduled
        duration_sec first and polling only at the end to eliminate network traffic!
        """
        t0 = time.monotonic()
        while True:
            resp = self.get_workload_status(include_transitions=False)
            if not resp.data.get("running", False):
                if include_transitions:
                    return self.get_workload_status(include_transitions=True)
                return resp
            if timeout_sec is not None and (time.monotonic() - t0) > timeout_sec:
                raise TimeoutError(f"Workload did not finish within {timeout_sec} seconds")
            time.sleep(max(0.1, poll_interval_sec))

    def cancel_workload(self) -> EMLabResponse:
        return self.request("cancel_workload")

    def emergency_stop(self) -> EMLabResponse:
        return self.request("emergency_stop")

    # ------------------------------------------------------------------
    # Dedicated Experiment Directory File Transfer
    # ------------------------------------------------------------------
    def list_files(self) -> EMLabResponse:
        return self.request("list_files")

    def upload_file(
        self,
        remote_filename: str,
        content: Optional[Union[str, bytes]] = None,
        local_path: Optional[Union[str, Path]] = None,
    ) -> EMLabResponse:
        if local_path is not None:
            raw_bytes = Path(local_path).read_bytes()
        elif isinstance(content, bytes):
            raw_bytes = content
        elif isinstance(content, str):
            return self.request(
                "upload_file",
                {"filename": remote_filename, "content": content},
            )
        else:
            raise ValueError("Provide either 'content' (str/bytes) or 'local_path'")

        b64 = base64.b64encode(raw_bytes).decode("ascii")
        return self.request(
            "upload_file",
            {"filename": remote_filename, "content_base64": b64},
        )

    def download_file(
        self,
        remote_filename: str,
        dest_path: Optional[Union[str, Path]] = None,
    ) -> EMLabResponse:
        resp = self.request("download_file", {"filename": remote_filename})
        if resp.ok and dest_path is not None:
            b64 = resp.data.get("content_base64", "")
            raw = base64.b64decode(b64) if b64 else b""
            out = Path(dest_path)
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(raw)
        return resp

    def delete_file(self, remote_filename: str) -> EMLabResponse:
        return self.request("delete_file", {"filename": remote_filename})
