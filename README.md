# Math 350 — Discrete Models for Differential Equations

Complete numerical mathematics project and experimental validation codebase for **Math 350** (Department of Mathematics, American University of Beirut, Instructor: Dr. Sophie Moufawad).

- **Hosted PDF Report (106 pages):** [View Online (GitHub Pages)](https://cig00.github.io/Math350/) &middot; [Direct PDF Link](https://cig00.github.io/Math350/Final_Submission.pdf)
- **Pre-Built Windows Executables:** [GitHub Releases](https://github.com/cig00/Math350/releases) (`EMLabAgent.exe` for Windows XP/7 and `EMLab_RTL_Station_v2.exe` for Windows 10/11, built automatically via GitHub Actions)

---

## Project Scope

1. **Problem 1 — Stationary Diffusion–Convection (`problem1-freefem/`):**
   Variational analysis and $\mathbb{P}_1$ finite element approximation of a mixed Dirichlet–Neumann diffusion–convection–reaction problem on a non-convex polygonal domain with two $225^\circ$ re-entrant corners. Includes FreeFEM++ scripts for manufactured-solution verification ($u = e^{-xy}$) and Hessian-based adaptive mesh refinement (`adaptmesh`) across $c \in \{0, 0.125, 0.25, 0.5, 1, 2\}$.

2. **Problem 2 (Adapted) — 2D $\mathrm{TM}_z$ Electromagnetic Wave Propagation (`problem2-matlab/`):**
   Adaptation of the time-dependent heat equation assignment to the second-order hyperbolic 2D $\mathrm{TM}_z$ electromagnetic wave equation modeling radio-frequency leakage from a slotted metallic computer chassis into a truncated exterior domain with first-order Sommerfeld absorbing boundary conditions. Implemented from scratch in MATLAB using three strictly nested conformal $\mathbb{P}_1$ meshes ($4{,}488 \to 17{,}675 \to 70{,}149$ nodes), Newmark average acceleration ($\beta = 1/4, \gamma = 1/2$), AMD-reordered sparse Cholesky factorization, Method of Manufactured Solutions verification, three-grid Richardson convergence analysis, and Faraday loop-probe gradient recovery.

3. **Physical Experimental Validation (`experiment/`):**
   Distributed four-machine measurement pipeline comparing frequency-matched MATLAB FEM predictions against real RF measurements collected from a physical steel-chassis desktop computer (Intel Pentium Dual-Core E5300 @ 2.60 GHz) using a fixed-gain, AGC-disabled **RTL-SDR Blog V3** receiver and vertical telescopic dipole across six randomized distances ($1, 2, 5, 10, 20, 30\text{ cm}$) at $66$, $750$, and $880\text{ MHz}$.

---

## Repository Structure

```text
Math350/
├── .github/workflows/
│   ├── build-and-release.yml      # CI/CD: builds EMLabAgent.exe + EMLab_RTL_Station_v2.exe & publishes Release
│   └── pages.yml                  # Deploys hosted PDF report and project page to GitHub Pages
├── problem1-freefem/              # FreeFEM++ .edp scripts and verified output tables
├── problem2-matlab/               # MATLAB P1-FEM + Newmark solver, MMS verification, sensitivity & figure scripts
├── experiment/
│   ├── xp-agent/                  # Native Win32 C++17 workload controller (EMLabAgent.exe) + v141_xp build script
│   ├── sdr-station/               # Windows 10/11 RTL-SDR Blog V3 acquisition GUI (EMLab_RTL_Station_v2.exe)
│   ├── broker/                    # FastAPI + SQLite central job broker & artifact store (Debian systemd service)
│   ├── orchestrator/              # Synchronized sweep runner and non-uniform lock-in post-processing pipeline
│   └── data/
│       ├── raw/                   # 107 raw compressed .npz hardware captures (wideband, screening, kernels, spatial)
│       ├── metadata/              # Per-capture synchronized JSON metadata and clock-sync logs
│       └── processed/             # Aggregated CSV tables, comparison_metrics.json, and experiment_processed.mat
├── report/
│   ├── Final_Submission.pdf       # Complete 106-page compiled academic report
│   ├── LaTeX/                     # Modular LaTeX source (main text + Appendices A–N)
│   ├── Figures/                   # All Problem 1, Problem 2, and Experimental comparison figures
│   ├── References/references.bib  # Verified BibTeX bibliography (22 entries)
│   ├── setup.jpeg                 # Experimental setup photograph
│   ├── Validation_Summary.md      # Concise verification and validation summary
│   └── Correction_Log.md          # Revision audit log
└── docs/                          # Static site + Final_Submission.pdf served via GitHub Pages
```

---

## Quick Reproduction Guide

### 1. Problem 1 (FreeFEM++)
```bash
cd problem1-freefem
FreeFem++ -nw Problem1_Part2a.edp
FreeFem++ -nw Problem1_Part2b.edp
```

### 2. Problem 2 (MATLAB R2024a+ / R2026b)
```bash
cd problem2-matlab
matlab -batch "verify_mms"                   # Spatial O(h^2)/O(h) and temporal O(tau^2) MMS check
matlab -batch "run_problem2_solution"        # Baseline 100 MHz and 1 GHz 3-grid convergence & snapshots
matlab -batch "run_experimental_freq_fem"    # Level-3 runs at 66, 120, 750, 880 MHz + Level-2 sensitivity
```

### 3. Recomputing Experimental Statistics & Comparison Figures
All statistics (canonical $0.5\text{ Hz}$ non-uniform lock-in demodulation, two-sample Welch–Satterthwaite $95\%$ ratio confidence intervals, and full / reference-excluded FEM discrepancy metrics) can be regenerated directly from the archived raw `.npz` captures:
```bash
pip install -r experiment/orchestrator/requirements.txt
python experiment/orchestrator/process_experiment_data.py

cd problem2-matlab
matlab -batch "generate_validation_figures"
```

### 4. Building the Experimental Executables Locally
Pre-built binaries are attached to every [GitHub Release](https://github.com/cig00/Math350/releases). To build from source on Windows:

- **Target PC Workload Agent (`EMLabAgent.exe`, 32-bit Windows XP SP3 / Windows 7, static `/MT` CRT):**
  ```powershell
  cd experiment/xp-agent
  # Requires lessmsi on PATH for first-time v141_xp SDK provisioning
  python build.py
  ```
  Edit `emlab_config.ini` next to `EMLabAgent.exe` to point `[broker] host` to your broker server.

- **RTL-SDR Acquisition Station (`EMLab_RTL_Station_v2.exe`, Windows 10/11):**
  ```powershell
  cd experiment/sdr-station
  pip install -r requirements.txt
  pyinstaller --clean --noconfirm EMLab_RTL_Station_v2.spec
  ```
  Set the broker URL in the GUI or via the `EMLAB_BROKER_URL` environment variable before launching.

- **Central Job Broker (Linux / Debian):**
  ```bash
  cd experiment/broker
  pip install -r requirements.txt
  uvicorn emlab_broker:app --host 0.0.0.0 --port 8000
  ```

### 5. Recompiling the LaTeX Report
```bash
cd report/LaTeX
tectonic Final_Submission.tex
# or: pdflatex Final_Submission && bibtex Final_Submission && pdflatex Final_Submission && pdflatex Final_Submission
```

---

## Summary of Key Results

- **Problem 1:** Optimal $\mathcal{O}(h^2)$ $L^2$ ($p = 1.999$) and $\mathcal{O}(h)$ $H^1$ ($p = 0.998$) rates on the smooth verification test, and Hessian-based adaptive refinement achieving $p_{L^2} \in [2.01, 2.17]$ across $c \in [0, 2]$.
- **Problem 2 (Numerical Verification):** MMS rates $p_{L^2} = 1.98$, $p_{H^1} = 1.00$, $p_\tau = 2.00$; three-grid Richardson rate $p_{\mathrm{Rich}} = 1.82$ at $100\text{ MHz}$ ($0.356\%$ medium-to-fine discrepancy) and diagnosis of coarse-grid phase dispersion near the ideal closed-cavity benchmark $f_{21} = 1003.5\text{ MHz}$ at $1\text{ GHz}$.
- **Physical RTL-SDR Validation:** $0.5\text{ Hz}$ lock-in captures at $r = 1\text{ cm}$ reach $\mathrm{SNR}_{0.5} = 85.4$ ($19.31\text{ dB}$) at $66\text{ MHz}$ and $55.3$ ($17.43\text{ dB}$) at $750\text{ MHz}$ over $60\text{ s}$ ($0.000\%$ 8-bit ADC clipping across all $78$ spatial repetitions; relative SDs $1.79\%$–$8.32\%$). Above cutoff at $880\text{ MHz}$, the normalized relative field-amplitude proxy correlates strongly with Level-3 MATLAB FEM $|E_z|$ ($r = 0.861$, $\rho = 0.886$; $\mathrm{MAE} = 4.42\text{ dB}$ all 6 points, $5.30\text{ dB}$ excluding $r_0 = 1\text{ cm}$; supplementary post-experiment diagnostic referenced to $r_0 = 2\text{ cm}$: $\mathrm{MAE} = 2.02\text{ dB}$ all 5 / $2.53\text{ dB}$ excluding $r_0$), while $66\text{ MHz}$ and $750\text{ MHz}$ exhibit physically interpretable near-field cable coupling and non-anechoic multipath/standing-wave departures.
