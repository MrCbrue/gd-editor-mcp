-- Showcase 03: Kinetic Mechanical Boss Rig with Orbiting Shield & Trigger Chain
-- Builds a multi-group animated boss locked to player X with looping attack motions

local cx = (PARAMS and PARAMS.x) or 600
local cy = (PARAMS and PARAMS.y) or 210

local grpBody   = gd.alloc_group(1, "boss_body")
local grpPivot  = gd.alloc_group(1, "boss_pivot")
local grpRing   = gd.alloc_group(1, "boss_ring")
local grpEye    = gd.alloc_group(1, "boss_eye")

local chArmor   = gd.alloc_color(1)
local chCore    = gd.alloc_color(1)
local chGlow    = gd.alloc_color(1)

gd.set_color(chArmor, {r = 32, g = 34, b = 48, opacity = 1.0, blending = false})
gd.set_color(chCore,  {r = 255, g = 45, b = 75, opacity = 1.0, blending = false})
gd.set_color(chGlow,  {r = 255, g = 70, b = 95, opacity = 0.75, blending = true})

-- Center pivot anchor object (hidden)
gd.place({
    id = 1764, x = cx, y = cy, scale = 0.2,
    groups = {grpBody, grpPivot}, hide = true, no_touch = true
})

-- Armored octagonal chassis
local hull = geom.polygon(cx, cy, 72, 8, 22.5, 3)
for _, p in ipairs(hull) do
    gd.place({
        id = 211, x = p.x, y = p.y, rot = p.rot,
        scale_x = 0.9, scale_y = 0.55,
        color1 = chArmor, z_layer = "T2", z_order = 2,
        groups = {grpBody}, no_touch = true
    })
end

-- Glowing Crimson Eye Core
gd.place({id = 1764, x = cx, y = cy, scale = 2.4, color1 = chCore, z_layer = "T2", z_order = 5, groups = {grpBody, grpEye}, no_touch = true})
gd.place({id = 503,  x = cx, y = cy, scale = 4.2, color1 = chGlow, z_layer = "T2", z_order = 4, groups = {grpBody, grpEye}, no_glow = true})

-- Orbiting Sawblade Shield Ring (6 blades around pivot)
local shield = geom.circle(cx, cy, 118, 6)
for _, p in ipairs(shield) do
    gd.place({
        id = 1705, x = p.x, y = p.y, scale = 0.85,
        color1 = chCore, z_layer = "T2", z_order = 3,
        groups = {grpBody, grpRing}
    })
    gd.place({
        id = 503, x = p.x, y = p.y, scale = 1.4,
        color1 = chGlow, z_layer = "T1", z_order = 1,
        groups = {grpBody, grpRing}, no_glow = true
    })
end

-- Continuous rotation of the orbiting shield ring around the boss pivot
gd.trigger("rotate", {
    x = cx - 240, y = 360,
    target_group = grpRing,
    center_group = grpPivot,
    degrees = 0,
    times_360 = 12,
    duration = 18.0,
    easing = "none"
})

-- Looping sinusoidal bob + eye pulse attack pattern via trigger chain
gd.trigger_chain({
    x = cx - 240,
    y = 420,
    loop = true,
    loop_delay = 0.8,
    steps = {
        {
            delay_after = 0.9,
            triggers = {
                {type = "move", target_group = grpBody, dx = 0, dy = 60, duration = 0.85, easing = "sine_in_out"},
                {type = "pulse", target_group = grpEye, r = 255, g = 255, b = 120, fade_in = 0.1, hold = 0.2, fade_out = 0.4},
            }
        },
        {
            delay_after = 0.9,
            triggers = {
                {type = "move", target_group = grpBody, dx = 0, dy = -60, duration = 0.85, easing = "sine_in_out"},
                {type = "shake", strength = 2.0, interval = 0.04, duration = 0.3},
            }
        },
    }
})

print(string.format("Built animated boss rig: body=%d, pivot=%d, ring=%d", grpBody, grpPivot, grpRing))
return {body_group = grpBody, pivot_group = grpPivot, ring_group = grpRing}
