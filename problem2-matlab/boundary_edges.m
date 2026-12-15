function Eb = boundary_edges(Tri)
%BOUNDARY_EDGES  Edges that belong to exactly one triangle (the mesh boundary).
E = [Tri(:,[1 2]); Tri(:,[2 3]); Tri(:,[3 1])];
[Es, ~, ic] = unique(sort(E, 2), 'rows');
cnt = accumarray(ic, 1);
Eb = Es(cnt == 1, :);
end
