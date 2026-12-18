-- Showcase 04: 3D Perspective Wireframe Polyhedron Renderer
-- Uses geom.project3d to render a glowing 3D wireframe cube landmark in GD!

local cx   = (PARAMS and PARAMS.x) or 540
local cy   = (PARAMS and PARAMS.y) or 210
local size = (PARAMS and PARAMS.size) or 85
local rx   = (PARAMS and PARAMS.rx) or 28
local ry   = (PARAMS and PARAMS.ry) or 38
local rz   = (PARAMS and PARAMS.rz) or 12

local chEdge = gd.alloc_color(1)
local chNode = gd.alloc_color(1)
local grp3D  = gd.alloc_group(1, "wireframe_3d")

gd.set_color(chEdge, {r = 75, g = 240, b = 255, opacity = 0.9, blending = true})
gd.set_color(chNode, {r = 255, g = 215, b = 60, opacity = 1.0, blending = false})

-- 8 vertices of a unit cube
local verts = {
    {-1,-1,-1}, { 1,-1,-1}, { 1, 1,-1}, {-1, 1,-1},
    {-1,-1, 1}, { 1,-1, 1}, { 1, 1, 1}, {-1, 1, 1},
}
-- 12 edges connecting vertex indices
local edges = {
    {1,2}, {2,3}, {3,4}, {4,1},
    {5,6}, {6,7}, {7,8}, {8,5},
    {1,5}, {2,6}, {3,7}, {4,8},
}

-- Project vertices into 2D screen/editor space
local proj = {}
for i, v in ipairs(verts) do
    local p = geom.project3d(v[1]*size, v[2]*size, v[3]*size, 420, 380, rx, ry, rz)
    proj[i] = {x = cx + p.x, y = cy + p.y, scale = p.scale}
    -- Glowing corner node
    gd.place({
        id = 1764, x = proj[i].x, y = proj[i].y,
        scale = 0.45 * p.scale,
        color1 = chNode, z_layer = "B1", z_order = 6,
        groups = {grp3D}, no_touch = true, dont_fade = true, dont_enter = true
    })
    gd.place({
        id = 503, x = proj[i].x, y = proj[i].y,
        scale = 1.1 * p.scale,
        color1 = chEdge, z_layer = "B2", z_order = 2,
        groups = {grp3D}, no_glow = true, dont_fade = true, dont_enter = true
    })
end

-- Subdivide each projected edge with glowing line segments
for _, e in ipairs(edges) do
    local a, b = proj[e[1]], proj[e[2]]
    local segs = geom.line(a.x, a.y, b.x, b.y, 12)
    for _, s in ipairs(segs) do
        gd.place({
            id = 507, x = s.x, y = s.y, rot = s.rot,
            scale_x = 0.55, scale_y = 0.55,
            color1 = chEdge, z_layer = "B1", z_order = 4,
            groups = {grp3D}, dont_fade = true, dont_enter = true
        })
    end
end

print(string.format("Rendered 3D wireframe cube at (%.0f, %.0f) in group %d", cx, cy, grp3D))
return {group = grp3D, vertices = #verts, edges = #edges}
