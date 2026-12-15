function meshes = build_chassis_mesh_hierarchy(h0_near, h0_far, box)
%BUILD_CHASSIS_MESH_HIERARCHY  Three nested conformal P1 meshes for the PC chassis domain.
%
%   meshes = build_chassis_mesh_hierarchy(h0_near, h0_far, box)
%
%   Level 1 (coarse, h0):      graded conformal triangulation with exact breakpoints on
%                              chassis walls, vent lips, and the symmetry axis y = 0.
%   Level 2 (mid,    h0/2):    uniform midpoint ("red") refinement of Level 1.
%   Level 3 (fine,   h0/4):    uniform midpoint ("red") refinement of Level 2.
%
%   Because midpoint refinement keeps parent vertex indices 1..N_parent intact and inserts
%   edge midpoints, S_{h0} subset S_{h0/2} subset S_{h0/4} are strictly nested P1 spaces,
%   and P12, P23, P13 = P23*P12 are exact sparse linear prolongation operators.

if nargin < 1 || isempty(h0_near), h0_near = 0.012; end
if nargin < 2 || isempty(h0_far),  h0_far  = 0.040; end
if nargin < 3 || isempty(box),     box     = [-0.60, 0.80, -0.60, 0.60]; end

chx  = [0.00, 0.45];
chy  = [-0.10, 0.10];
vent = [-0.04, 0.04];
rx   = [-0.03, 0.78];
ry   = [-0.13, 0.13];

dist = @(s, r) max([r(1) - s, s - r(2), 0]);
hx   = @(s) min(h0_far, h0_near + 0.20 * dist(s, rx));
hy   = @(s) min(h0_far, h0_near + 0.20 * dist(s, ry));

xs = graded_1d(box(1), box(2), [chx, rx], hx);
ys = graded_1d(box(3), box(4), [chy, vent, 0, ry], hy);

[Nodes1, Tri1]       = rect_triangulate(xs, ys);
[Nodes2, Tri2, P12]  = refine_red_prolong(Nodes1, Tri1);
[Nodes3, Tri3, P23]  = refine_red_prolong(Nodes2, Tri2);

meshes = cell(1, 3);
rawN   = {Nodes1, Nodes2, Nodes3};
rawT   = {Tri1,   Tri2,   Tri3};
hs     = [h0_near, h0_near/2, h0_near/4];

for ell = 1:3
    m = classify_chassis_entities(rawN{ell}, rawT{ell}, chx, chy, vent);
    m.h_near = hs(ell);
    m.box    = box;
    m.chx    = chx;
    m.chy    = chy;
    m.vent   = vent;
    meshes{ell} = m;
end

meshes{1}.P_to_fine = P23 * P12;
meshes{2}.P_to_fine = P23;
meshes{3}.P_to_fine = speye(size(Nodes3, 1));
end

% -------------------------------------------------------------------------
function x = graded_1d(a, b, breaks, hfun)
pts = unique([a, breaks(breaks > a & breaks < b), b]);
x = a;
for k = 1:numel(pts)-1
    lo = pts(k);  hi = pts(k+1);
    s  = linspace(lo, hi, 256);
    hv = arrayfun(hfun, s);
    inv_h = 1 ./ hv;
    phi   = [0, cumsum(0.5 * (inv_h(1:end-1) + inv_h(2:end)) .* diff(s))];
    nseg  = max(1, round(phi(end)));
    seg   = interp1(phi, s, linspace(0, phi(end), nseg+1), 'linear');
    seg(1) = lo;  seg(end) = hi;
    x = [x, seg(2:end)]; %#ok<AGROW>
end
end

% -------------------------------------------------------------------------
function [Nodes, Tri] = rect_triangulate(xs, ys)
xs = xs(:)';  ys = ys(:)';
nx = numel(xs);  ny = numel(ys);
[X, Y] = meshgrid(xs, ys);
Nodes  = [X(:), Y(:)];
id     = @(i,j) (i-1)*ny + j;
[I, J] = meshgrid(1:nx-1, 1:ny-1);
I = I(:);  J = J(:);
n1 = id(I, J);  n2 = id(I+1, J);  n3 = id(I+1, J+1);  n4 = id(I, J+1);
flip = mod(I + J, 2) == 0;
T1 = [n1 n2 n3; n1 n3 n4];
T2 = [n1 n2 n4; n2 n3 n4];
m  = numel(I);
Tri = zeros(2*m, 3);
Tri(1:2:end, :) = T1(1:m, :);     Tri(2:2:end, :) = T1(m+1:end, :);
alt1 = T2(1:m, :);  alt2 = T2(m+1:end, :);
idx  = find(flip);
Tri(2*idx-1, :) = alt1(idx, :);   Tri(2*idx, :) = alt2(idx, :);
end

% -------------------------------------------------------------------------
function [Nodes_f, Tri_f, P] = refine_red_prolong(Nodes, Tri)
N  = size(Nodes, 1);
Nt = size(Tri, 1);
E  = [Tri(:,[1 2]); Tri(:,[2 3]); Tri(:,[3 1])];
[Eu, ~, ic] = unique(sort(E, 2), 'rows');
Ne  = size(Eu, 1);
mid = N + (1:Ne)';
Nodes_f = [Nodes; 0.5 * (Nodes(Eu(:,1),:) + Nodes(Eu(:,2),:))];

m12 = mid(ic(1:Nt));
m23 = mid(ic(Nt+1:2*Nt));
m31 = mid(ic(2*Nt+1:end));
P0  = Tri(:,1);  Q0 = Tri(:,2);  R0 = Tri(:,3);
Tri_f = [P0 m12 m31; m12 Q0 m23; m31 m23 R0; m12 m23 m31];

% Exact P1 prolongation operator P : R^N -> R^(N + Ne)
rows = [(1:N)'; mid; mid];
cols = [(1:N)'; Eu(:,1); Eu(:,2)];
vals = [ones(N,1); 0.5*ones(Ne,1); 0.5*ones(Ne,1)];
P    = sparse(rows, cols, vals, N + Ne, N);
end

% -------------------------------------------------------------------------
function m = classify_chassis_entities(Nodes, Tri, chx, chy, vent)
tol = 1e-9;
X = Nodes(:,1);  Y = Nodes(:,2);
inX = X > chx(1) - tol & X < chx(2) + tol;
inY = Y > chy(1) - tol & Y < chy(2) + tol;
onTopBot = inX & (abs(Y - chy(1)) < tol | abs(Y - chy(2)) < tol);
onLeft   = inY & abs(X - chx(1)) < tol;
onRight  = inY & abs(X - chx(2)) < tol & ~(Y > vent(1) + tol & Y < vent(2) - tol);

isD = onTopBot | onLeft | onRight;   % Gamma_D (PEC chassis walls, vent lips included)
N_K = find(isD);
N_U = find(~isD);

% Outer boundary edges Gamma_A (edges belonging to a single triangle)
E = [Tri(:,[1 2]); Tri(:,[2 3]); Tri(:,[3 1])];
[Es, ~, ic] = unique(sort(E, 2), 'rows');
cnt = accumarray(ic, 1);
Edges_A = Es(cnt == 1, :);

m = struct('Nodes', Nodes, 'Tri', Tri, 'N', size(Nodes,1), 'Nt', size(Tri,1), ...
           'N_K', N_K, 'N_U', N_U, 'N1', numel(N_U), 'Edges_A', Edges_A);
end
