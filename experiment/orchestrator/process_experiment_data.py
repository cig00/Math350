#!/usr/bin/env python3
"""
Quantitative Post-Processing Pipeline for Math 350 Physical Experiment
======================================================================
Reads ALL raw compressed .npz captures from FINALFINAL/Experiment/Raw_Data/
and synchronized JSON records from FINALFINAL/Experiment/Metadata/, computes:
  1. Preliminary wideband Idle vs Active spectral comparison (40 bands).
  2. 4-kernel workload comparison (mixed, int_alu, fp_math, mem_stream).
  3. Exact non-uniform timestamped 0.5 Hz lock-in demodulation across all
     spatial distances r in {1, 2, 5, 10, 20, 30} cm for 66, 750, and 880 MHz.
  4. Mean, sample standard deviation, 95% Student-t confidence intervals,
     and modulation SNR for every (frequency, distance) point.
  5. Direct comparison against MATLAB Level-3 FEM predictions for BOTH
     |Ez(r)| (electric field, vertical dipole observable) and |dB/dt(r)|
     (Faraday magnetic loop observable):
       - MAE, RMSE, mean signed discrepancy (bias), Pearson r, Spearman rho,
         power-law fit exponent alpha with R^2, and per-distance residuals.
  6. Exports Processed_Data/*.csv and Processed_Data/experiment_processed.mat
     for publication-quality figure generation in MATLAB R2026b.
"""
from __future__ import annotations

import csv
import json
import math
from pathlib import Path
from typing import Any, Dict, List, Tuple

import numpy as np
import scipy.io as sio
from scipy import stats

REPO_ROOT = Path(__file__).resolve().parents[2]
RAW_DIR = REPO_ROOT / "experiment" / "data" / "raw"
META_DIR = REPO_ROOT / "experiment" / "data" / "metadata"
PROC_DIR = REPO_ROOT / "experiment" / "data" / "processed"
MATLAB_DIR = REPO_ROOT / "problem2-matlab"
PROC_DIR.mkdir(parents=True, exist_ok=True)


def extract_clean_timeseries(npz_path: Path) -> Dict[str, Any]:
    d = np.load(npz_path)
    t_rel = d["t_rel_s"].astype(np.float64)
    wf = d["wf_dbfs"].astype(np.float64)
    freqs_mhz = d["freqs_wf_hz"].astype(np.float64) / 1e6
    wf_lin = 10.0 ** (wf / 10.0)

    valid = np.ones(len(freqs_mhz), dtype=bool)
    valid[:50] = False
    valid[-50:] = False
    mid = len(freqs_mhz) // 2
    valid[mid - 3 : mid + 4] = False

    med_psd = np.median(wf, axis=0)
    nf = float(np.median(med_psd[valid]))
    clean = valid & (med_psd < nf + 6.0)

    ts_db = np.mean(wf[:, clean], axis=1)
    ts_lin = np.mean(wf_lin[:, clean], axis=1)
    clip_max = float(np.max(d["block_clip_frac"])) * 100.0
    return {
        "t_rel": t_rel,
        "ts_db": ts_db,
        "ts_lin": ts_lin,
        "noise_floor_dbfs": nf,
        "n_clean_bins": int(np.sum(clean)),
        "n_valid_bins": int(np.sum(valid)),
        "clip_max_pct": clip_max,
        "freqs_hr_mhz": d["freqs_hr_hz"].astype(np.float64) / 1e6,
        "psd_hr_mean": d["psd_hr_mean_dbfs"].astype(np.float64),
        "raw_iq_len": int(len(d["raw_iq_burst"])),
    }


def lockin_nonuniform(t_rel: np.ndarray, y: np.ndarray, t_lo: float, t_hi: float) -> Dict[str, Any]:
    m = (t_rel >= t_lo) & (t_rel <= min(t_hi, float(t_rel[-1]) - 0.2))
    tw = t_rel[m]
    yw = y[m] - np.mean(y[m])

    def ls_amp_phase(f: float) -> Tuple[float, float]:
        A = np.column_stack([np.cos(2.0 * np.pi * f * tw), np.sin(2.0 * np.pi * f * tw)])
        coef, *_ = np.linalg.lstsq(A, yw, rcond=None)
        return float(np.hypot(coef[0], coef[1])), float(np.arctan2(coef[1], coef[0]))

    f_grid = np.linspace(0.10, 3.50, 341)
    amps = np.array([ls_amp_phase(f)[0] for f in f_grid], dtype=np.float64)
    a05, ph05 = ls_amp_phase(0.5)
    a15, _ = ls_amp_phase(1.5)
    bg_mask = (f_grid >= 0.25) & (f_grid <= 3.0) & (np.abs(f_grid - 0.5) > 0.12) & (np.abs(f_grid - 1.5) > 0.12) & (np.abs(f_grid - 2.5) > 0.12)
    bg_med = float(np.median(amps[bg_mask])) + 1e-24
    return {
        "amp_05": a05,
        "phase_05": ph05,
        "amp_15": a15,
        "bg_med": bg_med,
        "snr_05": a05 / bg_med,
        "f_grid": f_grid,
        "spectrum": amps,
    }


def load_fem_csv(freq_mhz: int) -> Dict[str, np.ndarray]:
    p = MATLAB_DIR / f"probe_attenuation_{freq_mhz}MHz.csv"
    r_cm, emf_norm, ez_norm, emf_peak, ez_peak = [], [], [], [], []
    with open(p, "r", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            r_cm.append(float(row["r_m"]) * 100.0)
            emf_peak.append(float(row["emf_peak"]))
            emf_norm.append(float(row["emf_norm"]))
            ez_peak.append(float(row["ez_peak"]))
            if "ez_norm" in row:
                ez_norm.append(float(row["ez_norm"]))
            else:
                ez_norm.append(float(row["ez_peak"]) / ez_peak[0])
    return {
        "r_cm": np.array(r_cm),
        "emf_norm": np.array(emf_norm),
        "ez_norm": np.array(ez_norm),
    }


def compute_metrics(exp_db: np.ndarray, sim_db: np.ndarray) -> Dict[str, float]:
    res = exp_db - sim_db
    mae = float(np.mean(np.abs(res)))
    rmse = float(np.sqrt(np.mean(res ** 2)))
    bias = float(np.mean(res))
    r_pear = float(stats.pearsonr(exp_db, sim_db)[0]) if len(exp_db) >= 3 else float("nan")
    r_spear = float(stats.spearmanr(exp_db, sim_db)[0]) if len(exp_db) >= 3 else float("nan")
    return {
        "n_pts": int(len(exp_db)),
        "mae_db": mae,
        "rmse_db": rmse,
        "bias_db": bias,
        "pearson_r": r_pear,
        "spearman_rho": r_spear,
    }


def ratio_log_ci95(mean_r: float, sd_r: float, n_r: int, mean_0: float, sd_0: float, n_0: int, is_ref: bool) -> Dict[str, float]:
    """First-order log-ratio delta propagation with Welch-Satterthwaite small-sample df."""
    if is_ref:
        se_ref = (sd_0 / (math.sqrt(n_0) * mean_0)) if (n_0 > 1 and mean_0 > 0) else 0.0
        t_ref = float(stats.t.ppf(0.975, df=n_0 - 1)) if n_0 > 1 else 0.0
        h_ln = t_ref * se_ref
        return {
            "ratio": 1.0,
            "ci95_lin_lo": 0.0,
            "ci95_lin_hi": 0.0,
            "ci95_db": 0.0,
            "nu_eff": float(n_0 - 1),
            "ref_one_sample_ci95_rel": float(h_ln),
            "ref_one_sample_ci95_db": float((20.0 / math.log(10.0)) * h_ln),
        }
    ratio = mean_r / mean_0
    vr = (sd_r / mean_r) ** 2 / n_r if (n_r > 1 and mean_r > 0) else 0.0
    v0 = (sd_0 / mean_0) ** 2 / n_0 if (n_0 > 1 and mean_0 > 0) else 0.0
    v_tot = vr + v0
    denom = (vr ** 2) / max(n_r - 1, 1) + (v0 ** 2) / max(n_0 - 1, 1)
    nu_eff = (v_tot ** 2) / denom if denom > 0 else float(min(n_r, n_0) - 1)
    t_crit = float(stats.t.ppf(0.975, df=nu_eff))
    h_ln = t_crit * math.sqrt(v_tot)
    lo_val = ratio * math.exp(-h_ln)
    hi_val = ratio * math.exp(+h_ln)
    return {
        "ratio": float(ratio),
        "ci95_lin_lo": float(ratio - lo_val),
        "ci95_lin_hi": float(hi_val - ratio),
        "ci95_db": float((20.0 / math.log(10.0)) * h_ln),
        "nu_eff": float(nu_eff),
        "ref_one_sample_ci95_rel": 0.0,
        "ref_one_sample_ci95_db": 0.0,
    }


def main():
    distances = [1, 2, 5, 10, 20, 30]
    freqs = [66, 750, 880]

    rep_rows: List[Dict[str, Any]] = []
    agg_by_freq: Dict[str, List[Dict[str, Any]]] = {}
    comp_summary: Dict[str, Any] = {}
    mat_export: Dict[str, Any] = {"distances_cm": np.array(distances, dtype=np.float64)}

    for fc in freqs:
        fem = load_fem_csv(fc)
        agg_rows = []
        for r_cm in distances:
            # Find all standard repetitions for (fc, r_cm)
            files = sorted(RAW_DIR.glob(f"dist_{r_cm}cm_{fc}MHz_rep*.npz"))
            if not files:
                continue
            amp_lin_list, field_lin_list, amp_db_list, snr_list, floor_list, clip_list = [], [], [], [], [], []
            for fp in files:
                rep_num = int(fp.stem.split("_rep")[-1])
                ext = extract_clean_timeseries(fp)
                lk_lin = lockin_nonuniform(ext["t_rel"], ext["ts_lin"], 2.5, 17.5)
                lk_db = lockin_nonuniform(ext["t_rel"], ext["ts_db"], 2.5, 17.5)
                field_amp = math.sqrt(max(lk_lin["amp_05"], 0.0))
                amp_lin_list.append(lk_lin["amp_05"])
                field_lin_list.append(field_amp)
                amp_db_list.append(lk_db["amp_05"])
                snr_list.append(lk_lin["snr_05"])
                floor_list.append(ext["noise_floor_dbfs"])
                clip_list.append(ext["clip_max_pct"])
                rep_rows.append({
                    "freq_mhz": fc,
                    "distance_cm": r_cm,
                    "rep": rep_num,
                    "power_05hz_lin": lk_lin["amp_05"],
                    "field_amp_lin": field_amp,
                    "amp_05hz_db": lk_db["amp_05"],
                    "snr_05hz": lk_lin["snr_05"],
                    "noise_floor_dbfs": ext["noise_floor_dbfs"],
                    "clip_max_pct": ext["clip_max_pct"],
                    "filename": fp.name,
                })

            n = len(field_lin_list)
            f_arr = np.array(field_lin_list, dtype=np.float64)
            p_arr = np.array(amp_lin_list, dtype=np.float64)
            f_mean = float(np.mean(f_arr))
            f_sd = float(np.std(f_arr, ddof=1)) if n > 1 else 0.0
            t_crit = float(stats.t.ppf(0.975, df=n - 1)) if n > 1 else 0.0
            f_ci95 = t_crit * f_sd / math.sqrt(n) if n > 1 else 0.0

            p_mean = float(np.mean(p_arr))
            p_sd = float(np.std(p_arr, ddof=1)) if n > 1 else 0.0

            agg_rows.append({
                "distance_cm": r_cm,
                "n_reps": n,
                "field_mean": f_mean,
                "field_sd": f_sd,
                "field_rsd_pct": float(100.0 * f_sd / f_mean) if f_mean > 0 else 0.0,
                "field_ci95": f_ci95,
                "power_mean": p_mean,
                "power_sd": p_sd,
                "snr_mean": float(np.mean(snr_list)),
                "snr_mean_db": float(10.0 * math.log10(max(float(np.mean(snr_list)), 1e-12))),
                "snr_min": float(np.min(snr_list)),
                "floor_mean_dbfs": float(np.mean(floor_list)),
                "clip_max_pct": float(np.max(clip_list)),
            })

        if not agg_rows:
            continue

        # Normalize to nearest reliable reference position (r0 = 1 cm) with full two-sample ratio uncertainty propagation
        ref_row = agg_rows[0]
        ref_field = ref_row["field_mean"]
        ref_sd = ref_row["field_sd"]
        ref_n = ref_row["n_reps"]
        ref_r_cm = ref_row["distance_cm"]

        r_vec = np.array([row["distance_cm"] for row in agg_rows], dtype=np.float64)
        exp_norm = np.zeros(len(agg_rows), dtype=np.float64)
        exp_norm_sd = np.zeros(len(agg_rows), dtype=np.float64)
        exp_ci95_lo = np.zeros(len(agg_rows), dtype=np.float64)
        exp_ci95_hi = np.zeros(len(agg_rows), dtype=np.float64)
        exp_db = np.zeros(len(agg_rows), dtype=np.float64)
        exp_db_ci95 = np.zeros(len(agg_rows), dtype=np.float64)
        nu_eff_arr = np.zeros(len(agg_rows), dtype=np.float64)

        for idx, row in enumerate(agg_rows):
            rc = ratio_log_ci95(row["field_mean"], row["field_sd"], row["n_reps"], ref_field, ref_sd, ref_n, is_ref=(idx == 0))
            exp_norm[idx] = rc["ratio"]
            exp_norm_sd[idx] = row["field_sd"] / ref_field
            exp_ci95_lo[idx] = rc["ci95_lin_lo"]
            exp_ci95_hi[idx] = rc["ci95_lin_hi"]
            exp_db[idx] = 20.0 * math.log10(max(rc["ratio"], 1e-12))
            exp_db_ci95[idx] = rc["ci95_db"]
            nu_eff_arr[idx] = rc["nu_eff"]
            if idx == 0:
                ref_one_sample_ci95_rel = rc["ref_one_sample_ci95_rel"]
                ref_one_sample_ci95_db = rc["ref_one_sample_ci95_db"]

        # Interpolate FEM at exact experimental distances and normalize to same ref_r_cm
        fem_ez_raw = np.interp(r_vec, fem["r_cm"], fem["ez_norm"])
        fem_emf_raw = np.interp(r_vec, fem["r_cm"], fem["emf_norm"])
        fem_ez_norm = fem_ez_raw / fem_ez_raw[0]
        fem_emf_norm = fem_emf_raw / fem_emf_raw[0]
        fem_ez_db = 20.0 * np.log10(fem_ez_norm)
        fem_emf_db = 20.0 * np.log10(fem_emf_norm)

        # Supplementary post-experiment diagnostic referenced to r0 = 2 cm (indices 1..5)
        exp_2cm_db = 20.0 * np.log10(exp_norm[1:] / exp_norm[1])
        fem_ez_2cm_db = 20.0 * np.log10(fem_ez_norm[1:] / fem_ez_norm[1])
        fem_emf_2cm_db = 20.0 * np.log10(fem_emf_norm[1:] / fem_emf_norm[1])

        # Log-log power-law fit A(r) ~ C * r^alpha
        slope_exp, intercept_exp, rval_exp, pval_exp, stderr_exp = stats.linregress(np.log(r_vec), np.log(exp_norm))
        slope_fem_ez, _, _, _, _ = stats.linregress(np.log(r_vec), np.log(fem_ez_norm))

        for idx, row in enumerate(agg_rows):
            row["ref_distance_cm"] = ref_r_cm
            row["exp_norm"] = float(exp_norm[idx])
            row["exp_norm_sd"] = float(exp_norm_sd[idx])
            row["exp_norm_ci95_lo"] = float(exp_ci95_lo[idx])
            row["exp_norm_ci95_hi"] = float(exp_ci95_hi[idx])
            row["exp_db"] = float(exp_db[idx])
            row["exp_db_ci95"] = float(exp_db_ci95[idx])
            row["nu_eff"] = float(nu_eff_arr[idx])
            row["fem_ez_norm"] = float(fem_ez_norm[idx])
            row["fem_ez_db"] = float(fem_ez_db[idx])
            row["fem_emf_norm"] = float(fem_emf_norm[idx])
            row["fem_emf_db"] = float(fem_emf_db[idx])
            row["resid_ez_db"] = float(exp_db[idx] - fem_ez_db[idx])
            row["resid_emf_db"] = float(exp_db[idx] - fem_emf_db[idx])
            row["rel_err_ez_pct"] = float(100.0 * (exp_norm[idx] - fem_ez_norm[idx]) / fem_ez_norm[idx])

        agg_by_freq[f"{fc}MHz"] = agg_rows
        comp_summary[f"{fc}MHz"] = {
            "n_positions": len(agg_rows),
            "ref_distance_cm": ref_r_cm,
            "ref_one_sample_ci95_rel": ref_one_sample_ci95_rel,
            "ref_one_sample_ci95_db": ref_one_sample_ci95_db,
            "vs_fem_Ez_all": compute_metrics(exp_db, fem_ez_db),
            "vs_fem_Ez_excl_ref": compute_metrics(exp_db[1:], fem_ez_db[1:]),
            "vs_fem_EMF_all": compute_metrics(exp_db, fem_emf_db),
            "vs_fem_EMF_excl_ref": compute_metrics(exp_db[1:], fem_emf_db[1:]),
            "diag_ref2cm_vs_fem_Ez_all": compute_metrics(exp_2cm_db, fem_ez_2cm_db),
            "diag_ref2cm_vs_fem_Ez_excl_ref": compute_metrics(exp_2cm_db[1:], fem_ez_2cm_db[1:]),
            "exp_power_law_slope": float(slope_exp),
            "exp_power_law_r2": float(rval_exp ** 2),
            "exp_power_law_se": float(stderr_exp),
            "fem_ez_power_law_slope": float(slope_fem_ez),
        }

        # Populate MATLAB struct arrays
        pfx = f"f{fc}"
        mat_export[f"{pfx}_r_cm"] = r_vec
        mat_export[f"{pfx}_exp_norm"] = exp_norm
        mat_export[f"{pfx}_exp_sd"] = exp_norm_sd
        mat_export[f"{pfx}_exp_ci95_lo"] = exp_ci95_lo
        mat_export[f"{pfx}_exp_ci95_hi"] = exp_ci95_hi
        mat_export[f"{pfx}_exp_db"] = exp_db
        mat_export[f"{pfx}_exp_db_lo"] = exp_db_ci95
        mat_export[f"{pfx}_exp_db_hi"] = exp_db_ci95
        mat_export[f"{pfx}_fem_r_cm"] = fem["r_cm"]
        mat_export[f"{pfx}_fem_ez_norm"] = fem["ez_norm"] / np.interp(ref_r_cm, fem["r_cm"], fem["ez_norm"])
        mat_export[f"{pfx}_fem_emf_norm"] = fem["emf_norm"] / np.interp(ref_r_cm, fem["r_cm"], fem["emf_norm"])
        mat_export[f"{pfx}_fem_ez_at_r"] = fem_ez_norm
        mat_export[f"{pfx}_fem_ez_db_at_r"] = fem_ez_db
        mat_export[f"{pfx}_fem_emf_db_at_r"] = fem_emf_db
        mat_export[f"{pfx}_snr_mean"] = np.array([row["snr_mean"] for row in agg_rows])

    # Export per-repetition CSV
    if rep_rows:
        with open(PROC_DIR / "spatial_repetitions_all.csv", "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(rep_rows[0].keys()))
            w.writeheader()
            w.writerows(rep_rows)

    # Export aggregated CSV per frequency
    for k, rows in agg_by_freq.items():
        with open(PROC_DIR / f"spatial_summary_{k}.csv", "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)

    # Export 60-second time-domain & modulation-spectrum reference traces if present
    for fc in [66, 750]:
        for r_tag in ["1cm", "10cm"]:
            fp = RAW_DIR / f"dist_{r_tag}_{fc}MHz_long60s.npz"
            if fp.exists():
                ext = extract_clean_timeseries(fp)
                lk = lockin_nonuniform(ext["t_rel"], ext["ts_lin"], 2.5, 63.5)
                tag = f"long60s_{r_tag}_{fc}"
                mat_export[f"{tag}_t_rel"] = ext["t_rel"]
                mat_export[f"{tag}_ts_db"] = ext["ts_db"]
                mat_export[f"{tag}_ts_lin"] = ext["ts_lin"]
                mat_export[f"{tag}_f_mod"] = lk["f_grid"]
                mat_export[f"{tag}_spec_lin"] = lk["spectrum"]

    # Export PC-OFF vs Idle vs Active wideband scan & 4-kernel comparison for MATLAB plotting
    if (RAW_DIR / "prelim_scan_idle.npz").exists() and (RAW_DIR / "prelim_scan_active.npz").exists():
        di = np.load(RAW_DIR / "prelim_scan_idle.npz")
        da = np.load(RAW_DIR / "prelim_scan_active.npz")
        mat_export["scan_center_mhz"] = di["center_freqs_hz"] / 1e6
        mat_export["scan_idle_band_dbfs"] = di["band_power_dbfs"]
        mat_export["scan_active_band_dbfs"] = da["band_power_dbfs"]
        mat_export["scan_idle_floor_dbfs"] = di["noise_floor_dbfs"]
        mat_export["scan_active_floor_dbfs"] = da["noise_floor_dbfs"]
        if (RAW_DIR / "prelim_scan_pc_off.npz").exists():
            do = np.load(RAW_DIR / "prelim_scan_pc_off.npz")
            mat_export["scan_off_floor_dbfs"] = do["noise_floor_dbfs"]
            mat_export["scan_off_band_dbfs"] = do["band_power_dbfs"]

    if (META_DIR / "kernel_comparison_summary.json").exists():
        kdata = json.loads((META_DIR / "kernel_comparison_summary.json").read_text())
        krows = kdata["results"]
        mat_export["kernel_66_amp_db"] = np.array([r["amp_05hz_db"] for r in krows if r["center_mhz"] == 66.0])
        mat_export["kernel_66_snr"] = np.array([r["snr_db"] for r in krows if r["center_mhz"] == 66.0])
        mat_export["kernel_750_amp_db"] = np.array([r["amp_05hz_db"] for r in krows if r["center_mhz"] == 750.0])
        mat_export["kernel_750_snr"] = np.array([r["snr_db"] for r in krows if r["center_mhz"] == 750.0])

    sio.savemat(str(PROC_DIR / "experiment_processed.mat"), mat_export)
    (PROC_DIR / "comparison_metrics.json").write_text(
        json.dumps({"summary": comp_summary, "aggregated": agg_by_freq}, indent=2), encoding="utf-8"
    )
    print("=== Processed Experimental Data Summary ===")
    print(json.dumps(comp_summary, indent=2))


if __name__ == "__main__":
    main()
