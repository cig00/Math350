# Scientific Verification and Physical Validation Summary

This document summarizes the mathematical verification, numerical convergence, and physical experimental validation outcomes archived in `FINALFINAL/`, explicitly distinguishing between verified solver behavior, experimentally demonstrated findings, plausible physical interpretations, and hypotheses requiring further testing.

---

## 1. Problem 1 — Stationary Diffusion–Convection (FreeFEM++)
- **Mathematical Proofs (Part I a–d):** Established bilinearity, symmetry iff $c = 0$, direct coercivity for $c \in (-1, 2)$, and global well-posedness for all $c \in \mathbb{R}$ via integrating-factor symmetrization $w = e^{-cx/2} u$.
- **Numerical Verification (Part II a):** On the smooth manufactured test $u = e^{-xy}$, observed convergence rates reach $p_{L^2} = 1.999$ and $p_{H^1} = 0.998$ across five uniform meshes (while explicitly noting that the non-convex $225^\circ$ re-entrant corners limit theoretical Aubin–Nitsche $L^2$ regularity for general data).
- **Adaptive Refinement (Part II b):** Across convection sweep $c \in \{0, 0.125, 0.25, 0.5, 1, 2\}$, Hessian-based `adaptmesh` achieves observed $p_{L^2} \in [2.01, 2.17]$ despite corner singularities and outflow boundary layers.

---

## 2. Problem 2 — Numerical Verification (MATLAB R2026b $\mathbb{P}_1$/Newmark-$\beta$)
- **Independent MMS Verification (`verify_mms.m`):** Provides strong numerical evidence of correct discrete operator implementation, with observed spatial rates $p_{L^2} = 1.92 \to 1.95 \to 1.98$, $p_{H^1} = 0.98 \to 0.99 \to 1.00$, and temporal rate $p_\tau = 1.94 \to 1.99 \to 2.00 \to 2.00$.
- **Baseline 3-Grid Nested Richardson Convergence (`run_problem2_solution.m`, $N = 4{,}488 \to 17{,}675 \to 70{,}149$):**
  - **100 MHz (sub-cutoff):** observed $p_{\mathrm{Rich}} = 1.82$ (continuous $L^2$), coarse-to-fine discrepancy $1.61\%$, medium-to-fine discrepancy $0.356\%$.
  - **1 GHz (near ideal closed-cavity benchmark $f_{21} \approx 1003.5\text{ MHz}$):** coarse-to-fine discrepancy $40.11\%$, medium-to-fine discrepancy $2.32\%$, apparent $p_{\mathrm{Rich}} = 4.03$ — diagnosed as pre-asymptotic coarse-grid dispersion rather than fourth-order convergence; Level 3 serves as a fine-grid reference, not the exact PDE solution.
- **Frequency-Matched Level-3 FEM & Level-2 Sensitivity (`run_experimental_freq_fem.m`):**
  - Computed normalized exterior attenuation for both $|E_z(r)|$ and $|\partial_t B_y(r)|$ at $66, 120, 750,$ and $880\text{ MHz}$.
  - Level-2 ($h_{\mathrm{near}} = 6\text{ mm}$, $\tau = T_{\mathrm{per}}/32$) source-position sweep ($x_{\mathrm{CPU}} \in \{0.10, 0.15, 0.25\}\text{ m}$): unchanged at $-17.42\text{ dB}$ at $66\text{ MHz}$; total span $0.21\text{ dB}$ ($-14.05$ to $-14.26\text{ dB}$) at $750\text{ MHz}$.
  - Level-2 outer absorbing box enlargement ($[-0.60, 0.80]\times[-0.60, 0.60]\text{ m}^2 \to [-1.00, 1.20]\times[-1.00, 1.00]\text{ m}^2$, $h_{\mathrm{far},0} = 45\text{ mm}$): shifts $|E_z(30\text{ cm})|$ by $-2.05\text{ dB}$ ($-17.42 \to -19.47\text{ dB}$) at $66\text{ MHz}$ and $+0.26\text{ dB}$ ($-14.11 \to -13.85\text{ dB}$) at $750\text{ MHz}$, assessing sensitivity to outer boundary placement.

---

## 3. Physical Experimental Validation (Real Hardware, 106 Captures)
- **Physical Target:** Steel-chassis desktop tower (Intel Pentium Dual-Core E5300 @ $2.60\text{ GHz}$, 2 cores, $2009.8\text{ MB}$ RAM, Windows 7 Ultimate SP1 Build 7601), controlled locally by native Win32 `EMLabAgent.exe`.
- **RF Receiver:** Genuine RTL-SDR Blog V3 (R860 tuner, 8-bit IQ, $2.4\text{ MS/s}$, fixed manual gain $36.4\text{ dB}$, digital AGC OFF) feeding a vertically oriented telescopic dipole facing the rear hexagonal honeycomb exhaust grille (`setup.jpeg`).
- **Canonical Lock-In SNR Definition:** $\mathrm{SNR}_{0.5} := \Delta P_{0.5} / \operatorname{median}_{f \in \mathcal{F}_{\mathrm{bg}}} \Delta P(f)$ on the linear clean-subband power envelope, with exact decibel power-ratio conversion $10\log_{10}(\mathrm{SNR}_{0.5})$.
- **Calibration & Controls:**
  - Three-way wideband sweep ($50$--$1100\text{ MHz}$, $28.0\text{ dB}$ gain) + battery-powered `PC-OFF` control ($36.4\text{ dB}$) confirmed FM broadcast dominance at $100\text{ MHz}$ and $+3.0$ to $+3.7\text{ dB}$ computer floor elevation at $66, 750, 880\text{ MHz}$.
  - 13-band $0.5\text{ Hz}$ canonical lock-in screening selected clean, zero-clipping validation bands at **$66\text{ MHz}$** ($\mathrm{SNR}_{0.5} = 15.3$ [$11.85\text{ dB}$]), **$750\text{ MHz}$** ($\mathrm{SNR}_{0.5} = 15.1$ [$11.79\text{ dB}$]), and **$880\text{ MHz}$** ($\mathrm{SNR}_{0.5} = 7.5$ [$8.77\text{ dB}$]).
  - Sixty-second captures at $r = 1\text{ cm}$ achieved $\mathrm{SNR}_{0.5} = 85.4$ ($19.31\text{ dB}$) at $66\text{ MHz}$ and $\mathrm{SNR}_{0.5} = 55.3$ ($17.43\text{ dB}$) at $750\text{ MHz}$ with sharp $0.5, 1.5, 2.5\text{ Hz}$ odd square-wave harmonics.
  - Across all 78 spatial repetitions, relative sample SDs span **$1.79\%$ to $8.32\%$** ($0.000\%$ 8-bit ADC full-scale clipping; note that absence of ADC clipping does not rule out all front-end nonlinearities). Confidence intervals for normalized ratios $R(r) = \bar{A}(r)/\bar{A}(r_0)$ ($r \neq r_0$) propagate repeatability uncertainty from both $r$ and $r_0$ via first-order log-ratio delta propagation with Welch–Satterthwaite effective degrees of freedom.

### Spatial Attenuation Comparison vs. Level-3 FEM $|E_z|$ (Randomized Sequence: $10 \to 2 \to 30 \to 5 \to 1 \to 20\text{ cm}$)

| Frequency & Subset | MAE (dB) | RMSE (dB) | Bias (dB) | Pearson $r$ | Spearman $\rho$ | Scientific Interpretation |
|---|---:|---:|---:|---:|---:|---|
| $66\text{ MHz}$, $r_0 = 1\text{ cm}$ (all 6 / excl. ref. 5) | $8.55$ / $10.27$ | $10.36$ / $11.35$ | $+8.55$ / $+10.27$ | $+0.521$ / $+0.582$ | $+0.486$ / $+0.500$ | Flat decay deep in reactive near field ($r \ll \lambda/2\pi$); consistent with common-mode cable radiation (plausible, unverified independently) |
| $750\text{ MHz}$, $r_0 = 1\text{ cm}$ (all 6 / excl. ref. 5) | $5.48$ / $6.58$ | $7.82$ / $8.56$ | $+4.83$ / $+5.80$ | $+0.018$ / $-0.156$ | $-0.086$ / $-0.300$ | Reproducible trough near $5\text{ cm}$ and maximum at $30\text{ cm} = 3\lambda/4$; consistent with multipath, standing waves, and/or cable reradiation |
| $880\text{ MHz}$, $r_0 = 1\text{ cm}$ (all 6 / excl. ref. 5) | $4.42$ / $5.30$ | $5.24$ / $5.74$ | $+4.42$ / $+5.30$ | $+0.861$ / $+0.878$ | $+0.886$ / $+0.900$ | Strong above-cutoff correlation; positive offset reflects $1 \to 2\text{ cm}$ signal rise and shallower slope |
| $880\text{ MHz}$, post-exp. diag. $r_0 = 2\text{ cm}$ (all 5 / excl. ref. 4) | $2.02$ / $2.53$ | $2.98$ / $3.33$ | $+2.02$ / $+2.53$ | $+0.878$ / $+0.738$ | $+0.900$ / $+0.800$ | Supplementary post-experiment sensitivity check; assesses impact of $1\text{ cm}$ point without independently proving dipole detuning |

---

## 4. Scope Boundaries & Priority Follow-Up Experiments
- **Relative Proxy Only:** $A_{\mathrm{exp}}(r) = \sqrt{\Delta P_{0.5}(r)}$ is an uncalibrated relative field-amplitude proxy under source-modulation, antenna-response, and receiver-linearity assumptions, not a direct calibrated measurement of $E_z$.
- **No Cryptographic Attack Claim:** Observing $0.5\text{ Hz}$ macroscopic workload modulation does not demonstrate cryptographic key recovery or an AES/RSA side-channel attack.
- **Priority Follow-Up Tests:** (1) VNA ($S_{11}$) dipole-impedance scan versus distance from the chassis wall; (2) ferrite-choke and cable-disconnection controls; (3) calibrated shielded H-field loop probe in an RF semi-anechoic chamber; (4) 3D vector curl-conforming FEM with PML termination.
