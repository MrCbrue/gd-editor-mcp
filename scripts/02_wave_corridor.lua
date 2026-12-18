-- Showcase 02: Organic Noise-Sculpted Wave Corridor
-- Uses 2D FBM noise + wave paths to carve an atmospheric crystal cavern wave section

local startX  = (PARAMS and PARAMS.start_x) or 450
local length  = (PARAMS and PARAMS.length) or 2100
local step    = 30
local count   = math.floor(length / step)

gd.seed((PARAMS and PARAMS.seed) or 1337)

local chRock  = gd.alloc_color(1)
local chEdge  = gd.alloc_color(1)
local chGlow  = gd.alloc_color(1)
local grpWall = gd.alloc_group(1, "crystal_wave")

gd.set_color(chRock, {r = 16, g = 20, b = 36, opacity = 1.0, blending = false})
gd.set_color(chEdge, {r = 90, g = 240, b = 255, opacity = 1.0, blending = false})
gd.set_color(chGlow, {r = 70, g = 185, b = 255, opacity = 0.55, blending = true})

-- Wave portal + 2x speed portal at entry
gd.place({id = 660, x = startX - 90, y = 180, z_layer = "T1"})
gd.place({id = 202, x = startX - 45, y = 180, z_layer = "T1"})

local centerline = geom.wave(startX, startX + length, 195, 78, 2.2, count, 0.3)

for i, pt in ipairs(centerline) do
    local n = gd.fbm2d(i * 0.08, 1.5, 3)
    local halfGap = 62 + n * 14
    local topY = pt.y + halfGap
    local botY = pt.y - halfGap

    -- Solid top & bottom rock columns
    for layer = 0, 2 do
        gd.place({
            id = 211, x = pt.x, y = topY + 15 + layer * 30,
            color1 = chRock, z_layer = "B1", z_order = 2,
            groups = {grpWall}
        })
        gd.place({
            id = 211, x = pt.x, y = botY - 15 - layer * 30,
            color1 = chRock, z_layer = "B1", z_order = 2,
            groups = {grpWall}
        })
    end

    -- Glowing crystal edge strips
    gd.place({id = 507, x = pt.x, y = topY, rot = 180, color1 = chEdge, z_layer = "T1", z_order = 4, groups = {grpWall}})
    gd.place({id = 507, x = pt.x, y = botY, rot = 0,   color1 = chEdge, z_layer = "T1", z_order = 4, groups = {grpWall}})

    if i % 3 == 0 then
        gd.place({id = 503, x = pt.x, y = topY, scale = 1.5, color1 = chGlow, z_layer = "B2", no_glow = true, groups = {grpWall}})
        gd.place({id = 503, x = pt.x, y = botY, scale = 1.5, color1 = chGlow, z_layer = "B2", no_glow = true, groups = {grpWall}})
    end
end

print("Built crystal wave corridor (" .. tostring(count) .. " slices) in group " .. tostring(grpWall))
return {group = grpWall, slices = count}
