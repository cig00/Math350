%VERIFY_MMS  Method of Manufactured Solutions check of the P1 / Newmark solver.
%
%   Domain [0,1]^2, c = 1. Gamma_D = left, bottom, top (u = 0); Gamma_A = right edge x=1.
%   Exact solution  u_ex = sin(pi y) (e^x - 1) sin^2(w t).
%   It vanishes on Gamma_D but has du/dn ~= 0 on x = 1, so the absorbing condition is
%   tested with non-homogeneous data:  du/dn + (1/c) u_t = h_A  on Gamma_A.
%   Forcing  f = Lap(u_ex) - u_ex,tt / c^2, and the weak form becomes
%     K U + C U' + M U'' = -int f psi + int_{Gamma_A} h_A psi.
%
%   Study 1: h-refinement (red midpoint refinement 1/8 -> 1/64) at tiny dt.
%   Study 2: dt-refinement on a fixed fine mesh.
function verify_mms()
outdir = 'results';  if ~exist(outdir, 'dir'), mkdir(outdir); end
c = 1;  w = 2;  T = 1;

phi   = @(x,y) sin(pi*y) .* (exp(x) - 1);
lapph = @(x,y) sin(pi*y) .* exp(x) - pi^2 * sin(pi*y) .* (exp(x) - 1);
s     = @(t) sin(w*t).^2;
sp    = @(t) w * sin(2*w*t);
spp   = @(t) 2*w^2 * cos(2*w*t);
f     = @(x,y,t) lapph(x,y)*s(t) - phi(x,y)*spp(t)/c^2;
hA    = @(x,y,t) sin(pi*y)*exp(1)*s(t) + phi(x,y)*sp(t)/c;       % n = +x on x = 1
uex   = @(x,y,t) phi(x,y)*s(t);
dxu   = @(x,y,t) sin(pi*y).*exp(x)*s(t);
dyu   = @(x,y,t) pi*cos(pi*y).*(exp(x) - 1)*s(t);

pr = struct('c',c,'f',f,'hA',hA,'uex',uex,'dxu',dxu,'dyu',dyu);

% ---------------- Study 1: spatial convergence --------------------------------------
fprintf('\n=== Spatial convergence (dt = T/2000) ===\n');
[Nodes, Tri] = mesh_rect_graded(0:1/8:1, 0:1/8:1);
hs = [1/8 1/16 1/32 1/64];
dt = T/2000;
Es = zeros(numel(hs), 3);
for k = 1:numel(hs)
    if k > 1, [Nodes, Tri] = refine_red(Nodes, Tri); end
    r = run_case(pr, Nodes, Tri, dt, round(T/dt));
    Es(k,:) = [r.L2, r.H1, r.L2nodal];
end
fprintf('%8s %12s %6s %12s %6s %14s %6s\n', 'h', 'L2 err', 'rate', 'H1 err', 'rate', 'sqrt(eMe)', 'rate');
for k = 1:numel(hs)
    if k == 1, rt = [NaN NaN NaN]; else, rt = log2(Es(k-1,:)./Es(k,:)); end
    fprintf('%8.5f %12.4e %6.2f %12.4e %6.2f %14.4e %6.2f\n', hs(k), Es(k,1), rt(1), Es(k,2), rt(2), Es(k,3), rt(3));
end
fig = figure('visible','off');
loglog(hs, Es(:,1), 'o-', hs, Es(:,2), 's-', hs, 0.5*Es(1,1)*(hs/hs(1)).^2, 'k--', hs, 0.5*Es(1,2)*(hs/hs(1)), 'k:');
grid on; xlabel('h'); ylabel('error at t = T');
legend('L^2 error', 'H^1 semi-norm error', 'O(h^2)', 'O(h)', 'location', 'southeast');
title('MMS spatial convergence');
print(fig, fullfile(outdir, 'mms_spatial.png'), '-dpng', '-r120');
close(fig);

% ---------------- Study 2: temporal convergence -------------------------------------
fprintf('\n=== Temporal convergence (h = 1/64) ===\n');
nst = [10 20 40 80 160];
ref = run_case(pr, Nodes, Tri, T/2560, 2560);       % same mesh, tiny dt: isolates time error
Mfull = assemble_fem_2d(Nodes, Tri, [], c, []);    % mass matrix for sqrt(d' M d)
Et = zeros(numel(nst), 2);
for k = 1:numel(nst)
    r = run_case(pr, Nodes, Tri, T/nst(k), nst(k));
    d = r.U - ref.U;
    Et(k,:) = [r.L2, sqrt(d' * Mfull * d * c^2)];
end
dts = T ./ nst;
fprintf('%10s %14s %6s %18s %6s\n', 'dt', 'L2 vs exact', 'rate', 'L2 vs ref (dt->0)', 'rate');
for k = 1:numel(nst)
    if k == 1, rt = [NaN NaN]; else, rt = log2(Et(k-1,:)./Et(k,:)); end
    fprintf('%10.5f %14.4e %6.2f %18.4e %6.2f\n', dts(k), Et(k,1), rt(1), Et(k,2), rt(2));
end
fig = figure('visible','off');
loglog(dts, Et(:,1), 'o-', dts, Et(:,2), 's-', dts, 0.5*Et(1,2)*(dts/dts(1)).^2, 'k--');
grid on; xlabel('\Delta t'); ylabel('L^2 error at t = T');
legend('vs exact solution', 'vs fine-\Delta t reference (same mesh)', 'O(\Delta t^2)', 'location', 'northwest');
title('MMS temporal convergence (Newmark average acceleration)');
print(fig, fullfile(outdir, 'mms_temporal.png'), '-dpng', '-r120');
close(fig);
save(fullfile(outdir, 'mms_results.mat'), 'hs', 'Es', 'dts', 'Et', '-v7');
end

function r = run_case(pr, Nodes, Tri, dt, nsteps)
c = pr.c; f = pr.f; hA = pr.hA; uex = pr.uex; dxu = pr.dxu; dyu = pr.dyu;
tol = 1e-12;
Eb  = boundary_edges(Tri);
onA = abs(Nodes(:,1) - 1) < tol;
Edges_A = Eb(onA(Eb(:,1)) & onA(Eb(:,2)), :);
onD = abs(Nodes(:,1)) < tol | abs(Nodes(:,2)) < tol | abs(Nodes(:,2) - 1) < tol;
I_K = find(onD);  I_UK = find(~onD);
[M, C, K, ~, geo] = assemble_fem_2d(Nodes, Tri, Edges_A, c, []);
Mff = M(I_UK,I_UK);  Cff = C(I_UK,I_UK);  Kff = K(I_UK,I_UK);
Ffull = @(t) assemble_load(Nodes, Tri, geo.area, @(x,y) -f(x,y,t), Edges_A, @(x,y) hA(x,y,t));
forcing.F_func = @(t) restrict_vec(Ffull(t), I_UK);
sol = newmark_solve(Mff, Cff, Kff, dt, nsteps, forcing);
Uh = zeros(size(Nodes,1),1);  Uh(I_UK) = sol.U;   % U_D = 0 on I_K
tT = nsteps*dt;
[r.L2, r.H1] = fem_errors(Nodes, Tri, geo, Uh, @(x,y) uex(x,y,tT), ...
                          @(x,y) dxu(x,y,tT), @(x,y) dyu(x,y,tT));
e = uex(Nodes(:,1), Nodes(:,2), tT) - Uh;           % nodal error vector
r.L2nodal = sqrt(e' * M * e * c^2);                 % sqrt(eps' M eps) (unscaled mass)
r.U = Uh;  r.n = numel(I_UK);
end

function v = restrict_vec(u, idx)
v = u(idx);
end
