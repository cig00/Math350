%GENERATE_VALIDATION_FIGURES  Generate all publication-quality MATLAB figures
%   overlaying physical RTL-SDR measurements with Level-3 FEM predictions.
%
%   Reads:
%     ../Experiment/Processed_Data/experiment_processed.mat
%     results_experimental_freqs.mat
%   Writes publication PNGs (220 dpi) into ../Figures/exp/

clear; clc;
here   = fileparts(mfilename('fullpath'));
proc   = load(fullfile(here, '..', 'experiment', 'data', 'processed', 'experiment_processed.mat'));
femdat = load(fullfile(here, 'results_experimental_freqs.mat'));
figdir = fullfile(here, '..', 'report', 'Figures', 'exp');
if ~exist(figdir, 'dir'), mkdir(figdir); end

set(0, 'DefaultAxesFontSize', 10, 'DefaultAxesFontName', 'Helvetica');
c_blue = [0.11, 0.31, 0.65];
c_teal = [0.06, 0.46, 0.43];
c_red  = [0.78, 0.16, 0.16];
c_amb  = [0.80, 0.42, 0.05];
c_gray = [0.40, 0.45, 0.50];

% ---- Fig 1: Wideband PC-OFF vs Idle vs Active Scan & 4-Kernel Comparison
fig = figure('visible', 'off', 'position', [0 0 1150 440]);
subplot(1, 2, 1);
hold on;
if isfield(proc, 'scan_off_floor_dbfs')
    plot(proc.scan_center_mhz, proc.scan_off_floor_dbfs, 'd:', 'Color', [0.2 0.2 0.2], 'LineWidth', 1.3, 'MarkerSize', 4, 'DisplayName', 'Target PC Powered OFF');
end
plot(proc.scan_center_mhz, proc.scan_idle_floor_dbfs, 'o-', 'Color', c_gray, 'LineWidth', 1.3, 'MarkerSize', 4, 'DisplayName', 'PC Idle Floor');
plot(proc.scan_center_mhz, proc.scan_active_floor_dbfs, 's--', 'Color', c_blue, 'LineWidth', 1.3, 'MarkerSize', 4, 'DisplayName', 'PC Active (100% Mixed)');
xregion(88, 108, 'FaceColor', [0.95 0.85 0.85], 'EdgeColor', 'none', 'DisplayName', 'FM Broadcast Band (88-108 MHz)');
xline(66,  ':', 'Color', c_teal, 'LineWidth', 1.4, 'DisplayName', 'Selected: 66, 750, 880 MHz');
xline(750, ':', 'Color', c_teal, 'LineWidth', 1.4, 'HandleVisibility', 'off');
xline(880, ':', 'Color', c_teal, 'LineWidth', 1.4, 'HandleVisibility', 'off');
grid on; xlabel('Center Frequency [MHz]'); ylabel('Median Band Floor [dBFS]');
title('Preliminary Wideband Spectrum (50-1100 MHz, Gain 28.0 dB, AGC OFF)');
legend('Location', 'southwest', 'FontSize', 7.5);

subplot(1, 2, 2);
knames = categorical({'mixed', 'int\_alu', 'fp\_math', 'mem\_stream'});
knames = reordercats(knames, {'mixed', 'int\_alu', 'mem\_stream', 'fp\_math'});
b = bar(knames, [proc.kernel_66_amp_db(:), proc.kernel_750_amp_db(:)]);
b(1).FaceColor = c_blue; b(2).FaceColor = c_red;
grid on; ylabel('0.5 Hz Lock-In Amplitude [dB]');
title('Workload-Kernel Emission Signature (Fixed Position, Gain 36.4 dB)');
legend({'66 MHz (VHF Sub-Cutoff)', '750 MHz (UHF Cutoff)'}, 'Location', 'northeast', 'FontSize', 8);
print(fig, fullfile(figdir, 'exp_01_wideband_and_kernels.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 2: Time-Domain Envelope (60s High-Res Reference at 66 & 750 MHz)
fig = figure('visible', 'off', 'position', [0 0 1150 520]);
tag66 = 'long60s_1cm_66';
if ~isfield(proc, [tag66 '_t_rel']), tag66 = 'long60s_10cm_66'; end
tag750 = strrep(tag66, '_66', '_750');
r_lbl = '1 cm'; if contains(tag66, '10cm'), r_lbl = '10 cm'; end

subplot(2, 1, 1);
t66 = proc.([tag66 '_t_rel']); y66 = proc.([tag66 '_ts_db']);
plot(t66, y66, '-', 'Color', c_blue, 'LineWidth', 1.0);
hold on; xline(3.0, 'k--', 'Workload Start'); xline(63.0, 'k--', 'Workload End');
grid on; xlim([0, max(t66)]);
xlabel('Local Hardware Acquisition Time t_{rel} [s]'); ylabel('Clean-Band Power [dBFS]');
title(sprintf('66 MHz Time-Domain RF Envelope at r = %s (0.5 Hz CPU Square Wave: 1 s BUSY / 1 s IDLE)', r_lbl));

subplot(2, 1, 2);
t750 = proc.([tag750 '_t_rel']); y750 = proc.([tag750 '_ts_db']);
plot(t750, y750, '-', 'Color', c_red, 'LineWidth', 1.0);
hold on; xline(3.0, 'k--', 'Workload Start'); xline(63.0, 'k--', 'Workload End');
grid on; xlim([0, max(t750)]);
xlabel('Local Hardware Acquisition Time t_{rel} [s]'); ylabel('Clean-Band Power [dBFS]');
title(sprintf('750 MHz Time-Domain RF Envelope at r = %s (0.5 Hz CPU Square Wave: 1 s BUSY / 1 s IDLE)', r_lbl));
print(fig, fullfile(figdir, 'exp_02_timedomain_envelopes.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 3: Frequency-Domain Evidence of 0.5 Hz Workload Modulation -----
fig = figure('visible', 'off', 'position', [0 0 1150 430]);
subplot(1, 2, 1);
f66 = proc.([tag66 '_f_mod']); s66 = proc.([tag66 '_spec_lin']);
semilogy(f66, s66, '-', 'Color', c_blue, 'LineWidth', 1.4);
hold on; xline(0.5, 'r--', '0.5 Hz Fund.'); xline(1.5, 'k:', '1.5 Hz (3rd Harm.)'); xline(2.5, 'k:', '2.5 Hz');
grid on; xlim([0.1, 3.2]); xlabel('Modulation Frequency f_{mod} [Hz]'); ylabel('Harmonic Power Amplitude (arb. lin.)');
title(sprintf('66 MHz Lock-In Spectrum (r = %s, 60 s Acquisition)', r_lbl));

subplot(1, 2, 2);
f750 = proc.([tag750 '_f_mod']); s750 = proc.([tag750 '_spec_lin']);
semilogy(f750, s750, '-', 'Color', c_red, 'LineWidth', 1.4);
hold on; xline(0.5, 'r--', '0.5 Hz Fund.'); xline(1.5, 'k:', '1.5 Hz (3rd Harm.)'); xline(2.5, 'k:', '2.5 Hz');
grid on; xlim([0.1, 3.2]); xlabel('Modulation Frequency f_{mod} [Hz]'); ylabel('Harmonic Power Amplitude (arb. lin.)');
title(sprintf('750 MHz Lock-In Spectrum (r = %s, 60 s Acquisition)', r_lbl));
print(fig, fullfile(figdir, 'exp_03_modulation_spectrum_05hz.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 4: Experimental vs MATLAB Spatial Attenuation (Linear Axes) ----
fig = figure('visible', 'off', 'position', [0 0 1200 410]);
freqs = [66, 750, 880];
cols  = {c_blue, c_red, c_teal};
titles = {'66 MHz (VHF Sub-Cutoff, \lambda = 4.55 m)', '750 MHz (UHF Cutoff, \lambda = 0.40 m)', '880 MHz (Above f_{11} = 820.7 MHz, \lambda = 0.34 m)'};
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    subplot(1, 3, i);
    plot(proc.([pfx '_fem_r_cm']), proc.([pfx '_fem_ez_norm']), '-', 'Color', cols{i}, 'LineWidth', 1.8, 'DisplayName', 'FEM |E_z| (Dipole)');
    hold on;
    plot(proc.([pfx '_fem_r_cm']), proc.([pfx '_fem_emf_norm']), '--', 'Color', c_gray, 'LineWidth', 1.3, 'DisplayName', 'FEM |\partial_t B_y| (Loop)');
    errorbar(proc.([pfx '_r_cm']), proc.([pfx '_exp_norm']), proc.([pfx '_exp_ci95_lo']), proc.([pfx '_exp_ci95_hi']), 'ko', ...
        'MarkerFaceColor', cols{i}, 'MarkerSize', 6, 'LineWidth', 1.3, 'DisplayName', 'RTL-SDR (Mean \pm 95% Ratio CI)');
    grid on; xlim([0, 32]); ylim([0, max(1.35, max(proc.([pfx '_exp_norm']) + proc.([pfx '_exp_ci95_hi']))*1.32)]);
    xlabel('Distance r [cm]'); ylabel('Normalized Amplitude A(r)/A(r_0)');
    title(titles{i}, 'FontSize', 9.5);
    legend('Location', 'northeast', 'FontSize', 7.5);
end
print(fig, fullfile(figdir, 'exp_04_attenuation_linear.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 5: Experimental vs MATLAB Spatial Attenuation (Decibels + 95% CI)
fig = figure('visible', 'off', 'position', [0 0 1200 410]);
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    subplot(1, 3, i);
    plot(proc.([pfx '_fem_r_cm']), 20*log10(proc.([pfx '_fem_ez_norm'])), '-', 'Color', cols{i}, 'LineWidth', 1.8, 'DisplayName', 'FEM |E_z| [dB]');
    hold on;
    plot(proc.([pfx '_fem_r_cm']), 20*log10(proc.([pfx '_fem_emf_norm'])), '--', 'Color', c_gray, 'LineWidth', 1.3, 'DisplayName', 'FEM Loop [dB]');
    errorbar(proc.([pfx '_r_cm']), proc.([pfx '_exp_db']), proc.([pfx '_exp_db_lo']), proc.([pfx '_exp_db_hi']), 'ko', ...
        'MarkerFaceColor', cols{i}, 'MarkerSize', 6, 'LineWidth', 1.3, 'DisplayName', 'RTL-SDR \pm 95% Ratio CI');
    grid on; xlim([0, 32]);
    xlabel('Distance r [cm]'); ylabel('Relative Attenuation [dB]');
    title(titles{i}, 'FontSize', 9.5);
    legend('Location', 'southwest', 'FontSize', 7.5);
end
print(fig, fullfile(figdir, 'exp_05_attenuation_db_ci.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 6: Residuals (Measured - FEM |Ez|) & Relative Discrepancy ------
fig = figure('visible', 'off', 'position', [0 0 1150 430]);
subplot(1, 2, 1);
hold on; yline(0, 'k--', 'LineWidth', 1.0, 'HandleVisibility', 'off');
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    res_db = proc.([pfx '_exp_db']) - proc.([pfx '_fem_ez_db_at_r']);
    plot(proc.([pfx '_r_cm']), res_db, 'o-', 'Color', cols{i}, 'MarkerFaceColor', cols{i}, 'LineWidth', 1.6, 'DisplayName', sprintf('%d MHz', fc));
end
grid on; xlim([0, 32]); xlabel('Distance r [cm]'); ylabel('Residual (Measured - FEM |E_z|) [dB]');
title('Measurement-Minus-Simulation Residuals vs. Distance');
legend('Location', 'northwest', 'FontSize', 8.5);

subplot(1, 2, 2);
hold on; yline(0, 'k--', 'LineWidth', 1.0, 'HandleVisibility', 'off');
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    rel_pct = 100 * (proc.([pfx '_exp_norm']) - proc.([pfx '_fem_ez_at_r'])) ./ proc.([pfx '_fem_ez_at_r']);
    plot(proc.([pfx '_r_cm']), rel_pct, 's-', 'Color', cols{i}, 'MarkerFaceColor', cols{i}, 'LineWidth', 1.6, 'DisplayName', sprintf('%d MHz', fc));
end
grid on; xlim([0, 32]); xlabel('Distance r [cm]'); ylabel('Relative Discrepancy (A_{exp} - A_{FEM}) / A_{FEM} [%]');
title('Normalized Amplitude Relative Discrepancy vs. Distance');
legend('Location', 'northwest', 'FontSize', 8.5);
print(fig, fullfile(figdir, 'exp_06_residuals_and_reldiff.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 7: Multi-Frequency Comparison & Log-Log Power-Law Fit ----------
fig = figure('visible', 'off', 'position', [0 0 1150 440]);
subplot(1, 2, 1);
hold on;
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    errorbar(proc.([pfx '_r_cm']), proc.([pfx '_exp_db']), proc.([pfx '_exp_db_lo']), proc.([pfx '_exp_db_hi']), 'o-', ...
        'Color', cols{i}, 'MarkerFaceColor', cols{i}, 'LineWidth', 1.6, 'DisplayName', sprintf('Exp %d MHz', fc));
    plot(proc.([pfx '_fem_r_cm']), 20*log10(proc.([pfx '_fem_ez_norm'])), '--', 'Color', cols{i}, 'LineWidth', 1.2, 'DisplayName', sprintf('FEM |E_z| %d MHz', fc));
end
grid on; xlim([0, 32]); xlabel('Distance r [cm]'); ylabel('Normalized Attenuation [dB]');
title('Multi-Frequency Spatial Attenuation (66 vs. 750 vs. 880 MHz)');
legend('Location', 'southwest', 'NumColumns', 2, 'FontSize', 7.5);

subplot(1, 2, 2);
hold on;
r_fit = linspace(1, 30, 100);
for i = 1:3
    fc = freqs(i); pfx = sprintf('f%d', fc);
    rr = proc.([pfx '_r_cm']); yy = proc.([pfx '_exp_norm']);
    loglog(rr, yy, 'o', 'Color', cols{i}, 'MarkerFaceColor', cols{i}, 'MarkerSize', 6, 'DisplayName', sprintf('Exp %d MHz', fc));
    pf = polyfit(log(rr), log(yy), 1);
    loglog(r_fit, exp(polyval(pf, log(r_fit))), '-', 'Color', cols{i}, 'LineWidth', 1.4, 'DisplayName', sprintf('Fit %d MHz (r^{%.2f})', fc, pf(1)));
end
loglog(r_fit, (r_fit/1).^(-0.5), 'k--', 'LineWidth', 1.2, 'DisplayName', '2D Cylindrical r^{-0.5}');
loglog(r_fit, (r_fit/1).^(-1.0), 'k:',  'LineWidth', 1.3, 'DisplayName', '3D Spherical r^{-1.0}');
set(gca, 'XScale', 'log', 'YScale', 'log');
grid on; xlim([0.9, 35]); xlabel('Distance r [cm]'); ylabel('Normalized Amplitude A(r)/A(r_0)');
title('Log-Log Scaling and Empirical Power-Law Fits');
legend('Location', 'southwest', 'FontSize', 7.5);
print(fig, fullfile(figdir, 'exp_07_multifreq_and_loglog.png'), '-dpng', '-r200');
close(fig);

% ---- Fig 8: FEM Sensitivity Study (Source Position & Absorbing Box) -----
fig = figure('visible', 'off', 'position', [0 0 1100 420]);
subplot(1, 2, 1);
hold on;
cols_s = {[0.2 0.5 0.8], [0.05 0.2 0.5], [0.8 0.3 0.1]};
for k = 1:3
    s = femdat.sens.src_pos{k};
    plot(s.r*100, 20*log10(s.ez_norm), '-', 'Color', cols_s{k}, 'LineWidth', 1.6, 'DisplayName', sprintf('66 MHz, x_{CPU}=%.2f m', s.xcpu(1)));
end
for k = 4:6
    s = femdat.sens.src_pos{k};
    plot(s.r*100, 20*log10(s.ez_norm), '--', 'Color', cols_s{k-3}, 'LineWidth', 1.6, 'DisplayName', sprintf('750 MHz, x_{CPU}=%.2f m', s.xcpu(1)));
end
grid on; xlabel('Distance r [cm]'); ylabel('Normalized |E_z| [dB]');
title('Sensitivity to Internal Source Position x_{CPU}');
legend('Location', 'southwest', 'FontSize', 8);

subplot(1, 2, 2);
hold on;
s66_b = femdat.sens.src_pos{2}; s66_L = femdat.sens.big_box{1};
s750_b = femdat.sens.src_pos{5}; s750_L = femdat.sens.big_box{2};
plot(s66_b.r*100, 20*log10(s66_b.ez_norm), '-', 'Color', c_blue, 'LineWidth', 1.6, 'DisplayName', '66 MHz Baseline Box');
plot(s66_L.r*100, 20*log10(s66_L.ez_norm), '--', 'Color', c_blue, 'LineWidth', 1.6, 'DisplayName', '66 MHz Enlarged Box');
plot(s750_b.r*100, 20*log10(s750_b.ez_norm), '-', 'Color', c_red, 'LineWidth', 1.6, 'DisplayName', '750 MHz Baseline Box');
plot(s750_L.r*100, 20*log10(s750_L.ez_norm), '--', 'Color', c_red, 'LineWidth', 1.6, 'DisplayName', '750 MHz Enlarged Box');
grid on; xlabel('Distance r [cm]'); ylabel('Normalized |E_z| [dB]');
title('Sensitivity to Outer Sommerfeld Absorbing Box Size');
legend('Location', 'southwest', 'FontSize', 8);
print(fig, fullfile(figdir, 'exp_08_fem_sensitivity.png'), '-dpng', '-r200');
close(fig);

fprintf('Generated all 8 experimental/comparison publication figures in %s\n', figdir);
