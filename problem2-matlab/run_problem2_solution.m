%RUN_PROBLEM2_SOLUTION  Solve Adapted Problem 2 (Math 350 Final Project) in MATLAB.
%
%   Generates:
%     - Three nested conformal meshes (h0 = 0.012 m, h0/2 = 0.006 m, h0/4 = 0.003 m)
%     - Case 1 (100 MHz, below chassis cutoff, T = 202.5 ns) across all 3 levels
%     - Case 2 (1000 MHz = 1 GHz, above chassis cutoff, T = 40.25 ns) across all 3 levels
%     - 4-snapshot field plots at t_j = 0.25 T, 0.50 T, 0.75 T, 1.00 T for both cases
%     - Discrete nodal L2 and continuous L2(Omega) relative errors err_mid(t_j), err_coarse(t_j)
%       and convergence order estimates
%     - Faraday H-field loop-probe attenuation curves and time traces
%
%   All figures are saved to ../figures/ and numerical outputs to ../results_problem2.mat.

clear; clc;
here   = fileparts(mfilename('fullpath'));
figdir = fullfile(here, '..', 'figures');
if ~exist(figdir, 'dir'), mkdir(figdir); end
logfile = fullfile(here, 'solution_log.txt');
if exist(logfile, 'file'), delete(logfile); end
diary(logfile); diary on;
cleanupDiary = onCleanup(@() diary('off'));

c = 3.0e8;                                   % EM wave speed in air [m/s]

fprintf('======================================================================\n');
fprintf('  Math 350 Final Project - Adapted Problem 2 (2D EM Wave Equation)\n');
fprintf('======================================================================\n\n');

% ---- 1. Build three nested conformal meshes (h0, h0/2, h0/4) -----------------------
h0_near = 0.012;  h0_far = 0.040;
meshes  = build_chassis_mesh_hierarchy(h0_near, h0_far);
fems    = cell(1, 3);
for ell = 1:3
    fems{ell} = assemble_wave_fem(meshes{ell}, c);
    fprintf('Mesh Level %d (h_near = %5.3f m): N = %6d nodes, Nt = %6d triangles, N1 = %6d free, |N_K| = %4d, |Edges_A| = %4d\n', ...
        ell, meshes{ell}.h_near, meshes{ell}.N, meshes{ell}.Nt, meshes{ell}.N1, ...
        numel(meshes{ell}.N_K), size(meshes{ell}.Edges_A, 1));
end
plot_mesh_overview(meshes{1}, meshes{3}, figdir);

% ---- 2. Run Case 1 (100 MHz, below cutoff) and Case 2 (1 GHz, above cutoff) --------
cases = [ ...
    struct('id', 1, 'name', 'Case 1 (100 MHz, below cutoff)',  'nu', 100e6,  'ncycles', 20.25, 'tag', '100MHz'), ...
    struct('id', 2, 'name', 'Case 2 (1000 MHz, above cutoff)', 'nu', 1000e6, 'ncycles', 40.25, 'tag', '1000MHz') ...
];

results = cell(1, 2);
for ic = 1:2
    cs = cases(ic);
    fprintf('\n----------------------------------------------------------------------\n');
    fprintf('  %s\n', cs.name);
    fprintf('----------------------------------------------------------------------\n');
    results{ic} = run_three_level_study(cs, meshes, fems, c, figdir);
end

% ---- 3. Combined convergence & Faraday loop-probe comparison plots -----------------
plot_convergence_summary(results, figdir);
plot_probe_comparison(results, figdir);
write_probe_csvs(results, here);

save(fullfile(here, 'results_problem2.mat'), 'results', '-v7');
fprintf('\nAll figures saved to %s\n', figdir);
clear cleanupDiary;

% =========================================================================
function res = run_three_level_study(cs, meshes, fems, c, figdir)
nu    = cs.nu;
Tper  = 1 / nu;
T     = cs.ncycles * Tper;
Tramp = 3 * Tper;
xcpu  = [0.15, 0.00];  Rcpu = 0.03;

data.g_space = @(x,y) cos(pi * sqrt((x - xcpu(1)).^2 + (y - xcpu(2)).^2) / (2*Rcpu)).^2 ...
                      .* (sqrt((x - xcpu(1)).^2 + (y - xcpu(2)).^2) < Rcpu);
data.s_time  = @(t) ramp_sin2(t, Tramp) .* sin(2 * pi * nu * t);

spps = [16, 32, 64];                         % tau = Tper/16, Tper/32, Tper/64
sols = cell(1, 3);

% Virtual loop probes on finest mesh (ell = 3): y = 0, x in [0.46, 0.75] m
xp = linspace(0.46, 0.75, 30)';
np = numel(xp);

for ell = 1:3
    tau    = Tper / spps(ell);
    nsteps = round(T / tau);                 % divisible by 4 since ncycles*16 = 324 or 644
    opts   = struct();
    opts.snap_steps = round([0.25, 0.50, 0.75, 1.00] * nsteps);

    if ell == 3
        [tE, lE] = locate_in_mesh(meshes{3}.Nodes, meshes{3}.Tri, [xp, zeros(np,1)]);
        rowsP = repmat((1:np)', 1, 3);
        Oe = sparse(rowsP, meshes{3}.Tri(tE,:), lE, np, meshes{3}.N);
        Ox = Oe * fems{3}.Dx;
        Oy = Oe * fems{3}.Dy;
        [ti, li] = locate_in_mesh(meshes{3}.Nodes, meshes{3}.Tri, [0.30, 0.00]);
        Oi = sparse(1, meshes{3}.Tri(ti,:), li, 1, meshes{3}.N);
        opts.Obs = [Ox; Oy; Oe; Oi];
    end

    tic;
    sols{ell} = solve_wave_newmark(meshes{ell}, fems{ell}, T, tau, data, opts);
    tw = toc;
    fprintf('  Level %d: h = %5.3f m, tau = %8.5f ns (%4d steps) -> wall time %5.2f s\n', ...
        ell, meshes{ell}.h_near, tau*1e9, nsteps, tw);
end

% ---- Compute err_mid(t_j) and err_coarse(t_j) on finest space S_{h0/4} -------------
U_fine = sols{3}.U_snaps;                    % N3 x 4
U_mid  = meshes{2}.P_to_fine * sols{2}.U_snaps;
U_crs  = meshes{1}.P_to_fine * sols{1}.U_snaps;
snap_t = sols{3}.snap_t;
M_L2   = fems{3}.M_L2;

err_mid_disc = zeros(1, 4);  err_crs_disc = zeros(1, 4);
err_mid_L2   = zeros(1, 4);  err_crs_L2   = zeros(1, 4);
ratio_disc   = zeros(1, 4);  order_disc_rich = zeros(1, 4);  order_disc_log2 = zeros(1, 4);
ratio_L2     = zeros(1, 4);  order_L2_rich   = zeros(1, 4);  order_L2_log2   = zeros(1, 4);

for j = 1:4
    uf = U_fine(:, j);
    dm = uf - U_mid(:, j);
    dc = uf - U_crs(:, j);

    err_mid_disc(j) = norm(dm, 2) / norm(uf, 2);
    err_crs_disc(j) = norm(dc, 2) / norm(uf, 2);
    ratio_disc(j)       = err_crs_disc(j) / err_mid_disc(j);
    order_disc_log2(j)  = log2(ratio_disc(j));
    order_disc_rich(j)  = log2(max(ratio_disc(j) - 1, eps));

    nf_L2 = sqrt(uf' * M_L2 * uf);
    err_mid_L2(j)   = sqrt(dm' * M_L2 * dm) / nf_L2;
    err_crs_L2(j)   = sqrt(dc' * M_L2 * dc) / nf_L2;
    ratio_L2(j)         = err_crs_L2(j) / err_mid_L2(j);
    order_L2_log2(j)    = log2(ratio_L2(j));
    order_L2_rich(j)    = log2(max(ratio_L2(j) - 1, eps));
end

fprintf('\n  Discrete nodal L2 relative errors ||err||_2 / ||U_fine||_2:\n');
fprintf('  %10s %14s %14s %9s %11s %13s\n', 't_j [ns]', 'err_coarse', 'err_mid', 'ratio R', 'log2(R)', 'p=log2(R-1)');
for j = 1:4
    fprintf('  %10.3f %14.4e %14.4e %9.3f %11.2f %13.2f\n', ...
        snap_t(j)*1e9, err_crs_disc(j), err_mid_disc(j), ratio_disc(j), order_disc_log2(j), order_disc_rich(j));
end

fprintf('\n  Continuous FEM L2(Omega) relative errors ||err||_{L2} / ||U_fine||_{L2}:\n');
fprintf('  %10s %14s %14s %9s %11s %13s\n', 't_j [ns]', 'err_coarse', 'err_mid', 'ratio R', 'log2(R)', 'p=log2(R-1)');
for j = 1:4
    fprintf('  %10.3f %14.4e %14.4e %9.3f %11.2f %13.2f\n', ...
        snap_t(j)*1e9, err_crs_L2(j), err_mid_L2(j), ratio_L2(j), order_L2_log2(j), order_L2_rich(j));
end

% ---- Faraday post-processing on finest mesh ----------------------------------------
Y3    = sols{3}.Y;
dEdx  = Y3(1:np, :);
dEdy  = Y3(np+1:2*np, :);
Ezp   = Y3(2*np+1:3*np, :);
Ezin  = Y3(end, :);
emf   = sqrt((-dEdy).^2 + dEdx.^2);          % |dB/dt| = sqrt((dBx/dt)^2 + (dBy/dt)^2)

spp_f = spps(3);
nsteps_f = numel(sols{3}.t) - 1;
nwin  = 5 * spp_f;
win   = (nsteps_f - nwin + 2) : (nsteps_f + 1);

emf_peak   = max(emf(:, win), [], 2);
emf_rms    = sqrt(mean(emf(:, win).^2, 2));
ez_peak    = max(abs(Ezp(:, win)), [], 2);
ez_inside  = max(abs(Ezin(win)));
leak_ratio = ez_peak(1) / ez_inside;
r_probe    = xp - meshes{3}.chx(2);
emf_norm   = emf_peak / emf_peak(1);
pf         = polyfit(log(r_probe), log(emf_norm), 1);

fprintf('\n  Faraday Loop-Probe Summary (finest mesh h = 3 mm, tau = T_per/64):\n');
fprintf('    |Ez| vent / |Ez| inside = %.4f (%.1f%%)\n', leak_ratio, 100*leak_ratio);
fprintf('    Normalized EMF: r=0.02m -> %.3f, r=0.05m -> %.3f, r=0.10m -> %.3f, r=0.30m -> %.3f\n', ...
    interp1(r_probe, emf_norm, 0.02), interp1(r_probe, emf_norm, 0.05), ...
    interp1(r_probe, emf_norm, 0.10), emf_norm(end));
fprintf('    Effective power-law fit over r in [0.01, 0.30] m: |E(r)| ~ r^(%.2f)\n', pf(1));

% ---- Plot 4 snapshots of U_{h0/4, tau0/4} at t_j = 0.25T, 0.50T, 0.75T, 1.00T -----
plot_four_snapshots(meshes{3}, U_fine, snap_t, cs, xp, figdir);

res = struct('cs', cs, 'snap_t', snap_t, ...
    'err_mid_disc', err_mid_disc, 'err_crs_disc', err_crs_disc, ...
    'ratio_disc', ratio_disc, 'order_disc_log2', order_disc_log2, 'order_disc_rich', order_disc_rich, ...
    'err_mid_L2', err_mid_L2, 'err_crs_L2', err_crs_L2, ...
    'ratio_L2', ratio_L2, 'order_L2_log2', order_L2_log2, 'order_L2_rich', order_L2_rich, ...
    'r', r_probe, 'emf_peak', emf_peak, 'emf_rms', emf_rms, 'emf_norm', emf_norm, ...
    'ez_peak', ez_peak, 'leak_ratio', leak_ratio, 'slope', pf(1), ...
    't_fine', sols{3}.t, 'emf_trace_near', emf(1,:), 'emf_trace_far', emf(end,:));
end

% =========================================================================
function v = ramp_sin2(t, Tr)
v = ones(size(t));
k = t < Tr;
v(k) = sin(pi * t(k) / (2 * Tr)).^2;
end

% =========================================================================
function [tid, lam] = locate_in_mesh(Nodes, Tri, pts)
P = Nodes(Tri(:,1),:);  a = Nodes(Tri(:,2),:) - P;  b = Nodes(Tri(:,3),:) - P;
detM = a(:,1).*b(:,2) - b(:,1).*a(:,2);
np = size(pts, 1);  tid = zeros(np, 1);  lam = zeros(np, 3);
for k = 1:np
    d  = pts(k,:) - P;
    xh = ( b(:,2).*d(:,1) - b(:,1).*d(:,2)) ./ detM;
    yh = (-a(:,2).*d(:,1) + a(:,1).*d(:,2)) ./ detM;
    L  = [1 - xh - yh, xh, yh];
    in = find(all(L >= -1e-10, 2), 1);
    if isempty(in), error('locate_in_mesh: point %d outside mesh.', k); end
    tid(k) = in;  lam(k,:) = L(in,:);
end
end

% =========================================================================
function plot_mesh_overview(m_coarse, m_fine, figdir)
fig = figure('visible', 'off', 'position', [0 0 1150 450]);
subplot(1, 2, 1);
triplot(m_coarse.Tri, m_coarse.Nodes(:,1), m_coarse.Nodes(:,2), 'Color', [0.65 0.72 0.82]);
hold on; draw_chassis_walls(m_coarse, 2.0);
plot(0.15, 0, 'ro', 'MarkerFaceColor', 'r', 'MarkerSize', 6);
xp = linspace(0.46, 0.75, 30);
plot(xp, zeros(size(xp)), 'k.', 'MarkerSize', 7);
axis equal tight;
xlabel('x [m]'); ylabel('y [m]');
title(sprintf('Coarse Mesh Level 1 (h_0 = 12 mm, N = %d)', m_coarse.N));

subplot(1, 2, 2);
triplot(m_fine.Tri, m_fine.Nodes(:,1), m_fine.Nodes(:,2), 'Color', [0.70 0.76 0.85]);
hold on; draw_chassis_walls(m_fine, 2.2);
plot(0.15, 0, 'ro', 'MarkerFaceColor', 'r', 'MarkerSize', 6);
plot(xp, zeros(size(xp)), 'k.', 'MarkerSize', 8);
axis equal; xlim([0.35, 0.58]); ylim([-0.12, 0.12]);
xlabel('x [m]'); ylabel('y [m]');
title(sprintf('Finest Mesh Zoom Near Vent (h_0/4 = 3 mm, N = %d)', m_fine.N));
print(fig, fullfile(figdir, 'chassis_mesh_overview.png'), '-dpng', '-r130');
close(fig);
end

% =========================================================================
function plot_four_snapshots(mesh, U_snaps, snap_t, cs, xp, figdir)
fig = figure('visible', 'off', 'position', [0 0 1200 860]);
X = mesh.Nodes(:,1);  Y = mesh.Nodes(:,2);  N = mesh.N;
umax = max(abs(U_snaps(:)));
fracs = [0.25, 0.50, 0.75, 1.00];
for j = 1:4
    subplot(2, 2, j);
    trisurf(mesh.Tri, X, Y, -ones(N,1), U_snaps(:,j), 'EdgeColor', 'none', 'FaceColor', 'interp');
    view(2); axis equal tight; colorbar;
    apply_clim([-umax, umax]);
    hold on; draw_chassis_walls(mesh, 1.8);
    plot(xp, zeros(size(xp)), 'k.', 'MarkerSize', 5);
    xlabel('x [m]'); ylabel('y [m]');
    title(sprintf('U_{\\{h_0/4,\\tau_0/4\\}} at t_%d = %.2f T = %.2f ns', j, fracs(j), snap_t(j)*1e9));
end
fname = sprintf('case%d_snapshots_%s.png', cs.id, cs.tag);
print(fig, fullfile(figdir, fname), '-dpng', '-r125');
close(fig);
end

% =========================================================================
function plot_convergence_summary(results, figdir)
fig = figure('visible', 'off', 'position', [0 0 1120 430]);
fracs = [0.25, 0.50, 0.75, 1.00];
for ic = 1:2
    r = results{ic};
    subplot(1, 2, ic);
    semilogy(fracs, r.err_crs_L2, 'bo-', 'LineWidth', 1.5, 'MarkerSize', 7); hold on;
    semilogy(fracs, r.err_mid_L2, 'rs-', 'LineWidth', 1.5, 'MarkerSize', 7);
    semilogy(fracs, r.err_crs_disc, 'b^--', 'LineWidth', 1.2, 'MarkerSize', 6);
    semilogy(fracs, r.err_mid_disc, 'rv--', 'LineWidth', 1.2, 'MarkerSize', 6);
    grid on; xlim([0.20, 1.05]); xticks(fracs);
    xticklabels({'0.25 T', '0.50 T', '0.75 T', '1.00 T'});
    xlabel('Snapshot time t_j'); ylabel('Relative error');
    legend('err_{coarse} (L^2(\Omega))', 'err_{mid} (L^2(\Omega))', ...
           'err_{coarse} (discrete l^2)', 'err_{mid} (discrete l^2)', 'Location', 'best');
    title(sprintf('%s (mean p_{L2} = %.2f)', r.cs.name, mean(r.order_L2_rich)));
end
print(fig, fullfile(figdir, 'convergence_comparison.png'), '-dpng', '-r130');
close(fig);
end

% =========================================================================
function plot_probe_comparison(results, figdir)
r1 = results{1};  r2 = results{2};
fig = figure('visible', 'off', 'position', [0 0 1150 430]);
subplot(1, 2, 1);
loglog(r1.r, r1.emf_norm, 'bo-', 'LineWidth', 1.4, 'MarkerSize', 5); hold on;
loglog(r2.r, r2.emf_norm, 'rs-', 'LineWidth', 1.4, 'MarkerSize', 5);
loglog(r1.r, (r1.r / r1.r(1)).^(-0.5), 'k-.', 'LineWidth', 1.0);
loglog(r1.r, (r1.r / r1.r(1)).^(-1.5), 'k--', 'LineWidth', 1.0);
grid on;
xlabel('Distance r from chassis vent [m]');
ylabel('Normalized loop EMF  |E(r)| / |E(r_0)|');
legend(sprintf('Case 1: 100 MHz (fit r^{%.2f})', r1.slope), ...
       sprintf('Case 2: 1 GHz (fit r^{%.2f})', r2.slope), ...
       'r^{-0.5} (2D far-field)', 'r^{-1.5} reference', 'Location', 'southwest');
title('Exterior H-Field Loop-Probe Attenuation');

subplot(1, 2, 2);
plot(r1.t_fine*1e9, r1.emf_trace_near / max(r1.emf_trace_near), 'b-', 'LineWidth', 1.0); hold on;
plot(r2.t_fine*1e9, r2.emf_trace_near / max(r2.emf_trace_near), 'r-', 'LineWidth', 1.0);
grid on; ylim([0, 1.28]);
xlabel('Time t [ns]');
ylabel('Normalized |dB/dt| at r_0 = 0.01 m');
legend('Case 1: 100 MHz (20.25 cycles)', 'Case 2: 1 GHz (40.25 cycles)', 'Location', 'northeast');
title('Near-Vent Probe Time Envelopes');
print(fig, fullfile(figdir, 'loop_probe_comparison.png'), '-dpng', '-r130');
close(fig);
end

% =========================================================================
function write_probe_csvs(results, outdir)
for ic = 1:2
    r = results{ic};
    T_out = [r.r, r.emf_peak, r.emf_norm, r.emf_rms, r.ez_peak];
    fp = fullfile(outdir, sprintf('probe_attenuation_%s.csv', r.cs.tag));
    fid = fopen(fp, 'w');
    fprintf(fid, 'r_m,emf_peak,emf_norm,emf_rms,ez_peak\n');
    fprintf(fid, '%.4f,%.6e,%.6e,%.6e,%.6e\n', T_out');
    fclose(fid);
end
end

% =========================================================================
function draw_chassis_walls(m, lw)
chx = m.chx;  chy = m.chy;  vent = m.vent;
segs = {[chx(1) chx(2)], [chy(2) chy(2)]; ...
        [chx(1) chx(2)], [chy(1) chy(1)]; ...
        [chx(1) chx(1)], chy; ...
        [chx(2) chx(2)], [chy(2) vent(2)]; ...
        [chx(2) chx(2)], [vent(1) chy(1)]};
for k = 1:size(segs, 1)
    plot(segs{k,1}, segs{k,2}, 'k-', 'LineWidth', lw);
end
end

% =========================================================================
function apply_clim(lims)
if exist('clim', 'file') || exist('clim', 'builtin')
    clim(lims);
else
    caxis(lims);
end
end
