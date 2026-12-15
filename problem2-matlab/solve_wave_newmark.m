function out = solve_wave_newmark(mesh, fem, T, tau, data, opts)
%SOLVE_WAVE_NEWMARK  Iterative Newmark-beta (beta=1/4, gamma=1/2) solver on T_m.
%
%   Solves Problem 2 (Adapted) Eq. (5) on uniform time mesh:
%       T_m = {t_1, t_2, ..., t_m},  t_1 = 0,  t_{j+1} - t_j = tau,  t_m = T = (m-1)*tau
%
%   Inputs
%     mesh  : mesh struct from build_chassis_mesh_hierarchy
%     fem   : assembled matrices from assemble_wave_fem
%     T     : final time
%     tau   : time step size (so m = round(T/tau) + 1)
%     data  : struct with fields (any omitted/empty field defaults to 0):
%               .g_space (handle g_cpu(x,y)) and .s_time (handle s_t(t))  [separable f]
%             OR .f (handle f(x,y,t))                                     [general f]
%               .g  (handle g(x,y) on Gamma_D, time-independent)
%               .s  (handle s(x,y,t) on Gamma_A)
%               .u0 (handle u0(x,y)),  .v0 (handle v0(x,y))
%     opts  : optional struct:
%               .snap_steps  vector of 0-based step indices k in {0..m-1} (t = k*tau)
%               .Obs         q x N sparse observation matrix applied to full U(t_j)
%
%   Outputs (struct out)
%     .t          1 x m time grid T_m
%     .U_final    N x 1 full nodal solution at t_m = T
%     .U_snaps    N x numel(snap_steps) full nodal snapshots at requested steps
%     .snap_t     1 x numel(snap_steps) snapshot times
%     .Y          q x m recorded observations Obs * U(t_j)

if nargin < 6, opts = struct(); end
N   = mesh.N;
N_K = mesh.N_K;
N_U = mesh.N_U;
N1  = mesh.N1;

M = fem.M;  C = fem.C;  K = fem.K;
beta = 1/4;  gamma = 1/2;

nsteps = round(T / tau);
if abs(nsteps * tau - T) > 1e-12 * max(1, T)
    error('solve_wave_newmark: T = %g is not an integer multiple of tau = %g.', T, tau);
end
m_pts = nsteps + 1;
t_grid = (0:nsteps) * tau;                   % T_m = {t_1, ..., t_m}

% ---- Dirichlet boundary values g_I on N_K ------------------------------------------
if isfield(data, 'g') && ~isempty(data.g)
    g_K = data.g(mesh.Nodes(N_K,1), mesh.Nodes(N_K,2));
else
    g_K = zeros(numel(N_K), 1);
end
lift_K = fem.K_UK * g_K;                     % K_{U,K} g_K (zero for homogeneous PEC)

% ---- Right-hand side r(t) in R^{N1} ------------------------------------------------
hasSep = isfield(data, 'g_space') && ~isempty(data.g_space);
if hasSep
    F_space_full = fem.domain_load(data.g_space);
    F_space_U    = F_space_full(N_U);
    s_time       = data.s_time;
end
hasGenF = isfield(data, 'f') && ~isempty(data.f);
hasS    = isfield(data, 's') && ~isempty(data.s);

    function r_vec = eval_rhs(t_val)
        if hasSep
            r_vec = F_space_U * s_time(t_val);
        elseif hasGenF
            b_dom = fem.domain_load(@(x,y) data.f(x, y, t_val));
            r_vec = b_dom(N_U);
        else
            r_vec = zeros(N1, 1);
        end
        if hasS
            b_edg = fem.boundary_load(@(x,y) data.s(x, y, t_val));
            r_vec = r_vec + b_edg(N_U);
        end
        if any(lift_K)
            r_vec = r_vec - lift_K;
        end
    end

% ---- Initial conditions (Eq. 5d): M V^1 = V_0, M dV^1 = W_0 ------------------------
if isfield(data, 'u0') && ~isempty(data.u0)
    b_u0 = fem.domain_load(data.u0) / fem.c^2;     % (1/c^2) <u0, psi_I>
    V0   = b_u0(N_U) - fem.M_UK * g_K;
    V    = M \ V0;
else
    V    = zeros(N1, 1);
end

if isfield(data, 'v0') && ~isempty(data.v0)
    b_v0 = fem.domain_load(data.v0) / fem.c^2;     % (1/c^2) <v0, psi_I>
    W0   = b_v0(N_U);                              % dg_K/dt = 0
    dV   = M \ W0;
else
    dV   = zeros(N1, 1);
end

rhs1 = eval_rhs(t_grid(1)) - C * dV - K * V;
if any(rhs1)
    ddV = M \ rhs1;
else
    ddV = zeros(N1, 1);
end

% ---- Pre-factorize SPD effective stiffness K_eff once (Cholesky + AMD) -------------
a0   = 1 / (beta * tau^2);
a1   = gamma / (beta * tau);
Keff = a0 * M + a1 * C + K;
Keff = 0.5 * (Keff + Keff');
if exist('amd', 'builtin') || exist('amd', 'file')
    perm = amd(Keff);
else
    perm = symamd(Keff);
end
Rchol = chol(Keff(perm, perm));
Rtran = Rchol';

% ---- Snapshot and observation bookkeeping ------------------------------------------
snapSteps = [];
if isfield(opts, 'snap_steps') && ~isempty(opts.snap_steps)
    snapSteps = opts.snap_steps(:)';
end
U_snaps = zeros(N, numel(snapSteps));
snap_t  = zeros(1, numel(snapSteps));

hasObs = isfield(opts, 'Obs') && ~isempty(opts.Obs);
if hasObs
    Obs_U = opts.Obs(:, N_U);
    Obs_g = opts.Obs(:, N_K) * g_K;
    out.Y = zeros(size(opts.Obs, 1), m_pts);
    out.Y(:, 1) = Obs_U * V + Obs_g;
end

idx0 = find(snapSteps == 0, 1);
if ~isempty(idx0)
    Ufull = zeros(N, 1);  Ufull(N_K) = g_K;  Ufull(N_U) = V;
    U_snaps(:, idx0) = Ufull;
    snap_t(idx0)     = t_grid(1);
end

% ---- Iterative Newmark-beta loop for j = 2, 3, ..., m ------------------------------
for j = 2:m_pts
    k_step = j - 1;
    % (a) Predictors
    V_tilde  = V  + tau * dV + tau^2 * (0.5 - beta) * ddV;
    dV_tilde = dV + tau * (1 - gamma) * ddV;

    % (b) Implicit solve K_eff V^j = rhs
    rhs = eval_rhs(t_grid(j)) + M * (a0 * V_tilde) + C * (a1 * V_tilde - dV_tilde);
    V(perm) = Rchol \ (Rtran \ rhs(perm));

    % (c) Correctors
    ddV = a0 * (V - V_tilde);
    dV  = dV_tilde + gamma * tau * ddV;

    if hasObs
        out.Y(:, j) = Obs_U * V + Obs_g;
    end
    hit = find(snapSteps == k_step, 1);
    if ~isempty(hit)
        Ufull = zeros(N, 1);  Ufull(N_K) = g_K;  Ufull(N_U) = V;
        U_snaps(:, hit) = Ufull;
        snap_t(hit)     = t_grid(j);
    end
end

U_final = zeros(N, 1);
U_final(N_K) = g_K;
U_final(N_U) = V;

out.t       = t_grid;
out.U_final = U_final;
out.U_snaps = U_snaps;
out.snap_t  = snap_t;
end
