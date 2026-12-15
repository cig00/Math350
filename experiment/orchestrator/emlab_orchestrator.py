#!/usr/bin/env python3
"""
EMLab Experiment Orchestrator (Windows Cloud VM Controller)
===========================================================
Coordinates synchronized experiments across:
  1. Target PC ('winxp-lab', target-pc) via Debian Broker (127.0.0.1:8000)
  2. RTL-SDR Station ('win10-sdr') via Debian Broker (127.0.0.1:8000)

Handles:
- Multi-agent job submission & polling
- Artifact download from Debian (/api/artifacts/{filename}) into FINALFINAL/Experiment/Raw_Data/
- Synchronized pre/during/post workload RF acquisitions with exact transition CSV download
"""

from __future__ import annotations

import json
import time
import urllib.error
import urllib.request
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional

import os
BROKER_INTERNAL = os.environ.get("EMLAB_BROKER_URL", "http://127.0.0.1:8000")
FINAL_EXP_DIR = Path(__file__).resolve().parents[1] / "data"
RAW_DIR = FINAL_EXP_DIR / "raw"
META_DIR = FINAL_EXP_DIR / "metadata"
RAW_DIR.mkdir(parents=True, exist_ok=True)
META_DIR.mkdir(parents=True, exist_ok=True)


def http_json(url: str, payload: Optional[Dict[str, Any]] = None, timeout: float = 15.0) -> Dict[str, Any]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Accept": "application/json"}
    if data is not None:
        headers["Content-Type"] = "application/json; charset=utf-8"
    req = urllib.request.Request(url, data=data, headers=headers, method="POST" if data is not None else "GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8", errors="replace"))


def download_artifact(filename: str, dest_dir: Path = RAW_DIR, broker_url: str = BROKER_INTERNAL) -> Path:
    dest = dest_dir / filename
    req = urllib.request.Request(f"{broker_url}/api/artifacts/{filename}", method="GET")
    with urllib.request.urlopen(req, timeout=120.0) as resp:
        dest.write_bytes(resp.read())
    return dest


def submit_job(
    target_agent_id: str,
    operation: str,
    params: Optional[Dict[str, Any]] = None,
    job_id: Optional[str] = None,
    timeout_sec: float = 120.0,
    broker_url: str = BROKER_INTERNAL,
) -> str:
    jid = job_id or f"{target_agent_id}-{uuid.uuid4().hex[:10]}"
    http_json(
        f"{broker_url}/api/jobs",
        {
            "job_id": jid,
            "target_agent_id": target_agent_id,
            "operation": operation,
            "params": params or {},
            "timeout_sec": timeout_sec,
        },
        timeout=10.0,
    )
    return jid


def wait_job(job_id: str, timeout_sec: float = 180.0, poll_s: float = 0.4, broker_url: str = BROKER_INTERNAL) -> Dict[str, Any]:
    t0 = time.time()
    while time.time() - t0 < timeout_sec:
        st = http_json(f"{broker_url}/api/jobs/{job_id}", timeout=10.0)
        if st.get("status") in ("completed", "failed", "timeout", "cancelled"):
            return st
        time.sleep(poll_s)
    raise TimeoutError(f"Job {job_id} timed out after {timeout_sec}s")


def run_job(
    target_agent_id: str,
    operation: str,
    params: Optional[Dict[str, Any]] = None,
    timeout_sec: float = 180.0,
    broker_url: str = BROKER_INTERNAL,
) -> Dict[str, Any]:
    jid = submit_job(target_agent_id, operation, params, timeout_sec=timeout_sec, broker_url=broker_url)
    return wait_job(jid, timeout_sec=timeout_sec, broker_url=broker_url)


def get_agents(broker_url: str = BROKER_INTERNAL) -> Dict[str, Dict[str, Any]]:
    resp = http_json(f"{broker_url}/api/agents", timeout=5.0)
    return {a["agent_id"]: a for a in resp.get("agents", [])}


def run_synchronized_capture(
    capture_id: str,
    center_freq_hz: float,
    gain_db: float,
    sample_rate_hz: float = 2.4e6,
    workload_duration_s: float = 60.0,
    pre_quiet_s: float = 4.0,
    post_quiet_s: float = 4.0,
    modulation_hz: float = 0.5,
    kernel: str = "mixed",
    threads: int = 2,
    distance_cm: Optional[float] = None,
    rep_index: int = 1,
    notes: str = "",
    broker_url: str = BROKER_INTERNAL,
) -> Dict[str, Any]:
    """
    Executes a synchronized measurement capturing SDR data BEFORE, DURING, and AFTER
    the controlled CPU workload on target-pc:
      t = 0 .. pre_quiet_s:                           SDR records idle baseline
      t = pre_quiet_s .. pre_quiet_s + workload_dur:  target-pc executes modulated CPU load
      t = ... .. + post_quiet_s:                      SDR records post-workload idle
    Downloads both the raw SDR .npz/.json and target-pc's transition log.
    """
    total_sdr_dur = pre_quiet_s + workload_duration_s + post_quiet_s

    # 1. Start SDR capture first (non-blocking submit)
    sdr_jid = submit_job(
        "win10-sdr",
        "sdr_capture",
        {
            "capture_id": capture_id,
            "center_freq_hz": center_freq_hz,
            "sample_rate_hz": sample_rate_hz,
            "gain_db": gain_db,
            "duration_sec": total_sdr_dur,
            "block_size": 65536,
            "n_fft_waterfall": 512,
            "n_fft_highres": 4096,
            "save_raw_iq_samples": 262144,
            "tag": f"d={distance_cm}cm_rep={rep_index}_{kernel}",
        },
        timeout_sec=total_sdr_dur + 90.0,
        broker_url=broker_url,
    )

    # Wait for SDR job to be assigned/started, plus pre_quiet_s baseline
    t_wait = time.time()
    while time.time() - t_wait < 15.0:
        st = http_json(f"{broker_url}/api/jobs/{sdr_jid}", timeout=5.0)
        if st.get("status") in ("assigned", "running", "completed", "failed"):
            break
        time.sleep(0.2)

    time.sleep(pre_quiet_s)

    # 2. Trigger controlled CPU workload on target-pc
    wl_start_res = run_job(
        "winxp-lab",
        "start_workload",
        {
            "mode": "modulated",
            "duration_sec": workload_duration_s,
            "modulation_hz": modulation_hz,
            "duty_cycle": 0.5,
            "kernel": kernel,
            "threads": threads,
            "experiment_id": capture_id,
            "tag": notes,
            "save_logs": True,
        },
        timeout_sec=30.0,
        broker_url=broker_url,
    )

    # 3. Wait for SDR capture to finish and upload its .npz
    sdr_res = wait_job(sdr_jid, timeout_sec=total_sdr_dur + 120.0, broker_url=broker_url)

    # 4. Poll target-pc until workload completes and fetch full transition timestamps
    wl_status = None
    t_wl = time.time()
    while time.time() - t_wl < workload_duration_s + 30.0:
        st = run_job("winxp-lab", "get_workload_status", {"include_transitions": True}, timeout_sec=20.0, broker_url=broker_url)
        res_data = (st.get("result") or {}).get("data") or {}
        if not res_data.get("running", False):
            wl_status = st
            break
        time.sleep(0.5)

    # 5. Download SDR raw .npz and .json artifacts from Debian
    sdr_data = (sdr_res.get("result") or {}).get("data") or {}
    npz_file = sdr_data.get("artifact_npz")
    json_file = sdr_data.get("artifact_json")
    local_npz = str(download_artifact(npz_file, RAW_DIR, broker_url)) if npz_file else None
    local_json = str(download_artifact(json_file, META_DIR, broker_url)) if json_file else None

    # 6. Save combined synchronized run record
    record = {
        "capture_id": capture_id,
        "recorded_utc": datetime.now(timezone.utc).isoformat(),
        "distance_cm": distance_cm,
        "rep_index": rep_index,
        "notes": notes,
        "config": {
            "center_freq_hz": center_freq_hz,
            "sample_rate_hz": sample_rate_hz,
            "gain_db": gain_db,
            "workload_duration_s": workload_duration_s,
            "pre_quiet_s": pre_quiet_s,
            "post_quiet_s": post_quiet_s,
            "modulation_hz": modulation_hz,
            "kernel": kernel,
            "threads": threads,
        },
        "local_npz": local_npz,
        "local_sdr_json": local_json,
        "sdr_job": sdr_res,
        "workload_start": wl_start_res,
        "workload_final": wl_status,
    }
    rec_path = META_DIR / f"sync_{capture_id}.json"
    rec_path.write_text(json.dumps(record, indent=2), encoding="utf-8")
    return record


if __name__ == "__main__":
    print("Connected agents:", json.dumps(get_agents(), indent=2))
