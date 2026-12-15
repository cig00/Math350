function fem = assemble_wave_fem(mesh, c)
%ASSEMBLE_WAVE_FEM  Global and Dirichlet-reduced P1 FEM matrices for Problem 2 (Adapted).
%
%   Strong form:
%       (1/c^2) u_tt - Lap(u) = f(x,y,t)            in Omega
%       nu . grad(u) + (1/c) u_t = s(x,y,t)         on Gamma_A
%       u = g(x,y)                                  on Gamma_D
%
%   Semi-discrete ODE on unknown DOFs V(t) in R^{N1} (N1 = |N_U|):
%       M V''(t) + C V'(t) + K V(t) = r(t),   M V(0) = V0,   M V'(0) = W0
%
%   Returns struct fem with full N x N matrices (M_full, M_L2, C_full, K_full),
%   Dirichlet-reduced N1 x N1 matrices (M, C, K), geometry (geo), nodal gradient
%   recovery operators (Dx, Dy), and helper assembly routines for r(t), V0, W0.

Nodes   = mesh.Nodes;
Tri     = mesh.Tri;
Edges_A = mesh.Edges_A;
N       = mesh.N;
Nt      = mesh.Nt;
N_K     = mesh.N_K;
N_U     = mesh.N_U;

% ---- Affine map from reference triangle T_hat = {(0,0),(1,0),(0,1)} ----------------
P = Nodes(Tri(:,1), :);
Q = Nodes(Tri(:,2), :);
R = Nodes(Tri(:,3), :);
a = Q - P;                                   % first column of Jacobian M_T
b = R - P;                                   % second column of Jacobian M_T
detM = a(:,1).*b(:,2) - b(:,1).*a(:,2);
if any(detM <= 0)
    error('assemble_wave_fem: %d triangles are not counter-clockwise.', sum(detM <= 0));
end
area = 0.5 * detM;

% ---- Physical P1 basis gradients G_T = [-1 -1; 1 0; 0 1] * inv(M_T) ---------------
Gx = zeros(Nt, 3);  Gy = zeros(Nt, 3);
Gx(:,2) =  b(:,2) ./ detM;   Gy(:,2) = -b(:,1) ./ detM;
Gx(:,3) = -a(:,2) ./ detM;   Gy(:,3) =  a(:,1) ./ detM;
Gx(:,1) = -Gx(:,2) - Gx(:,3); Gy(:,1) = -Gy(:,2) - Gy(:,3);

% ---- Sparse triplet assembly of K_full, M_L2, and M_full = (1/c^2) M_L2 -----------
rows = zeros(Nt, 9);  cols = zeros(Nt, 9);
Kv   = zeros(Nt, 9);  M0v  = zeros(Nt, 9);
Mref = [2 1 1; 1 2 1; 1 1 2];
k = 0;
for i = 1:3
    for j = 1:3
        k = k + 1;
        rows(:,k) = Tri(:,i);
        cols(:,k) = Tri(:,j);
        Kv(:,k)   = area .* (Gx(:,i).*Gx(:,j) + Gy(:,i).*Gy(:,j));
        M0v(:,k)  = (detM / 24) * Mref(i,j);
    end
end
K_full = sparse(rows(:), cols(:), Kv(:),  N, N);
M_L2   = sparse(rows(:), cols(:), M0v(:), N, N);
M_full = (1 / c^2) * M_L2;

% ---- Absorbing boundary damping matrix C_full on Gamma_A ---------------------------
if isempty(Edges_A)
    C_full = sparse(N, N);
else
    A  = Edges_A(:,1);  B = Edges_A(:,2);
    LE = sqrt(sum((Nodes(B,:) - Nodes(A,:)).^2, 2));
    er = [A, A, B, B];  ec = [A, B, A, B];
    ev = (LE / (6*c)) * [2 1 1 2];
    C_full = sparse(er(:), ec(:), ev(:), N, N);
end

% ---- Area-weighted nodal gradient recovery (lumped L2 projection onto P1 nodes) ----
nodeArea = accumarray(Tri(:), repmat(area, 3, 1), [N 1]);
vx = zeros(Nt, 9);  vy = zeros(Nt, 9);
k = 0;
for i = 1:3
    wNode = area ./ nodeArea(Tri(:,i));
    for j = 1:3
        k = k + 1;
        vx(:,k) = wNode .* Gx(:,j);
        vy(:,k) = wNode .* Gy(:,j);
    end
end
Dx = sparse(rows(:), cols(:), vx(:), N, N);
Dy = sparse(rows(:), cols(:), vy(:), N, N);

% ---- Dirichlet-reduced matrices on N_U ---------------------------------------------
fem.c      = c;
fem.M_full = M_full;
fem.M_L2   = M_L2;
fem.C_full = C_full;
fem.K_full = K_full;
fem.M      = M_full(N_U, N_U);
fem.C      = C_full(N_U, N_U);
fem.K      = K_full(N_U, N_U);
fem.K_UK   = K_full(N_U, N_K);
fem.M_UK   = M_full(N_U, N_K);
fem.ML2_UK = M_L2(N_U, N_K);
fem.Dx     = Dx;
fem.Dy     = Dy;
fem.geo    = struct('area', area, 'Gx', Gx, 'Gy', Gy, 'detM', detM);

% Helper closures for domain/boundary linear forms:
%   int_Omega f psi_I dA  (3-point edge-midpoint quadrature, exact for degree <= 2)
%   int_{Gamma_A} s psi_I dsigma  (Simpson's rule on each boundary edge)
fem.domain_load   = @(fh) assemble_domain_load(Nodes, Tri, area, fh);
fem.boundary_load = @(sh) assemble_edge_load(Nodes, Edges_A, sh);
end

% -------------------------------------------------------------------------
function b = assemble_domain_load(Nodes, Tri, area, fh)
N = size(Nodes, 1);
b = zeros(N, 1);
if isempty(fh), return; end
pairs = [1 2 3; 2 3 1];
for e = 1:3
    i  = Tri(:, pairs(1,e));  j = Tri(:, pairs(2,e));
    xm = 0.5 * (Nodes(i,:) + Nodes(j,:));
    w  = (area / 3) .* fh(xm(:,1), xm(:,2)) * 0.5;
    b  = b + accumarray(i, w, [N 1]) + accumarray(j, w, [N 1]);
end
end

% -------------------------------------------------------------------------
function b = assemble_edge_load(Nodes, Edges_B, sh)
N = size(Nodes, 1);
b = zeros(N, 1);
if isempty(sh) || isempty(Edges_B), return; end
A  = Edges_B(:,1);  B = Edges_B(:,2);
XA = Nodes(A,:);    XB = Nodes(B,:);    Xm = 0.5 * (XA + XB);
L  = sqrt(sum((XB - XA).^2, 2));
sA = sh(XA(:,1), XA(:,2));
sB = sh(XB(:,1), XB(:,2));
sm = sh(Xm(:,1), Xm(:,2));
b  = b + accumarray(A, (L/6) .* (sA + 2*sm), [N 1]) ...
       + accumarray(B, (L/6) .* (sB + 2*sm), [N 1]);
end
