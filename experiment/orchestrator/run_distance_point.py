#!/usr/bin/env python3
"""
Reusable Multi-Frequency Spatial Distance Acquisition Script
Runs 5 independent repetitions at 66 MHz, 5 at 750 MHz, and 3 at 880 MHz
(plus optional 60-second long-duration reference runs at 66 & 750 MHz)
at a fixed physical distance r (cm) with fixed manual gain (36.4 dB, AGC OFF).
"""
import argparse
import json
import sys
import time
import numpy as np
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import emlab_orchestrator as orch

GAIN_DB = 36.4
SAMPLE_RATE = 2.4e6


def run_sync_tuned(
    capture_id: str,
    center_freq_hz: float,
    workload_duration_s: float,
    pre_quiet_s: float,
    sdr_req_dur_s: float,
    distance_cm: float,
    rep_index: int,
    notes: str = "",
):
    """Synchronized capture with calibrated SDR block-count duration (accounting for inline FFT ~1.7x factor)."""
    sdr_jid = orch.submit_job(
        "win10-sdr",
        "sdr_capture",
        {
            "capture_id": capture_id,
            "center_freq_hz": center_freq_hz,
            "sample_rate_hz": SAMPLE_RATE,
            "gain_db": GAIN_DB,
            "duration_sec": sdr_req_dur_s,
            "block_size": 65536,
            "n_fft_waterfall": 512,
            "n_fft_highres": 4096,
            "save_raw_iq_samples": 262144,
            "tag": f"d={distance_cm}cm_rep={rep_index}_mixed",
        },
        timeout_sec=sdr_req_dur_s * 2.5 + 90.0,
    )

    t_w = time.time()
    while time.time() - t_w < 15.0:
        st = orch.http_json(f"{orch.BROKER_INTERNAL}/api/jobs/{sdr_jid}", timeout=5.0)
        if st.get("status") in ("assigned", "running", "completed", "failed"):
            break
        time.sleep(0.2)

    # Wait for SDR init/sync (~2.0s) + pre_quiet baseline
    time.sleep(pre_quiet_s + 1.5)

    wl_start = orch.run_job(
        "winxp-lab",
        "start_workload",
        {
            "mode": "modulated",
            "duration_sec": workload_duration_s,
            "modulation_hz": 0.5,
            "duty_cycle": 0.5,
            "kernel": "mixed",
            "threads": 2,
            "experiment_id": capture_id,
            "tag": notes,
            "save_logs": True,
        },
        timeout_sec=30.0,
    )

    sdr_res = orch.wait_job(sdr_jid, timeout_sec=sdr_req_dur_s * 2.5 + 120.0)

    wl_final = None
    t_wl = time.time()
    while time.time() - t_wl < workload_duration_s + 30.0:
        st = orch.run_job("winxp-lab", "get_workload_status", {"include_transitions": True}, timeout_sec=45.0)
        if not ((st.get("result") or {}).get("data") or {}).get("running", False):
            wl_final = st
            break
        time.sleep(0.5)

    sd = (sdr_res.get("result") or {}).get("data") or {}
    npz_name = sd.get("artifact_npz")
    json_name = sd.get("artifact_json")
    local_npz = str(orch.download_artifact(npz_name, orch.RAW_DIR)) if npz_name else None
    local_json = str(orch.download_artifact(json_name, orch.META_DIR)) if json_name else None

    record = {
        "capture_id": capture_id,
        "distance_cm": distance_cm,
        "rep_index": rep_index,
        "notes": notes,
        "config": {
            "center_freq_hz": center_freq_hz,
            "sample_rate_hz": SAMPLE_RATE,
            "gain_db": GAIN_DB,
            "workload_duration_s": workload_duration_s,
            "pre_quiet_s": pre_quiet_s,
            "modulation_hz": 0.5,
            "kernel": "mixed",
            "threads": 2,
        },
        "local_npz": local_npz,
        "local_sdr_json": local_json,
        "sdr_job": sdr_res,
        "workload_start": wl_start,
        "workload_final": wl_final,
    }
    (orch.META_DIR / f"sync_{capture_id}.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    return record


def quick_score(npz_path: Path, t_lo: float, t_hi: float):
    d = np.load(npz_path)
    t_rel = d["t_rel_s"]
    wf = d["wf_dbfs"].astype(np.float64)
    freqs = d["freqs_wf_hz"] / 1e6
    wf_lin = 10.0 ** (wf / 10.0)
    valid = np.ones(len(freqs), dtype=bool)
    valid[:50] = False; valid[-50:] = False
    mid = len(freqs) // 2; valid[mid-3:mid+4] = False
    med_psd = np.median(wf, axis=0)
    nf = float(np.median(med_psd[valid]))
    clean = valid & (med_psd < nf + 6.0)

    ts_db = np.mean(wf[:, clean], axis=1)
    ts_lin = np.mean(wf_lin[:, clean], axis=1)

    m_t = (t_rel >= t_lo) & (t_rel <= min(t_hi, float(t_rel[-1]) - 0.3))
    tw = t_rel[m_t]
    y_db = ts_db[m_t] - np.mean(ts_db[m_t])
    y_lin = ts_lin[m_t] - np.mean(ts_lin[m_t])

    def ls_amp(y, f):
        A = np.column_stack([np.cos(2.0 * np.pi * f * tw), np.sin(2.0 * np.pi * f * tw)])
        coef, *_ = np.linalg.lstsq(A, y, rcond=None)
        return float(np.hypot(coef[0], coef[1]))

    a05_db = ls_amp(y_db, 0.5)
    a05_lin = ls_amp(y_lin, 0.5)
    f_grid = np.linspace(0.25, 3.0, 111)
    bg_f = f_grid[(np.abs(f_grid - 0.5) > 0.12) & (np.abs(f_grid - 1.5) > 0.12) & (np.abs(f_grid - 2.5) > 0.12)]
    bg_db = float(np.median([ls_amp(y_db, f) for f in bg_f])) + 1e-18
    bg_lin = float(np.median([ls_amp(y_lin, f) for f in bg_f])) + 1e-18
    return {
        "dur_s": float(t_rel[-1]),
        "amp_05hz_db": a05_db,
        "snr_db": a05_db / bg_db,
        "amp_05hz_lin": a05_lin,
        "snr_lin": a05_lin / bg_lin,
        "noise_floor_dbfs": nf,
        "clip_pct": float(np.max(d["block_clip_frac"])) * 100.0,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dist-cm", type=float, required=True)
    ap.add_argument("--include-60s", action="store_true")
    ap.add_argument("--only-freq", type=float, default=None)
    args = ap.parse_args()
    r_cm = args.dist_cm
    r_tag = f"{int(r_cm)}cm" if float(r_cm).is_integer() else f"{r_cm}cm"

    plan = [
        (66.0, 5),
        (750.0, 5),
        (880.0, 3),
    ]
    if args.only_freq is not None:
        plan = [(fc, n) for (fc, n) in plan if abs(fc - args.only_freq) < 0.1]

    print(f"======================================================================", flush=True)
    print(f"  Spatial Measurement at r = {r_cm} cm (gain = {GAIN_DB} dB, AGC = OFF)", flush=True)
    print(f"======================================================================", flush=True)

    all_rows = []
    for fc, nreps in plan:
        print(f"\n--- Band {fc:.1f} MHz ({nreps} independent reps x 14s modulated workload) ---", flush=True)
        for rep in range(1, nreps + 1):
            cid = f"dist_{r_tag}_{int(fc)}MHz_rep{rep}"
            rec = run_sync_tuned(
                capture_id=cid,
                center_freq_hz=fc * 1e6,
                workload_duration_s=14.0,
                pre_quiet_s=3.0,
                sdr_req_dur_s=13.5,
                distance_cm=r_cm,
                rep_index=rep,
                notes=f"spatial_r={r_cm}cm_f={fc}MHz_rep={rep}",
            )
            m = quick_score(Path(rec["local_npz"]), t_lo=2.5, t_hi=17.5)
            m.update({"capture_id": cid, "distance_cm": r_cm, "center_mhz": fc, "rep": rep, "wl_s": 14.0})
            all_rows.append(m)
            print(
                f"  rep {rep}/{nreps} | dur={m['dur_s']:4.1f}s | 0.5Hz={m['amp_05hz_db']:.4f} dB (SNR={m['snr_db']:5.1f}) "
                f"| LinPow={m['amp_05hz_lin']:.3e} (SNR={m['snr_lin']:5.1f}) | floor={m['noise_floor_dbfs']:.1f} | clip={m['clip_pct']:.3f}%",
                flush=True,
            )

    if args.include_60s:
        for fc in [66.0, 750.0]:
            print(f"\n--- Long 60-Second Reference Capture at r = {r_cm} cm, {fc:.1f} MHz ---", flush=True)
            cid = f"dist_{r_tag}_{int(fc)}MHz_long60s"
            rec = run_sync_tuned(
                capture_id=cid,
                center_freq_hz=fc * 1e6,
                workload_duration_s=60.0,
                pre_quiet_s=3.0,
                sdr_req_dur_s=40.0,
                distance_cm=r_cm,
                rep_index=99,
                notes=f"spatial_long60s_r={r_cm}cm_f={fc}MHz",
            )
            m = quick_score(Path(rec["local_npz"]), t_lo=2.5, t_hi=63.5)
            m.update({"capture_id": cid, "distance_cm": r_cm, "center_mhz": fc, "rep": 99, "wl_s": 60.0})
            all_rows.append(m)
            print(
                f"  60s ref | dur={m['dur_s']:4.1f}s | 0.5Hz={m['amp_05hz_db']:.4f} dB (SNR={m['snr_db']:5.1f}) "
                f"| LinPow={m['amp_05hz_lin']:.3e} (SNR={m['snr_lin']:5.1f}) | clip={m['clip_pct']:.3f}%",
                flush=True,
            )

    out_p = orch.META_DIR / f"summary_dist_{r_tag}.json"
    out_p.write_text(json.dumps({"distance_cm": r_cm, "gain_db": GAIN_DB, "rows": all_rows}, indent=2), encoding="utf-8")
    print(f"\n=== COMPLETED r = {r_cm} cm -> saved {out_p} ===", flush=True)


if __name__ == "__main__":
    main()
