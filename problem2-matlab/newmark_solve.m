function out = newmark_solve(M, C, K, dt, nsteps, forcing, opts)
%NEWMARK_SOLVE  Newmark-beta average acceleration (beta = 1/4, gamma = 1/2) for
%
%       M U'' + C U' + K U = F(t),   U(0) = U0,  U'(0) = V0
%
%   M, C, K are the Dirichlet-reduced (free-DOF) matrices M_ff, C_ff, K_ff.
%
%   forcing : struct, one of
%       .F_space (n x 1) and .s (handle s(t))   -> separable F(t) = F_space * s(t)
%       .F_func  (handle F(t) returning n x 1)  -> general forcing (used for MMS)
%   opts (optional struct):
%       .U0, .V0      initial displacement / velocity (default 0)
%       .Obs          q x n matrix; out.Y(:,k) = Obs * U at t_k  (probes, norms ...)
%       .snap_every   store full U every this many steps in out.snaps
%
%   out: .U .V .A at final time, .t (time vector), .Y, .snaps, .snap_t
if nargin < 7, opts = struct(); end
n = size(M, 1);
beta = 1/4;  gamma = 1/2;

if isfield(forcing, 'F_func')
    Ffun = forcing.F_func;
else
    Fs = forcing.F_space;  s = forcing.s;
    Ffun = @(t) Fs * s(t);
end
U = zeros(n,1);  V = zeros(n,1);
if isfield(opts, 'U0'), U = opts.U0; end
if isfield(opts, 'V0'), V = opts.V0; end

% ---- Initial acceleration  U''_0 = M^{-1} (F(0) - C U'_0 - K U_0) -----------------
rhs0 = Ffun(0) - C*V - K*U;
if any(rhs0)
    A = M \ rhs0;
else
    A = zeros(n, 1);
end

% ---- Constant effective stiffness, factorised once (Cholesky with AMD ordering) ----
%   K_eff = M/(beta dt^2) + gamma C/(beta dt) + K   is symmetric positive definite
a0 = 1/(beta*dt^2);  a1 = gamma/(beta*dt);
Keff = a0*M + a1*C + K;
Keff = (Keff + Keff')/2;
if exist('amd', 'builtin') || exist('amd', 'file')
    p = amd(Keff);
else
    p = symamd(Keff);
end
R  = chol(Keff(p,p));                % Keff(p,p) = R' R
Rt = R';                             % precompute transpose once outside the time loop
solveK = @(rhs) backsub(R, Rt, p, rhs);

hasObs = isfield(opts, 'Obs') && ~isempty(opts.Obs);
if hasObs
    out.Y = zeros(size(opts.Obs,1), nsteps+1);
    out.Y(:,1) = opts.Obs * U;
end
snapEvery = 0;
if isfield(opts, 'snap_every'), snapEvery = opts.snap_every; end
if snapEvery > 0
    nsnap = floor(nsteps / snapEvery);
    out.snaps  = zeros(n, nsnap);
    out.snap_t = zeros(1, nsnap);
else
    out.snaps = [];  out.snap_t = [];
end
isnap = 0;

t = (0:nsteps) * dt;
for k = 1:nsteps
    % 1. Predictors
    Ut = U + dt*V + dt^2*(0.5 - beta)*A;
    Vt = V + dt*(1 - gamma)*A;
    % 2. Implicit solve for U_{n+1}
    rhs = Ffun(t(k+1)) + M*(a0*Ut) + C*(a1*Ut - Vt);
    U = solveK(rhs);
    % 3. Correctors
    A = a0*(U - Ut);
    V = Vt + gamma*dt*A;

    if hasObs, out.Y(:,k+1) = opts.Obs * U; end
    if snapEvery > 0 && mod(k, snapEvery) == 0
        isnap = isnap + 1;
        out.snaps(:, isnap) = U;  out.snap_t(isnap) = t(k+1);
    end
end
out.U = U;  out.V = V;  out.A = A;  out.t = t;
end

function x = backsub(R, Rt, p, rhs)
x = zeros(size(rhs));
x(p) = R \ (Rt \ rhs(p));
end
