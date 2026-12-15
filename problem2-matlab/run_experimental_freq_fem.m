%RUN_EXPERIMENTAL_FREQ_FEM  Run the baseline P1-FEM + Newmark chassis model at
%   the experimentally selected clean frequencies (66, 750, 880 MHz) plus
%   physical sensitivity studies (opening size, source location, outer box size).
%
%   Retains the exact baseline discretization from run_problem2_solution.m:
%     - Finest nested mesh Level 3 (h_near = 3 mm, N = 70,149, Nt = 139,200)
%     - Newmark average acceleration (beta = 1/4, gamma = 1/2), tau = T_per/64
%     - Virtual probes along y = 0, x in [0.46, 0.75] m (r = 1..30 cm)
%     - Records BOTH |Ez(r)| (electric field, vertical dipole observable) and
%       |dB/dt(r)| = |grad Ez(r)| (Faraday magnetic loop observable).

clear; clc;
here = fileparts(mfilename('fullpath'));
addpath(here);

c = 3.0e8;
fprintf('======================================================================\n');
fprintf('  Math 350 - Experimental Frequency FEM Runs & Sensitivity Analysis\n');
fprintf('======================================================================\n\n');

% Build baseline Level 3 mesh (identical to run_problem2_solution.m)
h0_near = 0.012; h0_far = 0.040;
meshes = build_chassis_mesh_hierarchy(h0_near, h0_far);
mesh3  = meshes{3};
fem3   = assemble_wave_fem(mesh3, c);

xp = linspace(0.46, 0.75, 30)';
np = numel(xp);
r_probe = xp - mesh3.chx(2);

[tE, lE] = locate_in_mesh_local(mesh3.Nodes, mesh3.Tri, [xp, zeros(np,1)]);
rowsP = repmat((1:np)', 1, 3);
Oe = sparse(rowsP, mesh3.Tri(tE,:), lE, np, mesh3.N);
Ox = Oe * fem3.Dx;
Oy = Oe * fem3.Dy;
[ti, li] = locate_in_mesh_local(mesh3.Nodes, mesh3.Tri, [0.30, 0.00]);
Oi = sparse(1, mesh3.Tri(ti,:), li, 1, mesh3.N);
Obs_base = [Ox; Oy; Oe; Oi];

% ---- Part A: Baseline FEM at experimental frequencies (66, 120, 750, 880 MHz) ----
exp_cases = [
    struct('nu',  66e6, 'ncycles', 20.25, 'tag', '66MHz'), ...
    struct('nu', 120e6, 'ncycles', 20.25, 'tag', '120MHz'), ...
    struct('nu', 750e6, 'ncycles', 35.25, 'tag', '750MHz'), ...
    struct('nu', 880e6, 'ncycles', 40.25, 'tag', '880MHz')
];

exp_fem = cell(1, numel(exp_cases));
for ic = 1:numel(exp_cases)
    cs = exp_cases(ic);
    fprintf('Running baseline FEM at %s (nu = %.0f MHz, %.2f cycles)...\n', cs.tag, cs.nu/1e6, cs.ncycles);
    exp_fem{ic} = solve_single_case(mesh3, fem3, c, cs.nu, cs.ncycles, [0.15, 0.00], 0.03, Obs_base, xp, r_probe, cs.tag);
    write_csv_case(exp_fem{ic}, fullfile(here, sprintf('probe_attenuation_%s.csv', cs.tag)));
    fprintf('  -> wall=%.2fs | leak_Ez=%.4f | emf(30cm)=%.4f (%.2f dB) | Ez_norm(30cm)=%.4f (%.2f dB) | slope_emf=%.2f, slope_Ez=%.2f\n', ...
        exp_fem{ic}.wall_s, exp_fem{ic}.leak_ratio, ...
        exp_fem{ic}.emf_norm(end), 20*log10(exp_fem{ic}.emf_norm(end)), ...
        exp_fem{ic}.ez_norm(end),  20*log10(exp_fem{ic}.ez_norm(end)), ...
        exp_fem{ic}.slope_emf, exp_fem{ic}.slope_ez);
end

% ---- Part B: Sensitivity Analysis (Level 2 mesh h=6mm for rapid multi-param sweep) ----
fprintf('\n--- Numerical Sensitivity Analysis (Level 2 mesh h_near = 6 mm, tau = T_per/32) ---\n');
mesh2 = meshes{2};
fem2  = assemble_wave_fem(mesh2, c);
[tE2, lE2] = locate_in_mesh_local(mesh2.Nodes, mesh2.Tri, [xp, zeros(np,1)]);
Oe2 = sparse(rowsP, mesh2.Tri(tE2,:), lE2, np, mesh2.N);
Ox2 = Oe2 * fem2.Dx; Oy2 = Oe2 * fem2.Dy;
[ti2, li2] = locate_in_mesh_local(mesh2.Nodes, mesh2.Tri, [0.30, 0.00]);
Oi2 = sparse(1, mesh2.Tri(ti2,:), li2, 1, mesh2.N);
Obs2 = [Ox2; Oy2; Oe2; Oi2];

sens = struct();
% 1. Source position sensitivity at 66 MHz and 750 MHz: x_cpu in {0.10, 0.15, 0.25} m
sens.src_pos = {};
for nu_s = [66e6, 750e6]
    nc = 20.25; if nu_s > 500e6, nc = 35.25; end
    for xs_cpu = [0.10, 0.15, 0.25]
        tag = sprintf('src_x%.2f_%dMHz', xs_cpu, round(nu_s/1e6));
        r_out = solve_single_case(mesh2, fem2, c, nu_s, nc, [xs_cpu, 0.00], 0.03, Obs2, xp, r_probe, tag, 32);
        sens.src_pos{end+1} = r_out; %#ok<SAGROW>
        fprintf('  %s: Ez_norm(30cm)=%.4f (%.2f dB), emf_norm(30cm)=%.4f (%.2f dB)\n', ...
            tag, r_out.ez_norm(end), 20*log10(r_out.ez_norm(end)), r_out.emf_norm(end), 20*log10(r_out.emf_norm(end)));
    end
end

% 2. Outer absorbing box sensitivity at 66 MHz and 750 MHz: bigger box [-1.0, 1.2, -1.0, 1.0]
meshes_big = build_chassis_mesh_hierarchy(0.012, 0.045, [-1.00, 1.20, -1.00, 1.00]);
mesh2_big  = meshes_big{2};
fem2_big   = assemble_wave_fem(mesh2_big, c);
[tEb, lEb] = locate_in_mesh_local(mesh2_big.Nodes, mesh2_big.Tri, [xp, zeros(np,1)]);
Oeb = sparse(rowsP, mesh2_big.Tri(tEb,:), lEb, np, mesh2_big.N);
Oxb = Oeb * fem2_big.Dx; Oyb = Oeb * fem2_big.Dy;
[tib, lib] = locate_in_mesh_local(mesh2_big.Nodes, mesh2_big.Tri, [0.30, 0.00]);
Oib = sparse(1, mesh2_big.Tri(tib,:), lib, 1, mesh2_big.N);
Obsb = [Oxb; Oyb; Oeb; Oib];

sens.big_box = {};
for nu_s = [66e6, 750e6]
    nc = 20.25; if nu_s > 500e6, nc = 35.25; end
    tag = sprintf('bigbox_%dMHz', round(nu_s/1e6));
    r_out = solve_single_case(mesh2_big, fem2_big, c, nu_s, nc, [0.15, 0.00], 0.03, Obsb, xp, r_probe, tag, 32);
    sens.big_box{end+1} = r_out; %#ok<SAGROW>
    fprintf('  %s: Ez_norm(30cm)=%.4f (%.2f dB), emf_norm(30cm)=%.4f (%.2f dB)\n', ...
        tag, r_out.ez_norm(end), 20*log10(r_out.ez_norm(end)), r_out.emf_norm(end), 20*log10(r_out.emf_norm(end)));
end

save(fullfile(here, 'results_experimental_freqs.mat'), 'exp_fem', 'sens', '-v7');
fprintf('\nSaved results_experimental_freqs.mat successfully.\n');

% =========================================================================
function res = solve_single_case(mesh, fem, c, nu, ncycles, xcpu, Rcpu, Obs, xp, r_probe, tag, spp)
if nargin < 12, spp = 64; end
Tper  = 1 / nu;
T     = ncycles * Tper;
Tramp = 3 * Tper;
tau   = Tper / spp;
nsteps = round(T / tau);

data.g_space = @(x,y) cos(pi * sqrt((x - xcpu(1)).^2 + (y - xcpu(2)).^2) / (2*Rcpu)).^2 ...
                      .* (sqrt((x - xcpu(1)).^2 + (y - xcpu(2)).^2) < Rcpu);
data.s_time  = @(t) ramp_sin2_local(t, Tramp) .* sin(2 * pi * nu * t);

opts = struct();
opts.snap_steps = round([0.25, 0.50, 0.75, 1.00] * nsteps);
opts.Obs = Obs;

tic;
sol = solve_wave_newmark(mesh, fem, T, tau, data, opts);
tw = toc;

np = numel(xp);
Y = sol.Y;
dEdx = Y(1:np, :);
dEdy = Y(np+1:2*np, :);
Ezp  = Y(2*np+1:3*np, :);
Ezin = Y(end, :);
emf  = sqrt((-dEdy).^2 + dEdx.^2);

nwin = 5 * spp;
win  = (nsteps - nwin + 2) : (nsteps + 1);
emf_peak = max(emf(:, win), [], 2);
emf_rms  = sqrt(mean(emf(:, win).^2, 2));
ez_peak  = max(abs(Ezp(:, win)), [], 2);
ez_rms   = sqrt(mean(Ezp(:, win).^2, 2));
ez_inside = max(abs(Ezin(win)));

emf_norm = emf_peak / emf_peak(1);
ez_norm  = ez_peak / ez_peak(1);
pf_emf   = polyfit(log(r_probe), log(emf_norm), 1);
pf_ez    = polyfit(log(r_probe), log(ez_norm), 1);

res = struct('tag', tag, 'nu', nu, 'ncycles', ncycles, 'xcpu', xcpu, 'wall_s', tw, ...
    'r', r_probe, 'emf_peak', emf_peak, 'emf_rms', emf_rms, 'emf_norm', emf_norm, ...
    'ez_peak', ez_peak, 'ez_rms', ez_rms, 'ez_norm', ez_norm, ...
    'leak_ratio', ez_peak(1)/ez_inside, 'slope_emf', pf_emf(1), 'slope_ez', pf_ez(1), ...
    'U_final', sol.U_final, 'snap_t', sol.snap_t);
end

function write_csv_case(res, fname)
fid = fopen(fname, 'w');
fprintf(fid, 'r_m,emf_peak,emf_norm,emf_rms,ez_peak,ez_norm,ez_rms\n');
for k = 1:numel(res.r)
    fprintf(fid, '%.4f,%.6e,%.6e,%.6e,%.6e,%.6e,%.6e\n', ...
        res.r(k), res.emf_peak(k), res.emf_norm(k), res.emf_rms(k), ...
        res.ez_peak(k), res.ez_norm(k), res.ez_rms(k));
end
fclose(fid);
end

function v = ramp_sin2_local(t, Tr)
v = ones(size(t));
k = t < Tr;
v(k) = sin(pi * t(k) / (2 * Tr)).^2;
end

function [tid, lam] = locate_in_mesh_local(Nodes, Tri, pts)
P = Nodes(Tri(:,1),:); a = Nodes(Tri(:,2),:) - P; b = Nodes(Tri(:,3),:) - P;
detM = a(:,1).*b(:,2) - b(:,1).*a(:,2);
np = size(pts, 1); tid = zeros(np, 1); lam = zeros(np, 3);
for k = 1:np
    d  = pts(k,:) - P;
    xh = ( b(:,2).*d(:,1) - b(:,1).*d(:,2)) ./ detM;
    yh = (-a(:,2).*d(:,1) + a(:,1).*d(:,2)) ./ detM;
    L  = [1 - xh - yh, xh, yh];
    in = find(all(L >= -1e-10, 2), 1);
    if isempty(in), error('locate_in_mesh_local: point %d outside mesh.', k); end
    tid(k) = in; lam(k,:) = L(in,:);
end
end
