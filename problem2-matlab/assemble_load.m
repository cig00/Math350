function b = assemble_load(Nodes, Tri, area, f_handle, Edges_B, h_handle)
%ASSEMBLE_LOAD  b_J = int_Omega f psi_J  (+ int_{Gamma_B} h psi_J ds, optional)
%
%   Domain integral: 3-point edge-midpoint rule (degree 2) on each triangle.
%   Boundary integral: Simpson's rule on each edge (exact for P1 x quadratic data).
%   Used by assemble_fem_2d for the separable source and by verify_mms for the
%   time-dependent manufactured forcing and Robin/absorbing boundary data h_A.
N = size(Nodes, 1);
b = zeros(N, 1);
if ~isempty(f_handle)
    pairs = [1 2 3; 2 3 1];               % edges (1,2), (2,3), (3,1)
    for e = 1:3
        i = Tri(:, pairs(1,e));  j = Tri(:, pairs(2,e));
        xm = 0.5*(Nodes(i,:) + Nodes(j,:));
        w  = (area/3) .* f_handle(xm(:,1), xm(:,2)) * 0.5;   % weight |T|/3, psi = 1/2
        b  = b + accumarray(i, w, [N 1]) + accumarray(j, w, [N 1]);
    end
end
if nargin >= 6 && ~isempty(Edges_B)
    A = Edges_B(:,1);  B = Edges_B(:,2);
    XA = Nodes(A,:);  XB = Nodes(B,:);  Xm = 0.5*(XA + XB);
    L  = sqrt(sum((XB - XA).^2, 2));
    hA = h_handle(XA(:,1), XA(:,2));  hB = h_handle(XB(:,1), XB(:,2));
    hm = h_handle(Xm(:,1), Xm(:,2));
    % Simpson: int_E h psi_A ds = L/6 (h_A*1 + 4*h_m*1/2 + h_B*0)
    b = b + accumarray(A, L/6 .* (hA + 2*hm), [N 1]) + accumarray(B, L/6 .* (hB + 2*hm), [N 1]);
end
end
