function [eL2, eH1] = fem_errors(Nodes, Tri, geo, Uh, uex, dxu, dyu)
%FEM_ERRORS  True errors ||u - u_h||_{L2} and |u - u_h|_{H1} on the mesh.
%   Uses a 6-point degree-4 Dunavant rule on every triangle; u_h is evaluated from its
%   nodal values via barycentric coordinates and grad u_h is constant per triangle.
wA = 0.223381589678011;  aA = 0.445948490915965;
wB = 0.109951743655322;  aB = 0.091576213509771;
L = [aA aA 1-2*aA; aA 1-2*aA aA; 1-2*aA aA aA; aB aB 1-2*aB; aB 1-2*aB aB; 1-2*aB aB aB];
w = [wA wA wA wB wB wB];
X1 = Nodes(Tri(:,1),:);  X2 = Nodes(Tri(:,2),:);  X3 = Nodes(Tri(:,3),:);
U3 = Uh(Tri);
gx = sum(geo.Gx .* U3, 2);  gy = sum(geo.Gy .* U3, 2);
s0 = 0;  s1 = 0;
for q = 1:6
    xq = L(q,1)*X1 + L(q,2)*X2 + L(q,3)*X3;
    uh = U3 * L(q,:)';
    s0 = s0 + w(q) * geo.area .* (uex(xq(:,1),xq(:,2)) - uh).^2;
    s1 = s1 + w(q) * geo.area .* ((dxu(xq(:,1),xq(:,2)) - gx).^2 + (dyu(xq(:,1),xq(:,2)) - gy).^2);
end
eL2 = sqrt(sum(s0));  eH1 = sqrt(sum(s1));
end
