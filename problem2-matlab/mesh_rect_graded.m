function [Nodes, Tri] = mesh_rect_graded(xs, ys)
%MESH_RECT_GRADED  Conformal triangulation of the tensor grid xs x ys.
%   Each grid cell is split into two counter-clockwise triangles; the diagonal
%   direction alternates in a checkerboard ("union-jack") pattern so the mesh has no
%   preferred direction. Non-uniform xs, ys give local refinement, and every grid
%   line becomes a chain of mesh edges, so straight PEC walls on grid lines are
%   resolved exactly (conformal to Gamma_D).
xs = xs(:)';  ys = ys(:)';
nx = numel(xs);  ny = numel(ys);
[X, Y] = meshgrid(xs, ys);                 % ny x nx
Nodes = [X(:), Y(:)];
id = @(i,j) (i-1)*ny + j;                  % column-major: i = x index, j = y index
[I, J] = meshgrid(1:nx-1, 1:ny-1);
I = I(:);  J = J(:);
n1 = id(I, J);  n2 = id(I+1, J);  n3 = id(I+1, J+1);  n4 = id(I, J+1);
flip = mod(I + J, 2) == 0;
T1 = [n1 n2 n3; n1 n3 n4];                 % diagonal n1-n3
T2 = [n1 n2 n4; n2 n3 n4];                 % diagonal n2-n4
m = numel(I);
Tri = zeros(2*m, 3);
Tri(1:2:end, :) = T1(1:m, :);   Tri(2:2:end, :) = T1(m+1:end, :);
alt1 = T2(1:m, :);  alt2 = T2(m+1:end, :);
idx = find(flip);
Tri(2*idx-1, :) = alt1(idx, :);  Tri(2*idx, :) = alt2(idx, :);
end
