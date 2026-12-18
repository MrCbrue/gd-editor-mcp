-- Showcase 01: Procedural Cyberpunk Neon Tunnel with BPM Pulse Sync
-- Parameters (optional via PARAMS): start_x, rings, spacing, radius, bpm

local startX  = (PARAMS and PARAMS.start_x) or 420
local rings   = (PARAMS and PARAMS.rings) or 18
local spacing = (PARAMS and PARAMS.spacing) or 95
local radius  = (PARAMS and PARAMS.radius) or 175
local centerY = (PARAMS and PARAMS.center_y) or 195
local bpm     = (PARAMS and PARAMS.bpm) or 132

local chCyan   = gd.alloc_color(1)
local chPink   = gd.alloc_color(1)
local chDark   = gd.alloc_color(1)
local grpTunnel = gd.alloc_group(1, "neon_tunnel")

gd.set_color(1000, {r = 8, g = 10, b = 22}) -- BG dark indigo
gd.set_color(chCyan, {r = 40, g = 235, b = 255, opacity = 0.85, blending = true})
gd.set_color(chPink, {r = 255, g = 55, b = 175, opacity = 0.85, blending = true})
gd.set_color(chDark, {r = 18, g = 22, b = 44, opacity = 1.0, blending = false})

local placed = 0
for rIdx = 0, rings - 1 do
    local rx = startX + rIdx * spacing
    local ch = (rIdx % 2 == 0) and chCyan or chPink
    local pts = geom.polygon(rx, centerY, radius, 8, (rIdx * 7) % 360, 4)

    for _, p in ipairs(pts) do
        -- Neon outline bar
        gd.place({
            id = 507, x = p.x, y = p.y, rot = p.rot,
            scale_x = 1.1, scale_y = 0.8,
            color1 = ch, z_layer = "B2", z_order = 2,
            groups = {grpTunnel}, dont_fade = true, dont_enter = true
        })
        -- Atmospheric radial glow every 2nd vertex
        if placed % 2 == 0 then
            gd.place({
                id = 503, x = p.x, y = p.y, scale = 1.6,
                color1 = ch, z_layer = "B3", z_order = 1,
                groups = {grpTunnel}, no_glow = true, dont_fade = true, dont_enter = true
            })
        end
        placed = placed + 1
    end

    -- Playable floating platform pads down the middle
    gd.place({
        id = 211, x = rx, y = 75 + math.floor(math.sin(rIdx * 0.7) * 2) * 30,
        color1 = chDark, z_layer = "T1", z_order = 1,
        groups = {grpTunnel}
    })
    gd.place({
        id = 507, x = rx, y = 90 + math.floor(math.sin(rIdx * 0.7) * 2) * 30,
        color1 = ch, z_layer = "T1", z_order = 3,
        groups = {grpTunnel}
    })
end

-- Add looping BPM pulse trigger chain alternating Cyan and Pink flashes
local beatSec = 60.0 / bpm
gd.trigger_chain({
    x = startX - 90,
    y = 390,
    loop = true,
    loop_delay = beatSec,
    steps = {
        {type = "pulse", target_channel = chCyan, r = 255, g = 255, b = 255, fade_in = 0.02, hold = 0.05, fade_out = beatSec * 0.8, delay_after = beatSec},
        {type = "pulse", target_channel = chPink, r = 255, g = 230, b = 255, fade_in = 0.02, hold = 0.05, fade_out = beatSec * 0.8, delay_after = beatSec},
    }
})

print(string.format("Built cyberpunk tunnel (%d rings, group %d)", rings, grpTunnel))
return {group = grpTunnel, cyan = chCyan, pink = chPink}
