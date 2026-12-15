function [M, C, K, F_space, geo] = assemble_fem_2d(Nodes, Tri, Edges_A, c, g_handle)
%ASSEMBLE_FEM_2D  Global P1 Lagrange FEM matrices for the scalar wave equation
%
%   Weak form:  int grad(u).grad(v) + (1/c^2) int u_tt v + (1/c) int_{Gamma_A} u_t v
%             = - int f v
%
%   [M, C, K, F_space, geo] = assemble_fem_2d(Nodes, Tri, Edges_A, c, g_handle)
%
%   Inputs
%     Nodes    N x 2   node coordinates (x_I, y_I)
%     Tri      Nt x 3  triangle connectivity [P Q R], counter-clockwise
%     Edges_A  Na x 2  boundary edges [A B] lying on the absorbing boundary Gamma_A
%     c        wave speed
%     g_handle spatial source g(x,y) (vectorised), or [] for no source
%
%   Outputs (all sparse N x N, or N x 1)
%     M        scaled mass matrix      M_IJ = (1/c^2) int psi_I psi_J
%     C        ABC damping matrix      C_IJ = (1/c)   int_{Gamma_A} psi_I psi_J ds
%     K        stiffness matrix        K_IJ = int grad psi_I . grad psi_J
%     F_space  spatial load weights    F_J  = - int g psi_J   (so F(t) = F_space * s(t))
%     geo      per-triangle geometry (area, basis gradients) reused in post-processing

N  = size(Nodes, 1);
Nt = size(Tri, 1);

% ---- Affine map to the reference triangle T_hat = {(0,0),(1,0),(0,1)} ----------
%   x = x_P + M_T * x_hat,   M_T = [x_Q-x_P, x_R-x_P; y_Q-y_P, y_R-y_P]
P = Nodes(Tri(:,1), :);  Q = Nodes(Tri(:,2), :);  R = Nodes(Tri(:,3), :);
a = Q - P;                      % first column of the Jacobian M_T
b = R - P;                      % second column of the Jacobian M_T
detM = a(:,1).*b(:,2) - b(:,1).*a(:,2);
if any(detM <= 0)
    error('assemble_fem_2d: %d triangles are not counter-clockwise or are degenerate.', sum(detM <= 0));
end
area = 0.5 * abs(detM);         % |T| = |det M_T| / 2

% ---- Basis gradients  G_T = [-1 -1; 1 0; 0 1] * inv(M_T) ------------------------
%   inv(M_T) = (1/det) [ b_y  -b_x ; -a_y  a_x ]
%   row 2 of G_T = grad psi_Q = first row of inv(M_T)
%   row 3 of G_T = grad psi_R = second row of inv(M_T)
%   row 1 of G_T = grad psi_P = -(grad psi_Q + grad psi_R)
Gx = zeros(Nt, 3);  Gy = zeros(Nt, 3);
Gx(:,2) =  b(:,2) ./ detM;   Gy(:,2) = -b(:,1) ./ detM;
Gx(:,3) = -a(:,2) ./ detM;   Gy(:,3) =  a(:,1) ./ detM;
Gx(:,1) = -Gx(:,2) - Gx(:,3); Gy(:,1) = -Gy(:,2) - Gy(:,3);

% ---- Element matrices, stored as (row, col, val) triplets ------------------------
%   K_T = |T| * G_T G_T^T          (gradients are constant on a P1 triangle)
%   M_T = |det M_T| / (24 c^2) * [2 1 1; 1 2 1; 1 1 2]
rows = zeros(Nt, 9);  cols = zeros(Nt, 9);  Kv = zeros(Nt, 9);  Mv = zeros(Nt, 9);
Mref = [2 1 1; 1 2 1; 1 1 2];
k = 0;
for i = 1:3
    for j = 1:3
        k = k + 1;
        rows(:,k) = Tri(:,i);
        cols(:,k) = Tri(:,j);
        Kv(:,k)   = area .* (Gx(:,i).*Gx(:,j) + Gy(:,i).*Gy(:,j));
        Mv(:,k)   = abs(detM) / (24*c^2) * Mref(i,j);
    end
end
K = sparse(rows(:), cols(:), Kv(:), N, N);
M = sparse(rows(:), cols(:), Mv(:), N, N);

% ---- Absorbing-boundary damping matrix:  C_E = L_E/(6c) [2 1; 1 2] ---------------
if isempty(Edges_A)
    C = sparse(N, N);
else
    LE = sqrt(sum((Nodes(Edges_A(:,2),:) - Nodes(Edges_A(:,1),:)).^2, 2));
    A = Edges_A(:,1);  B = Edges_A(:,2);
    er = [A, A, B, B];  ec = [A, B, A, B];
    ev = (LE / (6*c)) * [2 1 1 2];
    C = sparse(er(:), ec(:), ev(:), N, N);
end

% ---- Spatial load vector  F_J = - int g psi_J -----------------------------------
%   Quadrature: 3-point edge-midpoint rule on each triangle (exact for quadratics).
%   At the midpoint of edge (i,j) the basis functions psi_i = psi_j = 1/2, other = 0.
if isempty(g_handle)
    F_space = zeros(N, 1);
else
    F_space = assemble_load(Nodes, Tri, area, g_handle);
    F_space = -F_space;
end

geo.area = area;  geo.Gx = Gx;  geo.Gy = Gy;  geo.detM = detM;
end
