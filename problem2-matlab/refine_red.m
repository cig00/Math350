function [Nodes, Tri] = refine_red(Nodes, Tri)
%REFINE_RED  Uniform "red" midpoint refinement: each triangle -> 4 similar triangles.
%   A new node is inserted at the midpoint of every edge (shared edges get one node),
%   so the refined mesh stays conformal and counter-clockwise. Halves h exactly.
N = size(Nodes, 1);
E = [Tri(:,[1 2]); Tri(:,[2 3]); Tri(:,[3 1])];
[Eu, ~, ic] = unique(sort(E, 2), 'rows');
mid = N + (1:size(Eu,1))';
Nodes = [Nodes; 0.5*(Nodes(Eu(:,1),:) + Nodes(Eu(:,2),:))];
Nt = size(Tri, 1);
m12 = mid(ic(1:Nt));  m23 = mid(ic(Nt+1:2*Nt));  m31 = mid(ic(2*Nt+1:end));
P = Tri(:,1);  Q = Tri(:,2);  R = Tri(:,3);
Tri = [P m12 m31; m12 Q m23; m31 m23 R; m12 m23 m31];
end
