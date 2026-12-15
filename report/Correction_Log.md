# Correction Log — Final Math 350 Submission (`Final_Submission.pdf`)

**Date:** December 15, 2026  

All corrections below were validated directly against the original raw hardware captures (`Experiment/Raw_Data/`), MATLAB simulation outputs (`Problem2_MATLAB/results_experimental_freqs.mat` and `run_experimental_freq_fem.m`), and authoritative publisher/Crossref bibliographic records. No original experimental measurements or mathematical derivations were deleted or altered.

---

## Summary of Targeted Corrections

### 1. SNR Definition and Decibel Conversion (Section 6.2, Section 6.4, Tables 7, 8, 23, Abstract, Conclusion, Appendix L)
- **Issue Identified:** Section 6.4 reported `SNR_lin = 85.4 (SNR_dB = 86.6)` at $66\text{ MHz}$ and `SNR_lin = 55.3 (SNR_dB = 56.4)` at $750\text{ MHz}$. Inspection of `process_experiment_data.py` confirmed that `86.6` and `56.4` were dimensionless lock-in ratios computed on the dB-valued time series (`ts_db`), **not** logarithmic decibel conversions of `85.4` and `55.3`.
- **Correction Applied:** Standardized the entire report on a single canonical definition (Eq. `\eqref{eq:snr_def}`):
  $$\mathrm{SNR}_{0.5} := \frac{\Delta P_{0.5}}{\operatorname{median}_{f \in \mathcal{F}_{\mathrm{bg}}} \Delta P(f)}, \qquad \mathrm{SNR}_{0.5,\mathrm{dB}} := 10\log_{10}(\mathrm{SNR}_{0.5}).$$
  - $66\text{ MHz}$ ($60\text{ s}$, $r = 1\text{ cm}$): $\mathrm{SNR}_{0.5} = 85.4 \implies 10\log_{10}(85.4) = \mathbf{19.31\text{ dB}}$.
  - $750\text{ MHz}$ ($60\text{ s}$, $r = 1\text{ cm}$): $\mathrm{SNR}_{0.5} = 55.3 \implies 10\log_{10}(55.3) = \mathbf{17.43\text{ dB}}$.
  - Updated Table~\ref{tab:kernels} (4-kernel study), Table~\ref{tab:spatial_summary}, Figure~\ref{fig:exp_modspec} caption, Appendix L, Appendix M, `Validation_Summary.md`, and the Conclusion to report this single canonical ratio and its exact $10\log_{10}$ decibel power-ratio value consistently.

### 2. Reconciled Preliminary 13-Band Screening SNRs (Section 6.2 & Appendix M Table~\ref{tab:app_screening})
- **Issue Identified:** Section 6.2 listed screening SNRs of `17.0 / 21.8 / 15.3` ($66 / 750 / 880\text{ MHz}$), whereas Appendix M Table~\ref{tab:app_screening} listed `6.6 / 7.7 / 5.2`.
- **Root Cause Found:** The earlier Appendix M generator used a restricted low-frequency background grid (`[0.25..0.42, 0.58..0.85] Hz`) instead of the canonical off-harmonic band $\mathcal{F}_{\mathrm{bg}} = [0.25, 3.0]\text{ Hz} \setminus \{0.5, 1.5, 2.5\}\text{ Hz}$ implemented in `process_experiment_data.lockin_nonuniform`, while Section 6.2 cited numbers from an earlier quick-screening readout.
- **Correction Applied:** Re-evaluated all $13$ raw screening `.npz` files with the exact canonical `process_experiment_data.lockin_nonuniform` estimator over $[2.5\text{ s}, t_{\mathrm{end}}-2.5\text{ s}]$ and harmonized both Section 6.2 and Appendix M Table~\ref{tab:app_screening}:
  - $66\text{ MHz}$: $\mathrm{SNR}_{0.5} = \mathbf{15.3}$ ($11.85\text{ dB}$) — Selected
  - $750\text{ MHz}$: $\mathrm{SNR}_{0.5} = \mathbf{15.1}$ ($11.79\text{ dB}$) — Selected
  - $880\text{ MHz}$: $\mathrm{SNR}_{0.5} = \mathbf{7.5}$ ($8.77\text{ dB}$) — Selected
  - Rejected null/interfered bands ($100, 166, 450, 600, 820, 950, 1000\text{ MHz}$): $\mathrm{SNR}_{0.5} \le 2.7$ (exact values tabulated in Table~\ref{tab:app_screening}).

### 3. Calibrated Scientific Claims & Observable Definitions (Abstract, Sections 6, 7, 8, 9, Appendix L)
- **Corrections Applied:**
  - Explicitly defined $A_{\mathrm{exp}}(r) = \sqrt{\Delta P_{0.5}(r)}$ as an uncalibrated **relative field-amplitude proxy** (relying on stationary source modulation depth, linear passive dipole response, and receiver linearity) rather than a direct calibrated measurement of $E_z$.
  - Framed the $r_0 = 2\text{ cm}$ re-normalization at $880\text{ MHz}$ strictly as a **supplementary post-experiment diagnostic** assessing sensitivity to the $1\text{ cm}$ point, rather than independent confirmation of antenna detuning.
  - Recalibrated mechanistic attributions in Sections 6, 7, 8, and 9:
    - $1\text{ cm} \to 2\text{ cm}$ increase: reproducible observation is experimentally demonstrated; dipole impedance detuning/coupling is a plausible physical interpretation (requires VNA $S_{11}$ measurement to prove independently).
    - $66\text{ MHz}$ flat decay: common-mode cable radiation is a plausible physical interpretation requiring independent cable-isolation controls.
    - $750\text{ MHz}$ non-monotonic pattern ($30\text{ cm}$ peak): consistent with multipath interference, room standing waves, and potentially cable reradiation; one-axis measurements do not independently separate these mechanisms.
    - Clarified that tight repeatability does not rule out systematic errors (positioning, room reflections), that $0.000\%$ 8-bit ADC clipping does not rule out all front-end analog nonlinearities, and that enlarging the Sommerfeld box assesses sensitivity to outer boundary placement rather than establishing exact infinite-domain truncation error.

### 4. Statistical Analysis, Relative SD Range & Reference-Uncertainty Propagation (`process_experiment_data.py`, `generate_validation_figures.m`, Tables 8 & 9, Figs. `exp_04`, `exp_05`, `exp_07`, Appendices L & M)
- **Issue Identified:**
  1. Relative sample SD range was previously stated as `1.8%–6.0%`, omitting `750 MHz @ 5 cm` (`8.32%`).
  2. Normalized CIs did not propagate uncertainty from the shared normalization reference $\bar{A}_{\mathrm{exp}}(r_0)$.
  3. Comparison metrics included $r_0$, where zero residual is forced by definition.
- **Corrections Applied:**
  1. Recalculated relative sample SDs ($s/\bar{A}$) across all 18 `(frequency, distance)` cells (78 captures): exact range is **$1.79\%$** (`750 MHz, 1 cm`) to **$8.32\%$** (`750 MHz, 5 cm`); now printed explicitly in Table~\ref{tab:spatial_summary}.
  2. Upgraded `process_experiment_data.py` with first-order log-ratio delta propagation and Welch–Satterthwaite small-sample effective degrees of freedom $\nu_{\mathrm{eff}}$ (Eq. `\eqref{eq:ratio_se}`, Appendix~\ref{app:subsec_ratio_ci}) for every $r \neq r_0$, while fixing $R(r_0) \equiv 1$ ($0.00\text{ dB}$) at $r_0$ and reporting the one-sample $95\%$ reference repeatability CI separately ($\pm 4.45\%$ / $\pm 0.39\text{ dB}$ at $66\text{ MHz}$; $\pm 2.23\%$ / $\pm 0.19\text{ dB}$ at $750\text{ MHz}$; $\pm 4.55\%$ / $\pm 0.40\text{ dB}$ at $880\text{ MHz}$).
  3. Documented shared-reference statistical covariance across normalized ratios and separated repeatability from systematic uncertainty.
  4. Added **reference-excluded comparison metrics** alongside full-set metrics in Table~\ref{tab:comparison_metrics} (for $r_0 = 1\text{ cm}$ vs. FEM $|E_z|$ over the 5 non-reference points: `66 MHz` MAE $10.27\text{ dB}$, RMSE $11.35\text{ dB}$, $r = +0.582$; `750 MHz` MAE $6.58\text{ dB}$, RMSE $8.56\text{ dB}$, $r = -0.156$; `880 MHz` MAE $5.30\text{ dB}$, RMSE $5.74\text{ dB}$, $r = +0.878$, $\rho = +0.900$; and for post-experiment diagnostic $r_0 = 2\text{ cm}$ over 4 non-reference points at `880 MHz`: MAE $2.53\text{ dB}$, RMSE $3.33\text{ dB}$, $r = +0.738$, $\rho = +0.800$).
  5. Regenerated MATLAB publication figures (`exp_04`, `exp_05`, `exp_07`, plus all others in `Figures/exp/`) directly from the updated `experiment_processed.mat`.

### 5. Sensitivity-Analysis Parameter Consistency (Sections 5.4 & 7.3)
- **Issue Identified:** Section 7.3 listed an enlarged domain of `[-0.90, 1.10] x [-0.90, 0.90]` and slightly inconsistent $750\text{ MHz}$ dB shifts (`-14.12..-14.29`, `-14.15 -> -13.89`), disagreeing with Section 5.4 and `run_experimental_freq_fem.m`.
- **Correction Applied:** Verified exact parameters and outputs directly from `run_experimental_freq_fem.m` and `results_experimental_freqs.mat` (Level 2 mesh, $h_{\mathrm{near}} = 6\text{ mm}$, $\tau = T_{\mathrm{per}}/32$) and unified Sections 5.4 and 7.3:
  - Baseline domain: $[-0.60, 0.80] \times [-0.60, 0.60]\text{ m}^2$ ($h_{\mathrm{far},0} = 40\text{ mm}$).
  - Enlarged domain: $[-1.00, 1.20] \times [-1.00, 1.00]\text{ m}^2$ ($h_{\mathrm{far},0} = 45\text{ mm}$).
  - Source coordinate sweep ($x_{\mathrm{CPU}} \in \{0.10, 0.15, 0.25\}\text{ m}$): `66 MHz` $|E_z(30\text{ cm})| = -17.42\text{ dB}$ identically; `750 MHz` $|E_z(30\text{ cm})| = -14.05, -14.11, -14.26\text{ dB}$ (total span $0.21\text{ dB}$).
  - Outer-box enlargement shift ($x_{\mathrm{CPU}} = 0.15\text{ m}$): `66 MHz` $-17.42 \to -19.47\text{ dB}$ ($\Delta = -2.05\text{ dB}$); `750 MHz` $-14.11 \to -13.85\text{ dB}$ ($\Delta = +0.26\text{ dB}$).

### 6. Complete Bibliography Verification (`References/references.bib`)
- **Verified All 22 Entries** against Crossref API and publisher ISBN records:
  - **`wada2021pdn`:** Corrected first author from `Shota Wada` to **`Shinpei Wada`** and DOI from `10.1109/TEMC.2021.3069153` to **`10.1109/TEMC.2021.3062417`** (IEEE Trans. EMC, 63(5), 1322–1332, 2021).
  - **`wang2021physical`:** Replaced truncated `Wang, M.-Z. and others` with the complete Crossref-verified nine-author list (`Meizhi Wang, Vishnuvardhan V. Iyer, Shanshan Xie, Ge Li, Sanu K. Mathew, Raghavan Kumar, Michael Orshansky, Ali E. Yilmaz, Jaydeep P. Kulkarni`), DOI `10.1109/CICC51472.2021.9431438`.
  - **`wang1992`:** Expanded initials to full Crossref-verified author names (`Yue-Cong Wang, Viriyawan Murti, Somasundaram Valliappan`), DOI `10.1002/eqe.4290211104`.
  - Confirmed exact titles, volumes, issues, page numbers, years, DOIs, and ISBNs for all other 19 references (`newmark1959method`, `engquist1977absorbing`, `jin2014finite`, `monk2003finite`, `evans2010pde`, `brenner2008mathematical`, `hughes2000fem`, `robinson1998shielding`, `vaneck1985electromagnetic`, `quisquater2001ema`, `gandolfi2001electromagnetic`, `agrawal2002em`, `kuhn2013compromising`, `callan2014practical`, `genkin2015stealing`, `camurati2018screaming`, `ma2023emsim`, `hecht2012freefem`, `berenger1994`).

### 7. Mathematical Precision Review (Sections 1, 3, 5, 9)
- **Problem 1 Aubin–Nitsche Non-Convexity Caveat (`sec01_problem1.tex`):** Explicitly noted that the two $225^\circ$ re-entrant corners restrict adjoint elliptic regularity to $H^{1+s}(\Omega)$ ($s < 1$) for general data, so theoretical worst-case $L^2$ convergence is $\mathcal{O}(h^{1+s})$; the observed rates $p(L^2) = 1.999$ and $p(H^1) = 0.998$ occur because the smooth manufactured test $u = e^{-xy}$ does not excite singular corner modes.
- **Problem 2 Well-Posedness Assumptions (`sec03_p2_variational.tex`):** Explicitly stated data regularity assumptions ($f \in L^2(0,T; L^2(\Omega))$, $u_0 \in V$, $u_1 \in L^2(\Omega)$) and clarified that Appendix~\ref{app:energy} proves a priori energy stability and uniqueness while existence follows from the standard Faedo--Galerkin / Lions--Magenes theorem.
- **MMS & Convergence Wording (`sec05_p2_impl_verif.tex`, Abstract, Conclusion):** Replaced "error-free FEM assembly" and "proving" with "numerical verification evidence of correct implementation", distinguished observed vs. proven rates, explicitly noted that Level~3 serves as a fine-grid reference rather than the exact PDE solution, and consistently distinguished ideal closed-cavity benchmark frequencies ($f_{11}, f_{21}$) from open-chassis resonances.

### 8. Removal of Unnecessary Infrastructure Identifiers (Section 6.1, Figures~\ref{fig:setup_photo} & \ref{fig:sys_arch}, `Validation_Summary.md`)
- Removed all public/internal IP addresses, service ports, and unnecessary machine-specific hostnames and agent tags from the report prose, figure captions, TikZ architecture diagram, and summary documents while preserving the complete four-machine architectural and data-flow specification.
