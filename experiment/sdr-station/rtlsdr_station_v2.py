#!/usr/bin/env python3
"""
EMLab RTL-SDR Scientific Acquisition & Field Visualizer Station (v2.0)
======================================================================
Standalone Windows 10 desktop application for Math 350 experimental validation:
- Directly controls a Genuine RTL-SDR Blog V3 receiver with fixed manual gain
  and explicit digital AGC disable (set_agc_mode(False)).
- Displays live RF PSD, waterfall, and MATLAB FEM analytical reference curves.
- Polls the Debian cloud broker as agent_id='win10-sdr' to execute remote
  scientific acquisition jobs synchronized with the target PC workload:
    * sdr_info     : hardware capabilities, valid manual gains, RTT clock sync
    * sdr_scan     : fixed-gain multi-frequency band sweep with clipping checks
    * sdr_capture  : continuous complex baseband z(t) = I(t) + jQ(t) capture
                     with local nanosecond UTC timestamps, clipping & USB-drop
                     diagnostics, high-rate spectrogram waterfall, high-res
                     averaged PSD, and raw IQ burst export (.npz + .json)
- Uploads raw measurement artifacts directly to Debian (/api/artifacts/raw/*)
  and preserves local copies in EMLab_Captures/.
"""

from __future__ import annotations

import csv
import io
import json
import os
import platform
import queue
import socket
import sys
import threading
import time
import traceback
import urllib.error
import urllib.request
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import tkinter as tk
from tkinter import ttk, messagebox

import numpy as np

import matplotlib
matplotlib.use("TkAgg")
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg
from matplotlib.figure import Figure
import matplotlib.image as mpimg

try:
    from rtlsdr import RtlSdr
    HAS_RTLSDR_LIB = True
except Exception:
    HAS_RTLSDR_LIB = False

APP_VERSION = "2.0.0"
DEFAULT_SERVER = os.environ.get("EMLAB_BROKER_URL", "http://127.0.0.1:8000")
AGENT_ID = "win10-sdr"

if getattr(sys, "frozen", False):
    RESOURCE_DIR = Path(getattr(sys, "_MEIPASS", Path(sys.executable).resolve().parent))
    WORK_DIR = Path(sys.executable).resolve().parent
else:
    RESOURCE_DIR = Path(__file__).resolve().parent
    WORK_DIR = RESOURCE_DIR

CAPTURE_DIR = WORK_DIR / "EMLab_Captures"
CAPTURE_DIR.mkdir(parents=True, exist_ok=True)


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).isoformat()


def http_json(url: str, payload: Optional[Dict[str, Any]] = None, timeout: float = 10.0) -> Dict[str, Any]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Accept": "application/json"}
    if data is not None:
        headers["Content-Type"] = "application/json; charset=utf-8"
    req = urllib.request.Request(url, data=data, headers=headers, method="POST" if data is not None else "GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def http_upload_bytes(url: str, raw_bytes: bytes, timeout: float = 60.0) -> Dict[str, Any]:
    req = urllib.request.Request(
        url,
        data=raw_bytes,
        headers={"Content-Type": "application/octet-stream", "Accept": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def measure_clock_sync(server_url: str, trials: int = 5) -> Dict[str, Any]:
    """RTT-bounded HTTP clock offset estimation vs Debian UTC clock."""
    offsets_ms: List[float] = []
    rtts_ms: List[float] = []
    for _ in range(trials):
        t0_ns = time.time_ns()
        try:
            resp = http_json(f"{server_url}/api/time", timeout=4.0)
            t1_ns = time.time_ns()
            srv_ns = int(resp["utc_ns"])
            rtt_ms = (t1_ns - t0_ns) / 1e6
            mid_ns = (t0_ns + t1_ns) // 2
            offset_ms = (mid_ns - srv_ns) / 1e6
            rtts_ms.append(rtt_ms)
            offsets_ms.append(offset_ms)
        except Exception:
            pass
    if not rtts_ms:
        return {"ok": False, "error": "clock sync failed"}
    best_i = int(np.argmin(rtts_ms))
    return {
        "ok": True,
        "best_rtt_ms": float(rtts_ms[best_i]),
        "best_offset_ms": float(offsets_ms[best_i]),
        "uncertainty_ms": float(rtts_ms[best_i] / 2.0),
        "median_offset_ms": float(np.median(offsets_ms)),
        "trials": len(rtts_ms),
    }


def compute_welch_psd_dbfs(iq: np.ndarray, n_fft: int) -> np.ndarray:
    """Compute averaged Hann-windowed PSD in dBFS (referenced to full-scale +/-1)."""
    n_samples = len(iq)
    if n_samples < n_fft:
        padded = np.zeros(n_fft, dtype=np.complex64)
        padded[:n_samples] = iq
        iq = padded
        n_samples = n_fft
    step = n_fft // 2
    n_seg = max(1, (n_samples - n_fft) // step + 1)
    win = np.hanning(n_fft).astype(np.float32)
    win_pow = float(np.sum(win ** 2))
    acc = np.zeros(n_fft, dtype=np.float64)
    for k in range(n_seg):
        seg = iq[k * step : k * step + n_fft]
        seg = seg - np.mean(seg)  # Remove DC spike for clean spectral power
        spec = np.fft.fftshift(np.fft.fft(seg * win))
        acc += (spec.real ** 2 + spec.imag ** 2)
    psd_lin = acc / (n_seg * win_pow * n_fft)
    return (10.0 * np.log10(psd_lin + 1e-18)).astype(np.float32)


class SDRHardwareManager:
    """Thread-safe single-owner manager for RTL-SDR V3 hardware."""

    def __init__(self):
        self.lock = threading.Lock()
        self.sdr: Optional[Any] = None
        self.is_hardware = False
        self.device_name = "Uninitialized"
        self.valid_gains_db: List[float] = []
        self.center_freq_hz = 100.0e6
        self.sample_rate_hz = 2.4e6
        self.gain_db = 20.7
        self.agc_enabled = False
        self.open_device()

    def open_device(self) -> Tuple[bool, str]:
        with self.lock:
            self._close_unlocked()
            if not HAS_RTLSDR_LIB:
                self.is_hardware = False
                self.device_name = "Simulated RTL-SDR (pyrtlsdr unavailable)"
                return False, self.device_name
            try:
                sdr = RtlSdr()
                sdr.sample_rate = self.sample_rate_hz
                sdr.center_freq = self.center_freq_hz
                try:
                    sdr.set_agc_mode(False)
                except Exception:
                    pass
                try:
                    gains = [float(g) for g in sdr.valid_gains_db]
                except Exception:
                    gains = []
                self.valid_gains_db = gains
                if gains:
                    nearest = min(gains, key=lambda g: abs(g - self.gain_db))
                    sdr.gain = nearest
                    self.gain_db = float(sdr.get_gain())
                else:
                    sdr.gain = self.gain_db
                self.sdr = sdr
                self.is_hardware = True
                self.agc_enabled = False
                self.device_name = f"Genuine RTL-SDR Blog V3 (Manual Gain {self.gain_db:.1f} dB, AGC OFF)"
                return True, self.device_name
            except Exception as e:
                self.sdr = None
                self.is_hardware = False
                self.device_name = f"Simulated RTL-SDR (HW Init: {e})"
                return False, self.device_name

    def _close_unlocked(self):
        if self.sdr is not None:
            try:
                self.sdr.close()
            except Exception:
                pass
            self.sdr = None

    def close(self):
        with self.lock:
            self._close_unlocked()

    def configure_unlocked(self, center_freq_hz: float, sample_rate_hz: float, gain_db: float) -> Dict[str, Any]:
        self.center_freq_hz = float(center_freq_hz)
        self.sample_rate_hz = float(sample_rate_hz)
        if self.sdr is not None and self.is_hardware:
            if abs(self.sdr.sample_rate - self.sample_rate_hz) > 1.0:
                self.sdr.sample_rate = self.sample_rate_hz
            self.sdr.center_freq = self.center_freq_hz
            try:
                self.sdr.set_agc_mode(False)
            except Exception:
                pass
            if self.valid_gains_db:
                nearest = min(self.valid_gains_db, key=lambda g: abs(g - float(gain_db)))
                self.sdr.gain = nearest
            else:
                self.sdr.gain = float(gain_db)
            self.gain_db = float(self.sdr.get_gain())
            self.center_freq_hz = float(self.sdr.get_center_freq())
            self.sample_rate_hz = float(self.sdr.get_sample_rate())
            self.device_name = f"Genuine RTL-SDR Blog V3 (Manual Gain {self.gain_db:.1f} dB, AGC OFF)"
        else:
            self.gain_db = float(gain_db)
        return {
            "center_freq_hz": self.center_freq_hz,
            "sample_rate_hz": self.sample_rate_hz,
            "actual_gain_db": self.gain_db,
            "agc_enabled": False,
            "is_hardware": self.is_hardware,
        }

    def read_block_unlocked(self, n_samples: int) -> np.ndarray:
        if self.sdr is not None and self.is_hardware:
            return np.asarray(self.sdr.read_samples(n_samples), dtype=np.complex64)
        # Fallback synthetic signal if unplugged
        t = np.arange(n_samples, dtype=np.float64) / self.sample_rate_hz
        noise = (np.random.randn(n_samples) + 1j * np.random.randn(n_samples)) * 0.02
        return noise.astype(np.complex64)

    def read_preview_frame(self) -> Optional[Dict[str, Any]]:
        """Non-blocking preview acquisition (skips if a scientific job owns the SDR)."""
        if not self.lock.acquire(blocking=False):
            return None
        try:
            n_fft = 1024
            iq = self.read_block_unlocked(n_fft * 4)
            clip_frac = float(np.mean((np.abs(iq.real) >= 0.985) | (np.abs(iq.imag) >= 0.985)))
            psd = compute_welch_psd_dbfs(iq, n_fft)
            freqs = np.fft.fftshift(np.fft.fftfreq(n_fft, d=1.0 / self.sample_rate_hz)) + self.center_freq_hz
            pk_idx = int(np.argmax(psd))
            return {
                "timestamp": utc_now_iso(),
                "freqs": freqs,
                "psd": psd,
                "peak_freq_hz": float(freqs[pk_idx]),
                "peak_power_db": float(psd[pk_idx]),
                "mean_noise_db": float(np.median(psd)),
                "clip_frac": clip_frac,
                "is_hardware": self.is_hardware,
                "device_name": self.device_name,
            }
        except Exception:
            return None
        finally:
            self.lock.release()


class BrokerJobWorker(threading.Thread):
    """Polls Debian broker as agent_id='win10-sdr' and runs remote SDR jobs."""

    def __init__(self, hw: SDRHardwareManager, server_url_fn, stop_event: threading.Event, status_cb=None, log_cb=None):
        super().__init__(daemon=True)
        self.hw = hw
        self.server_url_fn = server_url_fn
        self.stop_event = stop_event
        self.status_cb = status_cb
        self.log_cb = log_cb
        self.last_job_id = ""
        self.jobs_done = 0

    def _log(self, msg: str):
        if self.log_cb:
            self.log_cb(msg)

    def _status(self, ok: bool, msg: str):
        if self.status_cb:
            self.status_cb(ok, msg)

    def run(self):
        last_hb = 0.0
        hostname = socket.gethostname()
        os_desc = f"{platform.system()} {platform.release()} ({platform.machine()})"

        while not self.stop_event.is_set():
            srv = self.server_url_fn().rstrip("/")
            now = time.time()

            # 1. Heartbeat every 10s
            if now - last_hb >= 10.0:
                try:
                    http_json(
                        f"{srv}/api/agent/heartbeat",
                        {
                            "agent_id": AGENT_ID,
                            "hostname": hostname,
                            "version": APP_VERSION,
                            "os_desc": os_desc,
                            "metadata": {
                                "device": self.hw.device_name,
                                "is_hardware": self.hw.is_hardware,
                                "valid_gains_db": self.hw.valid_gains_db,
                                "center_freq_hz": self.hw.center_freq_hz,
                                "sample_rate_hz": self.hw.sample_rate_hz,
                                "gain_db": self.hw.gain_db,
                                "agc_enabled": False,
                            },
                        },
                        timeout=4.0,
                    )
                    self._status(True, f"Broker Connected ({self.jobs_done} jobs done)")
                except Exception as e:
                    self._status(False, f"Broker Reconnecting ({e})")
                last_hb = now

            # 2. Poll for assigned SDR job
            try:
                poll = http_json(f"{srv}/api/agent/poll?agent_id={AGENT_ID}", timeout=4.0)
                if poll.get("job_available") and poll.get("job_id"):
                    job_id = poll["job_id"]
                    if job_id != self.last_job_id:
                        self.last_job_id = job_id
                        op = poll.get("operation", "")
                        params = poll.get("params") or {}
                        self._log(f"Received job {job_id}: {op}")
                        self._status(True, f"Running {op} [{job_id}]...")
                        self._execute_and_report(srv, job_id, op, params)
                        self.jobs_done += 1
                        self._status(True, f"Broker Connected ({self.jobs_done} jobs done)")
            except Exception as e:
                self._status(False, f"Broker Poll Error ({e})")

            # Wait 0.4s interruptibly
            for _ in range(4):
                if self.stop_event.is_set():
                    break
                time.sleep(0.1)

    def _execute_and_report(self, srv: str, job_id: str, op: str, params: Dict[str, Any]):
        t_start_iso = utc_now_iso()
        t0 = time.perf_counter()
        status_str = "ok"
        stdout_str = ""
        stderr_str = ""
        exit_code = 0
        data: Dict[str, Any] = {}

        try:
            if op == "ping":
                data = {
                    "agent_id": AGENT_ID,
                    "version": APP_VERSION,
                    "device": self.hw.device_name,
                    "is_hardware": self.hw.is_hardware,
                }
                stdout_str = "pong"
            elif op == "sdr_info":
                sync = measure_clock_sync(srv, trials=5)
                data = {
                    "agent_id": AGENT_ID,
                    "version": APP_VERSION,
                    "hostname": socket.gethostname(),
                    "device": self.hw.device_name,
                    "is_hardware": self.hw.is_hardware,
                    "valid_gains_db": self.hw.valid_gains_db,
                    "center_freq_hz": self.hw.center_freq_hz,
                    "sample_rate_hz": self.hw.sample_rate_hz,
                    "gain_db": self.hw.gain_db,
                    "agc_enabled": False,
                    "clock_sync": sync,
                }
                stdout_str = f"HW={self.hw.is_hardware}, gains={len(self.hw.valid_gains_db)}, sync_rtt={sync.get('best_rtt_ms', -1):.2f}ms"
            elif op == "sdr_reopen":
                ok, msg = self.hw.open_device()
                data = {"ok": ok, "device": msg, "is_hardware": self.hw.is_hardware, "valid_gains_db": self.hw.valid_gains_db}
                stdout_str = msg
            elif op == "sdr_scan":
                data = self._run_sdr_scan(srv, job_id, params)
                stdout_str = f"Scanned {data['n_freqs']} frequencies -> {data['artifact_npz']}"
            elif op == "sdr_capture":
                data = self._run_sdr_capture(srv, job_id, params)
                stdout_str = (
                    f"Captured {data['n_blocks']} blocks ({data['actual_duration_s']:.2f}s) "
                    f"clip={data['max_clip_frac']:.4f} drops={data['suspected_dropped_blocks']} -> {data['artifact_npz']}"
                )
            else:
                status_str = "error"
                stderr_str = f"Unsupported SDR operation: {op}"
                exit_code = 126
        except Exception as e:
            status_str = "error"
            stderr_str = f"{e}\n{traceback.format_exc()}"
            exit_code = 1
            self._log(f"Job {job_id} FAILED: {e}")

        dur_ms = (time.perf_counter() - t0) * 1000.0
        t_end_iso = utc_now_iso()

        report = {
            "agent_id": AGENT_ID,
            "job_id": job_id,
            "status": status_str,
            "stdout": stdout_str,
            "stderr": stderr_str,
            "exit_code": exit_code,
            "start_timestamp": t_start_iso,
            "completion_timestamp": t_end_iso,
            "duration_ms": dur_ms,
            "data": data,
        }
        try:
            http_json(f"{srv}/api/agent/result", report, timeout=15.0)
            self._log(f"Job {job_id} ({op}) finished [{status_str}] in {dur_ms:.0f} ms")
        except Exception as e:
            self._log(f"Failed reporting job {job_id}: {e}")

    def _run_sdr_scan(self, srv: str, job_id: str, params: Dict[str, Any]) -> Dict[str, Any]:
        freqs_hz = [float(f) for f in params.get("center_freqs_hz", [100e6])]
        sample_rate_hz = float(params.get("sample_rate_hz", 2.4e6))
        gain_db = float(params.get("gain_db", 20.7))
        n_blocks = int(params.get("n_blocks", 6))
        block_size = int(params.get("block_size", 32768))
        n_fft = int(params.get("n_fft", 1024))
        scan_id = params.get("scan_id") or f"scan_{job_id}"

        sync_before = measure_clock_sync(srv, trials=3)
        n_f = len(freqs_hz)
        psd_mat = np.zeros((n_f, n_fft), dtype=np.float32)
        clip_fracs = np.zeros(n_f, dtype=np.float32)
        band_power_dbfs = np.zeros(n_f, dtype=np.float32)
        noise_floor_dbfs = np.zeros(n_f, dtype=np.float32)
        peak_power_dbfs = np.zeros(n_f, dtype=np.float32)
        actual_freqs = np.zeros(n_f, dtype=np.float64)
        t_utc_ns = np.zeros(n_f, dtype=np.int64)
        actual_gain = gain_db

        with self.hw.lock:
            for i, fc in enumerate(freqs_hz):
                cfg = self.hw.configure_unlocked(fc, sample_rate_hz, gain_db)
                actual_freqs[i] = cfg["center_freq_hz"]
                actual_gain = cfg["actual_gain_db"]
                # Discard 1 settling buffer after PLL retune
                _ = self.hw.read_block_unlocked(16384)
                t_utc_ns[i] = time.time_ns()
                iq = self.hw.read_block_unlocked(block_size * n_blocks)
                clip_fracs[i] = float(np.mean((np.abs(iq.real) >= 0.985) | (np.abs(iq.imag) >= 0.985)))
                iq_dc = iq - np.mean(iq)
                band_power_dbfs[i] = float(10.0 * np.log10(np.mean(iq_dc.real ** 2 + iq_dc.imag ** 2) + 1e-18))
                psd = compute_welch_psd_dbfs(iq, n_fft)
                psd_mat[i, :] = psd
                noise_floor_dbfs[i] = float(np.median(psd))
                peak_power_dbfs[i] = float(np.max(psd))

        freq_offsets_hz = np.fft.fftshift(np.fft.fftfreq(n_fft, d=1.0 / sample_rate_hz)).astype(np.float64)
        meta = {
            "scan_id": scan_id,
            "job_id": job_id,
            "is_hardware": self.hw.is_hardware,
            "device": self.hw.device_name,
            "sample_rate_hz": sample_rate_hz,
            "requested_gain_db": gain_db,
            "actual_gain_db": actual_gain,
            "agc_enabled": False,
            "n_fft": n_fft,
            "block_size": block_size,
            "n_blocks": n_blocks,
            "clock_sync": sync_before,
        }

        npz_name = f"{scan_id}.npz"
        buf = io.BytesIO()
        np.savez_compressed(
            buf,
            center_freqs_hz=actual_freqs,
            freq_offsets_hz=freq_offsets_hz,
            psd_matrix_dbfs=psd_mat,
            clip_fracs=clip_fracs,
            band_power_dbfs=band_power_dbfs,
            noise_floor_dbfs=noise_floor_dbfs,
            peak_power_dbfs=peak_power_dbfs,
            t_utc_ns=t_utc_ns,
            metadata_json=np.array(json.dumps(meta)),
        )
        raw_bytes = buf.getvalue()
        (CAPTURE_DIR / npz_name).write_bytes(raw_bytes)
        up = http_upload_bytes(f"{srv}/api/artifacts/raw/{npz_name}", raw_bytes, timeout=60.0)

        return {
            "scan_id": scan_id,
            "n_freqs": n_f,
            "actual_gain_db": actual_gain,
            "max_clip_frac": float(np.max(clip_fracs)),
            "artifact_npz": npz_name,
            "size_bytes": up.get("size_bytes", len(raw_bytes)),
            "clock_sync": sync_before,
        }

    def _run_sdr_capture(self, srv: str, job_id: str, params: Dict[str, Any]) -> Dict[str, Any]:
        center_freq_hz = float(params.get("center_freq_hz", 100.0e6))
        sample_rate_hz = float(params.get("sample_rate_hz", 2.4e6))
        gain_db = float(params.get("gain_db", 20.7))
        duration_sec = float(params.get("duration_sec", 15.0))
        block_size = int(params.get("block_size", 65536))
        n_fft_wf = int(params.get("n_fft_waterfall", 512))
        n_fft_hr = int(params.get("n_fft_highres", 4096))
        save_raw_iq_samples = int(params.get("save_raw_iq_samples", 262144))
        capture_id = params.get("capture_id") or f"cap_{job_id}"
        tag = params.get("tag", "")

        sync_before = measure_clock_sync(srv, trials=5)
        expected_block_dt = block_size / sample_rate_hz
        n_blocks_target = max(4, int(np.ceil(duration_sec / expected_block_dt)))

        t_utc_ns = np.zeros(n_blocks_target, dtype=np.int64)
        t_perf_ns = np.zeros(n_blocks_target, dtype=np.int64)
        block_power_dbfs = np.zeros(n_blocks_target, dtype=np.float32)
        block_rms_lin = np.zeros(n_blocks_target, dtype=np.float32)
        block_clip_frac = np.zeros(n_blocks_target, dtype=np.float32)
        wf_dbfs = np.zeros((n_blocks_target, n_fft_wf), dtype=np.float32)

        hr_acc = np.zeros(n_fft_hr, dtype=np.float64)
        hr_max = np.full(n_fft_hr, -200.0, dtype=np.float32)
        hr_count = 0
        raw_iq_chunks: List[np.ndarray] = []
        raw_iq_collected = 0
        # Capture raw IQ burst near the middle of the acquisition (during active experiment)
        mid_block = n_blocks_target // 2

        with self.hw.lock:
            cfg = self.hw.configure_unlocked(center_freq_hz, sample_rate_hz, gain_db)
            actual_fc = cfg["center_freq_hz"]
            actual_fs = cfg["sample_rate_hz"]
            actual_gain = cfg["actual_gain_db"]

            # Discard 2 settling blocks
            _ = self.hw.read_block_unlocked(block_size)
            _ = self.hw.read_block_unlocked(block_size)

            t_acq_start_utc = time.time_ns()
            t_acq_start_perf = time.perf_counter_ns()

            for b in range(n_blocks_target):
                iq = self.hw.read_block_unlocked(block_size)
                t_u = time.time_ns()
                t_p = time.perf_counter_ns()
                t_utc_ns[b] = t_u
                t_perf_ns[b] = t_p

                clip_f = float(np.mean((np.abs(iq.real) >= 0.985) | (np.abs(iq.imag) >= 0.985)))
                block_clip_frac[b] = clip_f

                iq_dc = iq - np.mean(iq)
                mean_p = float(np.mean(iq_dc.real ** 2 + iq_dc.imag ** 2))
                block_rms_lin[b] = float(np.sqrt(mean_p))
                block_power_dbfs[b] = float(10.0 * np.log10(mean_p + 1e-18))

                # Fast waterfall PSD frame
                wf_dbfs[b, :] = compute_welch_psd_dbfs(iq, n_fft_wf)

                # Accumulate high-res 4096-pt PSD every 4th block to keep USB loop fast
                if b % 4 == 0:
                    psd_hr = compute_welch_psd_dbfs(iq, n_fft_hr)
                    hr_acc += 10.0 ** (psd_hr.astype(np.float64) / 10.0)
                    hr_max = np.maximum(hr_max, psd_hr)
                    hr_count += 1

                if b >= mid_block and raw_iq_collected < save_raw_iq_samples:
                    need = save_raw_iq_samples - raw_iq_collected
                    chunk = iq[:need].copy()
                    raw_iq_chunks.append(chunk)
                    raw_iq_collected += len(chunk)

            t_acq_end_utc = time.time_ns()
            t_acq_end_perf = time.perf_counter_ns()

        actual_dur_s = (t_acq_end_perf - t_acq_start_perf) / 1e9
        t_rel_s = (t_perf_ns - t_acq_start_perf) / 1e9
        dts = np.diff(t_rel_s)
        suspected_drops = int(np.sum(dts > expected_block_dt * 1.65)) if len(dts) > 0 else 0

        psd_hr_mean = (10.0 * np.log10(hr_acc / max(1, hr_count) + 1e-18)).astype(np.float32)
        freqs_wf_hz = np.fft.fftshift(np.fft.fftfreq(n_fft_wf, d=1.0 / actual_fs)) + actual_fc
        freqs_hr_hz = np.fft.fftshift(np.fft.fftfreq(n_fft_hr, d=1.0 / actual_fs)) + actual_fc
        raw_iq_burst = np.concatenate(raw_iq_chunks).astype(np.complex64) if raw_iq_chunks else np.zeros(0, dtype=np.complex64)

        sync_after = measure_clock_sync(srv, trials=3)

        meta = {
            "capture_id": capture_id,
            "job_id": job_id,
            "tag": tag,
            "is_hardware": self.hw.is_hardware,
            "device": self.hw.device_name,
            "center_freq_hz": actual_fc,
            "sample_rate_hz": actual_fs,
            "requested_gain_db": gain_db,
            "actual_gain_db": actual_gain,
            "agc_enabled": False,
            "block_size": block_size,
            "n_blocks": n_blocks_target,
            "expected_block_dt_s": expected_block_dt,
            "actual_duration_s": actual_dur_s,
            "effective_frame_rate_hz": n_blocks_target / max(actual_dur_s, 1e-6),
            "t_start_utc_ns": int(t_acq_start_utc),
            "t_end_utc_ns": int(t_acq_end_utc),
            "max_clip_frac": float(np.max(block_clip_frac)),
            "mean_clip_frac": float(np.mean(block_clip_frac)),
            "suspected_dropped_blocks": suspected_drops,
            "mean_block_power_dbfs": float(np.mean(block_power_dbfs)),
            "std_block_power_dbfs": float(np.std(block_power_dbfs)),
            "median_noise_floor_dbfs": float(np.median(psd_hr_mean)),
            "peak_psd_dbfs": float(np.max(psd_hr_mean)),
            "peak_psd_freq_hz": float(freqs_hr_hz[int(np.argmax(psd_hr_mean))]),
            "raw_iq_burst_len": int(len(raw_iq_burst)),
            "clock_sync_before": sync_before,
            "clock_sync_after": sync_after,
        }

        npz_name = f"{capture_id}.npz"
        json_name = f"{capture_id}.json"

        buf = io.BytesIO()
        np.savez_compressed(
            buf,
            t_utc_ns=t_utc_ns,
            t_perf_ns=t_perf_ns,
            t_rel_s=t_rel_s.astype(np.float64),
            block_power_dbfs=block_power_dbfs,
            block_rms_lin=block_rms_lin,
            block_clip_frac=block_clip_frac,
            wf_dbfs=wf_dbfs,
            freqs_wf_hz=freqs_wf_hz.astype(np.float64),
            psd_hr_mean_dbfs=psd_hr_mean,
            psd_hr_max_dbfs=hr_max,
            freqs_hr_hz=freqs_hr_hz.astype(np.float64),
            raw_iq_burst=raw_iq_burst,
            metadata_json=np.array(json.dumps(meta)),
        )
        raw_bytes = buf.getvalue()
        (CAPTURE_DIR / npz_name).write_bytes(raw_bytes)
        (CAPTURE_DIR / json_name).write_text(json.dumps(meta, indent=2), encoding="utf-8")

        up = http_upload_bytes(f"{srv}/api/artifacts/raw/{npz_name}", raw_bytes, timeout=120.0)
        http_upload_bytes(f"{srv}/api/artifacts/raw/{json_name}", json.dumps(meta, indent=2).encode("utf-8"), timeout=15.0)

        meta["artifact_npz"] = npz_name
        meta["artifact_json"] = json_name
        meta["size_bytes"] = up.get("size_bytes", len(raw_bytes))
        return meta


class EMLabRTLStationV2App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Math 350 — RTL-SDR v2.0 Scientific Acquisition & FEM Field Visualizer")
        self.geometry("1260x860")
        self.minsize(1020, 700)
        self.configure(bg="#F2F5F9")
        self.style = ttk.Style(self)
        self.style.theme_use("clam")

        self.stop_event = threading.Event()
        self.hw = SDRHardwareManager()
        self.waterfall_buf = np.full((60, 1024), -80.0, dtype=np.float32)

        self.load_fem_assets()
        self.setup_ui()

        self.broker_worker = BrokerJobWorker(
            hw=self.hw,
            server_url_fn=lambda: self.ent_srv.get().strip() or DEFAULT_SERVER,
            stop_event=self.stop_event,
            status_cb=lambda ok, m: self.after(0, self.on_broker_status, ok, m),
            log_cb=lambda m: self.after(0, self.append_log, m),
        )
        self.broker_worker.start()
        self.after(150, self.update_preview)

    def load_fem_assets(self):
        self.fem_img_path = RESOURCE_DIR / "chassis_Ez_100MHz.png"
        self.fem_csv_path = RESOURCE_DIR / "attenuation_100MHz.csv"
        self.fem_r, self.fem_emf_norm = [], []
        if self.fem_csv_path.exists():
            try:
                with open(self.fem_csv_path, "r", encoding="utf-8") as f:
                    for row in csv.DictReader(f):
                        self.fem_r.append(float(row["r_m"]))
                        self.fem_emf_norm.append(float(row["emf_norm"]))
            except Exception:
                pass
        if not self.fem_r:
            self.fem_r = list(np.linspace(0.01, 0.30, 30))
            self.fem_emf_norm = list((0.01 / np.array(self.fem_r)) ** 1.45)

    def setup_ui(self):
        header = tk.Frame(self, bg="#0F172A", height=66)
        header.pack(fill=tk.X, side=tk.TOP)
        tk.Label(
            header,
            text="Math 350 — RTL-SDR v2.0 Scientific Measurement Station & FEM Field Visualizer",
            font=("Segoe UI", 14, "bold"),
            fg="#F8FAFC",
            bg="#0F172A",
        ).pack(anchor=tk.W, padx=16, pady=(8, 2))
        tk.Label(
            header,
            text="Fixed Manual Gain | Digital AGC OFF | Complex Baseband z(t)=I(t)+jQ(t) | Remote Debian Broker Sync (agent_id=win10-sdr)",
            font=("Segoe UI", 9),
            fg="#94A3B8",
            bg="#0F172A",
        ).pack(anchor=tk.W, padx=16, pady=(0, 8))

        ctrl = tk.Frame(self, bg="#E2E8F0", padx=12, pady=6)
        ctrl.pack(fill=tk.X, side=tk.TOP)

        tk.Label(ctrl, text="Freq (MHz):", bg="#E2E8F0", font=("Segoe UI", 9, "bold")).pack(side=tk.LEFT)
        self.ent_freq = ttk.Entry(ctrl, width=8)
        self.ent_freq.insert(0, "100.0")
        self.ent_freq.pack(side=tk.LEFT, padx=(4, 10))

        tk.Label(ctrl, text="Gain (dB):", bg="#E2E8F0", font=("Segoe UI", 9, "bold")).pack(side=tk.LEFT)
        self.ent_gain = ttk.Entry(ctrl, width=6)
        self.ent_gain.insert(0, f"{self.hw.gain_db:.1f}")
        self.ent_gain.pack(side=tk.LEFT, padx=(4, 10))

        tk.Label(ctrl, text="Broker URL:", bg="#E2E8F0", font=("Segoe UI", 9, "bold")).pack(side=tk.LEFT)
        self.ent_srv = ttk.Entry(ctrl, width=28)
        self.ent_srv.insert(0, DEFAULT_SERVER)
        self.ent_srv.pack(side=tk.LEFT, padx=(4, 10))

        ttk.Button(ctrl, text="Apply Local Tune", command=self.apply_local_tune).pack(side=tk.LEFT, padx=4)
        ttk.Button(ctrl, text="Re-open USB SDR", command=self.reopen_sdr).pack(side=tk.LEFT, padx=4)

        self.lbl_broker = tk.Label(ctrl, text="Broker: Connecting...", bg="#E2E8F0", fg="#0F766E", font=("Segoe UI", 9, "bold"))
        self.lbl_broker.pack(side=tk.RIGHT, padx=8)

        self.nb = ttk.Notebook(self)
        self.nb.pack(fill=tk.BOTH, expand=True, padx=10, pady=8)

        self.tab_sdr = ttk.Frame(self.nb)
        self.nb.add(self.tab_sdr, text="  Live RTL-SDR Spectrum & Waterfall  ")
        self.setup_sdr_tab()

        self.tab_fem = ttk.Frame(self.nb)
        self.nb.add(self.tab_fem, text="  FEM Field Solution Reference  ")
        self.setup_fem_tab()

        self.tab_log = ttk.Frame(self.nb)
        self.nb.add(self.tab_log, text="  Remote Acquisition Log  ")
        self.txt_log = tk.Text(self.tab_log, font=("Consolas", 9), bg="#0F172A", fg="#38BDF8")
        self.txt_log.pack(fill=tk.BOTH, expand=True, padx=8, pady=8)
        self.append_log(f"Started EMLab RTL-SDR Station v{APP_VERSION} | {self.hw.device_name}")
        self.append_log(f"Local capture archive: {CAPTURE_DIR}")

        btm = tk.Frame(self, bg="#CBD5E1", height=24, padx=10)
        btm.pack(fill=tk.X, side=tk.BOTTOM)
        self.lbl_dev = tk.Label(btm, text=f"SDR: {self.hw.device_name}", bg="#CBD5E1", font=("Segoe UI", 8))
        self.lbl_dev.pack(side=tk.LEFT)
        self.lbl_rf = tk.Label(btm, text="Peak: -- dBFS | Noise: -- dBFS | Clip: 0.00%", bg="#CBD5E1", font=("Segoe UI", 8, "bold"))
        self.lbl_rf.pack(side=tk.RIGHT)

    def setup_sdr_tab(self):
        fig = Figure(figsize=(10, 6), dpi=100)
        self.ax_spec = fig.add_subplot(211)
        self.ax_water = fig.add_subplot(212)
        fig.tight_layout(pad=3.0)
        self.ax_spec.set_title("Live Baseband Power Spectral Density (dBFS, DC Removed, AGC OFF)", fontsize=10, fontweight="bold")
        self.ax_spec.set_xlabel("Frequency (MHz)", fontsize=8)
        self.ax_spec.set_ylabel("Power (dBFS)", fontsize=8)
        self.ax_spec.grid(True, linestyle="--", alpha=0.5)
        self.spec_line, = self.ax_spec.plot([], [], color="#0284C7", lw=1.1)
        self.spec_peak, = self.ax_spec.plot([], [], "ro", markersize=5)
        self.spec_txt = self.ax_spec.text(0.015, 0.87, "", transform=self.ax_spec.transAxes, fontsize=8, weight="bold")
        self.ax_water.set_title("Live Spectrogram Waterfall (60 Frames)", fontsize=10, fontweight="bold")
        self.ax_water.set_xlabel("Frequency (MHz)", fontsize=8)
        self.ax_water.set_ylabel("Frames", fontsize=8)
        self.water_img = self.ax_water.imshow(self.waterfall_buf, aspect="auto", cmap="viridis", vmin=-90, vmax=-10, extent=[98.8, 101.2, 0, 60])
        self.canvas_sdr = FigureCanvasTkAgg(fig, master=self.tab_sdr)
        self.canvas_sdr.get_tk_widget().pack(fill=tk.BOTH, expand=True)

    def setup_fem_tab(self):
        paned = ttk.PanedWindow(self.tab_fem, orient=tk.HORIZONTAL)
        paned.pack(fill=tk.BOTH, expand=True)
        left = ttk.Frame(paned)
        right = ttk.Frame(paned)
        paned.add(left, weight=1)
        paned.add(right, weight=1)

        fig1 = Figure(figsize=(5, 5), dpi=100)
        ax1 = fig1.add_subplot(111)
        ax1.axis("off")
        if self.fem_img_path.exists():
            ax1.imshow(mpimg.imread(str(self.fem_img_path)))
            ax1.set_title("FEM 2D TMz Electric Field Ez (100 MHz)", fontsize=9)
        FigureCanvasTkAgg(fig1, master=left).get_tk_widget().pack(fill=tk.BOTH, expand=True)

        fig2 = Figure(figsize=(5, 5), dpi=100)
        ax2 = fig2.add_subplot(111)
        r = np.array(self.fem_r)
        ax2.plot(r * 100.0, self.fem_emf_norm, "o-", color="#2563EB", lw=2, label="FEM 100 MHz Probe Decay")
        ax2.plot(r * 100.0, (r[0] / r) ** 0.5, "--", color="#DC2626", lw=1.6, label="2D Far-Field 1/sqrt(r)")
        ax2.set_xlabel("Distance from Vent Opening (cm)")
        ax2.set_ylabel("Normalized Amplitude")
        ax2.set_title("FEM Predicted Attenuation vs 2D Cylindrical Law", fontsize=10, fontweight="bold")
        ax2.grid(True, linestyle="--", alpha=0.5)
        ax2.legend(fontsize=8)
        FigureCanvasTkAgg(fig2, master=right).get_tk_widget().pack(fill=tk.BOTH, expand=True)

    def apply_local_tune(self):
        try:
            f_hz = float(self.ent_freq.get()) * 1e6
            g_db = float(self.ent_gain.get())
            with self.hw.lock:
                cfg = self.hw.configure_unlocked(f_hz, self.hw.sample_rate_hz, g_db)
            self.append_log(f"Local tune applied: {cfg['center_freq_hz']/1e6:.3f} MHz, gain={cfg['actual_gain_db']:.1f} dB")
        except Exception as e:
            messagebox.showerror("Tune Error", str(e))

    def reopen_sdr(self):
        ok, msg = self.hw.open_device()
        self.append_log(f"Re-open SDR: ok={ok} | {msg}")

    def on_broker_status(self, ok: bool, msg: str):
        self.lbl_broker.config(text=f"Broker: {msg}", fg="#0F766E" if ok else "#B91C1C")

    def append_log(self, msg: str):
        ts = datetime.now().strftime("%H:%M:%S")
        self.txt_log.insert(tk.END, f"[{ts}] {msg}\n")
        self.txt_log.see(tk.END)

    def update_preview(self):
        frame = self.hw.read_preview_frame()
        if frame is not None:
            freqs_mhz = frame["freqs"] / 1e6
            psd = frame["psd"]
            self.spec_line.set_data(freqs_mhz, psd)
            self.ax_spec.set_xlim(freqs_mhz[0], freqs_mhz[-1])
            self.ax_spec.set_ylim(float(np.min(psd)) - 4, float(np.max(psd)) + 8)
            pk_f = frame["peak_freq_hz"] / 1e6
            pk_p = frame["peak_power_db"]
            snr = pk_p - frame["mean_noise_db"]
            self.spec_peak.set_data([pk_f], [pk_p])
            self.spec_txt.set_text(
                f"Peak: {pk_p:.1f} dBFS @ {pk_f:.3f} MHz | Noise: {frame['mean_noise_db']:.1f} dBFS | "
                f"SNR: {snr:.1f} dB | Clip: {frame['clip_frac']*100:.2f}%"
            )
            self.waterfall_buf = np.roll(self.waterfall_buf, 1, axis=0)
            self.waterfall_buf[0, :] = psd
            self.water_img.set_data(self.waterfall_buf)
            self.water_img.set_extent([freqs_mhz[0], freqs_mhz[-1], 0, 60])
            self.water_img.set_clim(vmin=frame["mean_noise_db"] - 8, vmax=pk_p + 4)
            self.canvas_sdr.draw_idle()
            self.lbl_dev.config(text=f"SDR: {frame['device_name']}")
            self.lbl_rf.config(
                text=f"Peak: {pk_p:.1f} dBFS @ {pk_f:.3f} MHz | Noise: {frame['mean_noise_db']:.1f} dBFS | Clip: {frame['clip_frac']*100:.2f}%"
            )
        self.after(120, self.update_preview)

    def destroy(self):
        self.stop_event.set()
        time.sleep(0.25)
        self.hw.close()
        super().destroy()


if __name__ == "__main__":
    app = EMLabRTLStationV2App()
    app.mainloop()
