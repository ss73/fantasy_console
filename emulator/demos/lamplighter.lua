-- lamplighter.lua - an original puzzle platformer for the Lua personality.
-- title: Lamplighter
-- art: 12C00 3400
-- bytecode: yes
--
-- The tower's sconces have gone out. Light every sconce in a room and its door
-- opens. Light does more than show the way: glowglass is solid only inside
-- light, shadowstone only in the dark, so every sconce you light changes the
-- room for good, and the order matters. A lamp carries light wherever you take
-- it; crates weigh down plates that open gates; springs throw you up when you
-- land on them; ladders, vines (slide down them, jump off them) and planks
-- join the floors.
--
-- Crates are too heavy for planks: they fall straight through.
--
-- Pad: left/right walk, up/down climb, B jumps, A picks up or puts down the
-- lamp, Y shows the room's hint, Select restarts the room, Start starts.
-- Keyboard: arrows, Z jumps, X lamp, A hint, Right Shift restart, Return start.
--
-- What it shows of the hardware:
-- - layer 1 as a 16x16 tile layer with its own palette bank (set up with poke),
--   over layer 0, the Lua helpers' bitmap, which draws the backdrop, the pools
--   of light, effects and the status bar;
-- - the display list changing the backdrop colour every 4 lines (a sky
--   gradient that costs no CPU);
-- - palette lighting: each lit sconce warms the tiles, crates and sky by
--   rewriting palette entries;
-- - hardware sprites, some drawn with the tiles' palette bank, and the
--   4-voice sound chip for music and effects.

local T = 16                    -- tile size
local COLS, ROWS = 20, 14       -- a room fills the screen below the status bar
local TOP = 16                  -- status bar height

-- VRAM: the helpers use $00000-$12BFF for the two bitmaps and $14000 up for
-- sprite graphics; the tile layer's tiles fit just below the sprite graphics
local TILES = 0x12C00           -- up to 40 tiles of 16x16 at 4 bpp
local MAP   = 0x1E000           -- layer 1 map: 32x32 cells, 2 bytes each
local DLIST = 0x1F800           -- display list
local SKY, BANDS = 64, 60       -- palette 64-123: one backdrop colour per 4 lines

-- movement, in pixels and frames
local RUN, ACC, DEC, AIR_ACC, AIR_DEC = 1.5, 0.5, 0.6, 0.3, 0.2
local G_UP, G_DOWN, MAXFALL = 0.3, 0.35, 4.0
local JUMP, JUMP_CUT = -5.0, -2.0
local SPRING = -7.8
-- vines: slide down them slowly; a jump while touching one (or just after
-- letting go, or just before arriving) throws you up and away
local SLIDE, WJUMP_X, WJUMP_Y, WLOCK, WALL_GRACE = 1.0, 1.8, -4.8, 6, 6
local CLIMB, PUSH = 1.3, 0.75
local COYOTE, BUFFER = 5, 6
local R_SCONCE, R_LAMP = 64, 48     -- light radii

-- ===================================================================== rooms
-- The rooms live in demos/lamplighter.levels (the cart asset "levels"; its
-- header lists the cell codes). It is loaded into spare VRAM at start-up and
-- each room is read from there when it starts, so the level data takes no
-- room in the Lua heap or the 64 KB code chunk.
local LEVELS = 0x16000           -- free VRAM between the sprite graphics and the map
local level_size, level_at = 0, {}

local function level_line(a)     -- one line of the levels file at VRAM address a
  local t = {}
  while a < LEVELS + level_size do
    local b = vpeek(a)
    a = a + 1
    if b == 10 then break end
    if b ~= 13 then t[#t + 1] = b end
  end
  return string.char(table.unpack(t)), a
end

local function load_levels()
  level_size = vload("levels", LEVELS)
  local a = LEVELS
  while a < LEVELS + level_size do
    local line, nxt = level_line(a)
    if line:sub(1, 5) == "room|" then level_at[#level_at + 1] = a end
    a = nxt
  end
end

local function room_def(i)
  if #level_at == 0 then load_levels() end
  local head, a = level_line(level_at[i])
  local name, hint, plan = head:match("^room|([^|]*)|([^|]*)|?(.*)$")
  local def = { name = name, hint = hint, plan = plan, map = {} }
  for r = 1, 14 do def.map[r], a = level_line(a) end
  return def
end

local function room_name(i)
  if #level_at == 0 then load_levels() end
  return (level_line(level_at[i])):match("^room|([^|]*)")
end

local function room_count()
  if #level_at == 0 then load_levels() end
  return #level_at
end

local ROOM                       -- the current room's definition

-- ==================================================================== palette
-- bank 0 (colours 1-15): sprites, effects and the status bar; 11, 9 and 10
-- are the pools of light (outer to inner), and 12 and 14 the backdrop, which
-- follows the room's light
local SPR_RGB = {
  [1] = 0x1b1626, [2] = 0x3d2f6b, [3] = 0xc0483e, [4] = 0xf08a4a, [5] = 0xffd36b,
  [6] = 0xf6cfa6, [7] = 0xfff6e0, [8] = 0x3b4f9a, [9] = 0x8e5e40, [10] = 0xb88452,
  [11] = 0x6a4436, [13] = 0x9db0c2, [15] = 0xff9e3d,
}
local BG_RGB = { [12] = 0x2c2640, [14] = 0x221d33 }
-- bank 1 (colours 17-31): tiles, crates and plates
local TILE_RGB = {
  0x141018, 0x3a3346, 0x5a4f6a, 0x8a7d9c, 0x2a2433,     -- 1 outline, 2-4 stone, 5 mortar
  0x5b3a29, 0x8a5a3a, 0xc08a55,                         -- 6-8 wood
  0x4a4a58, 0xa8a8bc,                                   -- 9 A metal
  0xfff0b8, 0x4f8a6f, 0xf0a840, 0x3a2452, 0xd04a3a,     -- B glow light, C moss, D glow, E shadow, F spring
}
-- bank 2 (colours 33-47): the same tiles in the blue circuit's colours
local TILE_RGB2 = {}
for i, v in ipairs(TILE_RGB) do TILE_RGB2[i] = v end
TILE_RGB2[10], TILE_RGB2[15] = 0xa8c8f0, 0x3a7ad8
local SKY_DARK_TOP, SKY_DARK_BOT = 0x07060f, 0x1c1430
local SKY_LIT_TOP, SKY_LIT_BOT = 0x2b2150, 0xd8803c

local function rgb(v) return (v >> 16) & 255, (v >> 8) & 255, v & 255 end
local function clamp8(v) v = math.floor(v + 0.5); return v < 0 and 0 or v > 255 and 255 or v end
local function lerp(a, b, t) return a + (b - a) * t end

-- light 0..1: dark rooms are dim and blue, lit ones warm; fade multiplies all
local function lit_colour(i, v, light, fade)
  local r, g, b = rgb(v)
  local k = (0.3 + 0.7 * light) * fade
  pal(i, clamp8(r * k * (0.85 + 0.2 * light)), clamp8(g * k * (0.9 + 0.1 * light)),
      clamp8(b * k * (1.2 - 0.25 * light)))
end

local function apply_palette(light, fade)
  for i, v in pairs(SPR_RGB) do
    local r, g, b = rgb(v)
    pal(i, clamp8(r * fade), clamp8(g * fade), clamp8(b * fade))
  end
  for i, v in pairs(BG_RGB) do lit_colour(i, v, light, fade) end
  for bank, set in ipairs({ TILE_RGB, TILE_RGB2 }) do
    for i, v in ipairs(set) do
      if i == 11 or i == 12 or i == 13 or i == 15 then  -- glass, vines and circuits stay bright
        local r, g, b = rgb(v)
        pal(bank * 16 + i, clamp8(r * fade), clamp8(g * fade), clamp8(b * fade))
      else
        lit_colour(bank * 16 + i, v, light, fade)
      end
    end
  end
  local tr0, tg0, tb0 = rgb(SKY_DARK_TOP); local br0, bg0, bb0 = rgb(SKY_DARK_BOT)
  local tr1, tg1, tb1 = rgb(SKY_LIT_TOP); local br1, bg1, bb1 = rgb(SKY_LIT_BOT)
  for i = 0, BANDS - 1 do
    local t = i / (BANDS - 1)
    t = t * t                                   -- most of the warmth near the floor
    local r = lerp(lerp(tr0, br0, t), lerp(tr1, br1, t), light)
    local g = lerp(lerp(tg0, bg0, t), lerp(tg1, bg1, t), light)
    local b = lerp(lerp(tb0, bb0, t), lerp(tb1, bb1, t), light)
    pal(SKY + i, clamp8(r * fade), clamp8(g * fade), clamp8(b * fade))
  end
end

-- ===================================================================== graphics
-- The tiles and sprites are drawn by code (between ART BEGIN and ART END), but
-- only when the cart is built: the build runs this file once in the emulator,
-- keeps VRAM $12C00-$15FFF as the cart asset "art" and leaves that code out of
-- the cart, whose init() loads the asset instead (see the Makefile). What the
-- game itself needs of it is here, before ART BEGIN.
local function hash(x, y, s) return ((x * 73856093) ~ (y * 19349663) ~ (s * 83492791)) % 100 end

-- tile numbers on layer 1
local TL = { empty = 0, top = 1, brick = 2, brick2 = 3, plank = 4, ladder = 5, plate = 6, plate_down = 7,
             gate = 8, gate_open = 9, glass = 10, glass_off = 11, shadow = 12, shadow_off = 13,
             spring = 14, spring_sq = 15, window = 16, chain = 17, bar = 18, bar_open = 19, vine = 20 }

-- sprites: bank 0 digits 1 outline, 2 cap and belt, 3 coat, 4 cap band and
-- pompom, 5 scarf, 6 skin, 8 trousers, D boots, F flame, C dark glass; the
-- crate uses bank 1
local SP = { sconce_off = 0, sconce_on1 = 1, sconce_on2 = 2, door = 3, door_open = 4,
             lamp1 = 5, lamp2 = 6, crate = 7 }
local PL = {}                    -- player frames: name -> sprite tile (and .hand anchors)
local PL_BASE = 16

-- name = {head, arms, legs, body dy, lean dx, scarf tail, head dy}
local FRAMES = {
  idle = { "side", "down", "stand" },
  breath = { "side", "down", "stand", 0, 0, nil, 1 },
  blink = { "side_blink", "down", "stand" },
  look = { "front", "both", "stand" },
  look_blink = { "front_blink", "both", "stand" },
  walk1 = { "side", "back", "walk1", 0, 0, 1, 1 },
  walk2 = { "side", "down", "walk2", 0, 0, 2 },
  walk3 = { "side", "down", "walk3", 0, 0, 1 },
  walk4 = { "side", "fwd", "walk4", 0, 0, 2, 1 },
  walk5 = { "side", "down", "walk5", 0, 0, 1 },
  walk6 = { "side", "down", "walk6", 0, 0, 2 },
  push1 = { "side", "push", "push1", 0, 1 },
  push2 = { "side", "push", "push2", 0, 1 },
  rise = { "side", "up", "rise", 0, 0, 2 },
  apex = { "side", "flail", "apex", 0, 0, 1 },
  slide = { "side", "push", "walk2", 0, 0, 2 },
  fall = { "side", "flail", "fall", 0, 0, 2 },
  land = { "side", "down", "land", 1 },
  climb1 = { "back", "climb1", "climb1" },
  climb2 = { "back", "climb2", "climb2" },
}
-- with the lamp: the same poses with the lamp held out in front
local HOLD = { slide = 1, idle = 1, breath = 1, blink = 1, walk1 = 1, walk2 = 1, walk3 = 1, walk4 = 1, walk5 = 1,
               walk6 = 1, push1 = 1, push2 = 1, rise = 1, apex = 1, fall = 1, land = 1 }

-- The player's frames in a fixed order: PL[name] gets the frame's sprite tile and where its hand
-- is, for hanging the lamp on it; fn(tile, frame, arms), if given, draws it (the art build)
local function player_frames(fn)
  local names = {}
  for name in pairs(FRAMES) do names[#names + 1] = name end
  table.sort(names)
  local n = PL_BASE
  for _, name in ipairs(names) do
    local f = FRAMES[name]
    for lamp = 0, HOLD[name] and 1 or 0 do
      local arms = lamp == 1 and "hold" or f[2]
      local dx, dy = f[5] or 0, f[4] or 0
      local hx, hy = 12 + dx, 11 + dy
      if arms == "hold" then hx, hy = 13 + dx, 10 + dy end
      PL[lamp == 1 and name .. "_lamp" or name] = { t = n, hx = hx, hy = hy }
      if fn then fn(n, f, arms) end
      n = n + 1
    end
  end
end

-- ART BEGIN
local function hexv(ch)
  if ch == "." then return 0 end
  return tonumber(ch, 16) or 0
end

local function tiledef(t, rows)
  local base = TILES + t * 128
  for y = 0, 15 do
    local row = rows[y + 1]
    for x = 0, 15, 2 do
      vpoke(base + y * 8 + x // 2, hexv(row:sub(x + 1, x + 1)) * 16 + hexv(row:sub(x + 2, x + 2)))
    end
  end
end

local function grid(fn)
  local rows = {}
  for y = 0, 15 do
    local s = {}
    for x = 0, 15 do s[#s + 1] = fn(x, y) or "." end
    rows[#rows + 1] = table.concat(s)
  end
  return rows
end

-- tiles use bank 1 digits: 1 outline, 2-4 stone, 5 mortar, 6-8 wood, 9 A metal,
-- B D glow, C moss, E shadow, F spring
local function brick(seed, top, cracked)
  return grid(function(x, y)
    local by, bx = y % 8, (x + (y < 8 and 0 or 8)) % 16
    local c
    if by == 7 or bx == 15 then c = "5"
    elseif by == 0 or bx == 0 then c = "4"
    elseif by == 6 or bx == 14 then c = "2"
    else
      local n = hash(x, y, seed)
      c = n < 9 and "2" or n > 94 and "4" or "3"
    end
    if cracked and ((x == 4 and y >= 2 and y <= 5) or (x == 5 and y >= 5 and y <= 6) or
                    (x == 11 and y >= 9 and y <= 12) or (x == 10 and y == 13)) then c = "2" end
    if top then
      if y == 0 or (y == 1 and hash(x, 0, seed) < 75) or (y == 2 and hash(x, 1, seed) < 30) then c = "C" end
      if y == 3 and hash(x, 2, seed) < 12 then c = "C" end
    end
    return c
  end)
end

-- stone grown over with vines: the walls you can jump off
local function vines()
  return grid(function(x, y)
    for _, vx in ipairs({ 3, 11 }) do
      local wx = vx + ((y // 4 + vx) % 2)
      if x == wx or x == wx + 1 then return "C" end
      if (x == wx - 1 or x == wx + 2) and hash(x, y, vx) < 35 then return "C" end
      if (x == wx - 2 or x == wx + 3) and hash(x, y, vx + 5) < 12 then return "C" end
    end
    local by, bx = y % 8, (x + (y < 8 and 0 or 8)) % 16
    if by == 7 or bx == 15 then return "5" end
    return hash(x, y, 4) < 25 and "5" or "2"
  end)
end

local function plank()
  return grid(function(x, y)
    if y == 0 then return "8" end
    if y <= 3 then return hash(x, y, 9) < 15 and "6" or "7" end
    if y == 4 then return "6" end
    if y == 5 then return "1" end
    if (x == 2 or x == 13) and y <= 9 then return "9" end
    if (x == 3 and y == 6) or (x == 12 and y == 6) then return "9" end
  end)
end

local function ladder()
  return grid(function(x, y)
    if x == 2 or x == 13 then return "7" end
    if x == 3 or x == 12 then return "6" end
    if (y % 8 == 2) and x > 3 and x < 12 then return "8" end
    if (y % 8 == 3) and x > 3 and x < 12 then return "6" end
  end)
end

local function plate(down)
  local top = down and 13 or 11
  return grid(function(x, y)
    if y >= 14 then return (x >= 1 and x <= 14) and "9" or nil end
    if y >= top and x >= 2 and x <= 13 then
      if y == top then return "A" end
      return (x == 2 or x == 13) and "9" or "F"
    end
  end)
end

local function gate(open)
  return grid(function(x, y)
    local bar = x % 5 == 2
    if open then
      if bar and (y <= 1 or y >= 14) then return "9" end
      return nil
    end
    if bar then return (y % 6 == 0) and "B" or "A" end
    if x % 5 == 3 then return "1" end
    if y == 2 or y == 13 then return "F" end
  end)
end

-- a bar: the inverse of a gate, closed while its plate is down
local function bar(open)
  return grid(function(x, y)
    local edge = x <= 1 or x >= 14
    if open then
      if edge and (y % 4 == 0) then return "F" end
      return nil
    end
    if edge then return (x == 0 or x == 15) and "1" or "F" end
    if (x + y) % 6 == 0 then return "A" end
    if (x + y) % 6 == 1 then return "1" end
    return "9"
  end)
end

local function glowglass(solid)
  return grid(function(x, y)
    local edge = x == 0 or y == 0 or x == 15 or y == 15
    if solid then
      if edge then return "8" end
      if (x + y) % 7 == 0 or (x == 3 and y == 3) or (x == 4 and y == 3) or (x == 3 and y == 4) then return "B" end
      return "D"
    end
    if edge and (x + y) % 3 == 0 then return "D" end
  end)
end

local function shadowstone(solid)
  return grid(function(x, y)
    if solid then
      if x == 0 or y == 0 or x == 15 or y == 15 then return "1" end
      local n = hash(x, y, 21)
      if n < 12 then return "1" end
      if n > 90 then return "2" end
      return "E"
    end
    if hash(x, y, 22) < 5 then return "E" end
  end)
end

local function window()
  -- an arched window: light stone frame and sill, dark night glass with leading
  local function arch(x, y, x0, x1, y0, y1)
    if x < x0 or x > x1 or y < y0 or y > y1 then return false end
    local r = (x1 - x0 + 1) / 2
    local cy = y0 + r
    if y < cy then
      local dx = x - (x0 + x1) / 2
      return dx * dx + (y - cy) * (y - cy) <= r * r + 1
    end
    return true
  end
  return grid(function(x, y)
    if y == 14 then return (x >= 1 and x <= 14) and "4" or nil end
    if y == 15 then return (x >= 2 and x <= 13) and "2" or nil end
    if arch(x, y, 4, 11, 3, 13) then
      if x == 7 or x == 8 or y == 9 then return "9" end
      if (x == 5 and y == 5) or (x == 10 and y == 11) or (x == 6 and y == 12) then return "A" end
      return "1"
    end
    if arch(x, y, 2, 13, 1, 13) then return (x <= 3 or y <= 3) and "4" or "3" end
  end)
end

local function chain()
  return grid(function(x, y)
    local m = y % 8
    if m < 5 then
      if (x == 6 or x == 9) and m >= 1 and m <= 3 then return "A" end
      if (x == 7 or x == 8) and (m == 0 or m == 4) then return "A" end
    elseif x == 7 or x == 8 then return "9" end
  end)
end

local function spring(squashed)
  local pad = squashed and 11 or 8
  return grid(function(x, y)
    if y >= 14 then return (y == 14) and "A" or "9" end
    if x < 2 or x > 13 or y < pad then return nil end
    if y == pad then return "F" end
    if y == pad + 1 then return "1" end
    if x >= 4 and x <= 11 then return ((y - pad) % 2 == 0) and "A" or (x == 4 or x == 11) and "9" or nil end
  end)
end

local function make_tiles()
  tiledef(TL.empty, grid(function() end))
  tiledef(TL.top, brick(1, true))
  tiledef(TL.brick, brick(2))
  tiledef(TL.brick2, brick(3, false, true))
  tiledef(TL.plank, plank())
  tiledef(TL.ladder, ladder())
  tiledef(TL.plate, plate(false))
  tiledef(TL.plate_down, plate(true))
  tiledef(TL.gate, gate(false))
  tiledef(TL.gate_open, gate(true))
  tiledef(TL.glass, glowglass(true))
  tiledef(TL.glass_off, glowglass(false))
  tiledef(TL.shadow, shadowstone(true))
  tiledef(TL.shadow_off, shadowstone(false))
  tiledef(TL.spring, spring(false))
  tiledef(TL.spring_sq, spring(true))
  tiledef(TL.window, window())
  tiledef(TL.chain, chain())
  tiledef(TL.bar, bar(false))
  tiledef(TL.bar_open, bar(true))
  tiledef(TL.vine, vines())
end

-- The lamplighter is put together from parts (fill colours only) and then
-- given a one-pixel outline, so every pose shares the same head, coat and boots.
-- Heads cover rows 1-8, the body rows 9-12, arms rows 7-11, legs end on row 14.
local HEADS = {
  side = { "......2222......", "....4222222.....", "....22222222....", "....4444444422..",
           "....66666666....", "....66666616....", "....666666166...", ".....666666....." },
  side_blink = { "......2222......", "....4222222.....", "....22222222....", "....4444444422..",
                 "....66666666....", "....66666666....", "....666661166...", ".....666666....." },
  front = { "......2222......", ".....222222.....", "....22222222....", "....44444444....",
            "....66666666....", "....66166166....", "....66166166....", ".....666666....." },
  front_blink = { "......2222......", ".....222222.....", "....22222222....", "....44444444....",
                  "....66666666....", "....66666666....", "....61166116....", ".....666666....." },
  back = { "......2222......", ".....222222.....", "....22222222....", "....44444444....",
           "....22222222....", "....22222222....", "....62222226....", ".....666666....." },
}
local BODY = { ".....555555.....", ".....333333.....", "....33333433....", ".....222222....." }
local TAILS = {                  -- the scarf's loose end, flapping behind
  { "....5...........", "................" },
  { "....55..........", "................" },
}
local E = "................"
local ARMS = {                   -- rows 7-11
  down  = { E, E, E, E, "...........6...." },
  fwd   = { E, E, E, "............3...", "............6..." },
  back  = { E, E, E, "...3............", "...6............" },
  push  = { E, E, E, "............336.", E },
  hold  = { E, E, E, "............36..", E },
  up    = { E, "............6...", "............3...", E, E },
  flail = { E, "...6........6...", "...3........3...", E, E },
  both  = { E, E, E, E, "...6........6..." },
  climb1 = { "...6............", "...3............", E, "............3...", "............6..." },
  climb2 = { "............6...", "............3...", E, "...3............", "...6............" },
}
local LEGS = {
  stand = { ".....88..88.....", ".....22..22....." },
  walk1 = { "....22....88....", "...22.....22...." },
  walk2 = { ".....22..88.....", "....22...22....." },
  walk3 = { "......2288......", "......2222......" },
  walk4 = { "....88....22....", "...22.....22...." },
  walk5 = { ".....88..22.....", "....22...22....." },
  walk6 = { "......8822......", "......2222......" },
  rise  = { "......8822......", "......2222......" },
  apex  = { ".....888222.....", ".....22...22...." },
  fall  = { "....88....22....", "...22......22..." },
  land  = { "....222..222...." },
  push1 = { "..88....88......", ".22.....22......" },
  push2 = { "...88..88.......", "..22...22......." },
  climb1 = { "..........88....", ".....88...22....", ".....22........." },
  climb2 = { ".....88.........", ".....22...88....", "..........22...." },
}

local function compose(layers)
  local px = {}
  for y = 0, 15 do px[y] = {} for x = 0, 15 do px[y][x] = "." end end
  for _, l in ipairs(layers) do
    local rows, y0, dx = l[1], l[2], l[3] or 0
    for i, row in ipairs(rows) do
      local y = y0 + i - 1
      for x = 0, 15 do
        local ch, xx = row:sub(x + 1, x + 1), x + dx
        if ch ~= "." and y >= 0 and y <= 15 and xx >= 0 and xx <= 15 then px[y][xx] = ch end
      end
    end
  end
  local rows = {}
  for y = 0, 15 do
    local t = {}
    for x = 0, 15 do
      local ch = px[y][x]
      if ch == "." then
        for _, d in ipairs({ { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }) do
          local yy, xx = y + d[2], x + d[1]
          if yy >= 0 and yy <= 15 and xx >= 0 and xx <= 15 and px[yy][xx] ~= "." then ch = "1"; break end
        end
      end
      t[#t + 1] = ch
    end
    rows[#rows + 1] = table.concat(t)
  end
  return rows
end

local function make_player()
  player_frames(function(n, f, arms)
    local dy, dx, tail, hy = f[4] or 0, f[5] or 0, f[6], f[7] or 0
    local layers = {}
    if tail then layers[#layers + 1] = { TAILS[tail], 9 + dy, dx } end
    layers[#layers + 1] = { LEGS[f[3]], 15 - #LEGS[f[3]] }
    layers[#layers + 1] = { BODY, 9 + dy, dx }
    layers[#layers + 1] = { HEADS[f[1]], 1 + dy + hy, dx }
    layers[#layers + 1] = { ARMS[arms], 7 + dy, dx }
    sprdef(n, compose(layers))
  end)
end

local function make_sprites()
  make_player()
  local function sconce(glass)
    local t = { "................", "................", "................", ".....111111.....",
                "....1DDDDDD1....", "....11111111...." }
    for _, r in ipairs(glass) do t[#t + 1] = r end
    for _, r in ipairs({ "....11111111....", ".....1DDDD1.....", "......1DD1......", "......1DD1......",
                         "....11111111...." }) do t[#t + 1] = r end
    return t
  end
  sprdef(SP.sconce_off, sconce {
    "....1CCCCCC1....", "....1CC1CCC1....", "....1CCCCCC1....", "....1C1CCCC1....", "....1CCCCCC1....",
  })
  sprdef(SP.sconce_on1, sconce {
    "....1F5555F1....", "....15577551....", "....15777751....", "....1F5775F1....", "....1FF55FF1....",
  })
  sprdef(SP.sconce_on2, sconce {
    "....1F5555F1....", "....15775551....", "....15777551....", "....1F5575F1....", "....1FF5FFF1....",
  })
  local function lamp(a)
    return {
      "................", "................", "................", "................",
      "................", "................", "......1111......", ".....1DDDD1.....",
      ".....111111.....", ".....1" .. (a and "5775" or "5755") .. "1.....",
      ".....1" .. (a and "F55F" or "F5FF") .. "1.....",
      ".....1FFFF1.....", ".....111111.....", "......1DD1......", "................", "................",
    }
  end
  sprdef(SP.lamp1, lamp(true))
  sprdef(SP.lamp2, lamp(false))
  -- the crate is drawn with bank 1 (wood 6-8, outline 1, metal A)
  sprdef(SP.crate, grid(function(x, y)
    if x == 0 or y == 0 or x == 15 or y == 15 then return "1" end
    if x == 1 or y == 1 or x == 14 or y == 14 then return "6" end
    if (x == 2 or x == 13) and (y == 2 or y == 13) then return "A" end
    if x == y or x == 15 - y or x == y + 1 or x == 16 - y then return "8" end
    return (y % 4 == 0) and "6" or "7"
  end))
  local function door(open)
    return grid(function(x, y)
      local dx = x - 7.5
      local inside = x >= 2 and x <= 13 and y >= 1
      if y < 6 then inside = inside and (dx * dx + (y - 6) * (y - 6) * 1.4 <= 36) end
      if not inside then return nil end
      local edge = x == 2 or x == 13
      if y < 6 then
        local n = math.abs(dx) + 1
        edge = edge or (n * n + (y - 7) * (y - 7) * 1.4 > 36)
      end
      if edge then return open and "4" or "1" end
      if open then
        if y >= 12 then return hash(x, y, 4) < 40 and "5" or "F" end
        if y >= 9 then return hash(x, y, 3) < 15 and "F" or "1" end
        return "1"
      end
      if x == 10 and (y == 8 or y == 9) then return "5" end
      return (y == 5 or y == 11) and "1" or (x % 3 == 1) and "3" or "4"
    end)
  end
  sprdef(SP.door, door(false))
  sprdef(SP.door_open, door(true))
end

local function make_art()
  make_tiles()
  collectgarbage()
  make_sprites()
  collectgarbage()
end
-- ART END

-- ================================================================ big letters
-- the console font, read back from the bitmap after text() draws it, then
-- drawn scaled with rect() as runs of pixels
local big = {}
local function make_big(str)
  rect(0, 0, 320, 8, 0)
  text(str, 0, 0, 15)
  local rows = {}
  for y = 0, 7 do
    local runs, start = {}, nil
    for x = 0, #str * 8 do
      local on = false
      if x < #str * 8 then
        local b = vpeek(0x09600 + y * 160 + x // 2)       -- init draws into buffer 1
        on = ((x % 2 == 0) and (b >> 4) or (b & 15)) == 15
      end
      if on and not start then start = x end
      if not on and start then runs[#runs + 1] = string.char(start, x - start); start = nil end
    end
    rows[y] = table.concat(runs)        -- two bytes per run: start, length
  end
  rect(0, 0, 320, 8, 0)
  big[str] = rows
end

local function draw_big(str, x, y, s, col, shadow)
  local g = big[str]
  for pass = shadow and 1 or 2, 2 do
    local ox, oy, c = x, y, col
    if pass == 1 then ox, oy, c = x + s, y + s, shadow end
    for ry = 0, 7 do
      local runs = g[ry]
      for i = 1, #runs, 2 do
        rect(ox + runs:byte(i) * s, oy + ry * s, runs:byte(i + 1) * s, s, c)
      end
    end
  end
end

-- ======================================================================= sound
local SIM = SIM                  -- set by the solver: no sound, effects or tiles
local events = {}                -- {frame_due, fn}
local now = 0
local function later(frames, fn) events[#events + 1] = { now + frames, fn } end

local function note_hz(n) return 440 * 2 ^ ((n - 69) / 12) end
local function tones(voice, wave, notes, gap, vol, ad, sr)
  for i, n in ipairs(notes) do
    later((i - 1) * gap, function() sound(voice, note_hz(n), wave, vol, ad, sr) end)
  end
end

local function sfx(kind)
  if SIM then return end
  if kind == "jump" then sound(3, 392, "pulse", 14, 0x01, 0x03)
  elseif kind == "land" then sound(3, 120, "noise", 10, 0x01, 0x02)
  elseif kind == "spring" then tones(3, "triangle", { 55, 62, 67, 74 }, 2, 40, 0x01, 0x04)
  elseif kind == "light" then tones(3, "triangle", { 81, 88 }, 5, 40, 0x01, 0x08)
  elseif kind == "open" then tones(3, "triangle", { 72, 76, 79, 84 }, 5, 40, 0x01, 0x07)
  elseif kind == "pickup" then tones(3, "triangle", { 74, 79 }, 3, 34, 0x01, 0x04)
  elseif kind == "drop" then tones(3, "triangle", { 79, 74 }, 3, 30, 0x01, 0x04)
  elseif kind == "push" then sound(3, 70, "noise", 8, 0x01, 0x02)
  elseif kind == "gate" then tones(3, "saw", { 43, 50 }, 4, 26, 0x01, 0x05)
  elseif kind == "glass" then sound(3, 1568, "triangle", 18, 0x01, 0x04)
  elseif kind == "melt" then sound(3, 300, "noise", 14, 0x03, 0x05)
  elseif kind == "restart" then tones(3, "triangle", { 72, 67, 60 }, 3, 30, 0x01, 0x04)
  elseif kind == "door" then tones(3, "pulse", { 67, 72, 76, 79, 84, 88 }, 3, 24, 0x01, 0x05)
  elseif kind == "start" then tones(3, "triangle", { 60, 64, 67, 72 }, 4, 36, 0x01, 0x06)
  end
end

-- a quiet loop: a triangle bass and soft arpeggio, and a slow pulse melody
-- every other time round (voices 0-2; effects use voice 3)
local CHORDS = { { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 48, 55, 60, 64 }, { 43, 55, 59, 62 },
                 { 45, 57, 60, 64 }, { 41, 57, 60, 65 }, { 38, 57, 62, 65 }, { 40, 56, 59, 64 } }
local MELODY = { 76, 0, 74, 72, 0, 0, 69, 0,   72, 0, 0, 0, 71, 0, 69, 0,
                 67, 0, 69, 72, 0, 0, 76, 0,   74, 0, 0, 0, 71, 0, 0, 0,
                 76, 0, 77, 76, 0, 0, 72, 0,   69, 0, 0, 0, 72, 0, 74, 0,
                 74, 0, 72, 69, 0, 0, 65, 0,   68, 0, 0, 0, 71, 0, 0, 0 }
local ARP = { 2, 3, 4, 3, 2, 3, 4, 3 }
local step_n = 0
local function music_tick()
  if SIM or now % 10 ~= 0 then return end
  local ch = CHORDS[(step_n // 8) % #CHORDS + 1]
  local s = step_n % 8
  if s == 0 or s == 4 then sound(0, note_hz(ch[1]), "triangle", 34, 0x03, 0x09) end
  sound(1, note_hz(ch[ARP[s + 1]] + 12), "triangle", 14, 0x02, 0x06)
  local m = MELODY[step_n % #MELODY + 1]
  if m > 0 and (step_n // #MELODY) % 2 == 1 then sound(2, note_hz(m), "pulse", 10, 0x04, 0x08) end
  step_n = step_n + 1
end

-- ======================================================================= world
local S                          -- the state the solver copies (see reset_room)
local room_i = 1
local grid_ch                    -- grid_ch[r][c]: the room's characters
local sconces, door, spawn, dyn, plates
local parts = {}
local light, fade, applied_light, applied_fade = 0, 0, -1, -1
local mode = "title"
local restarts, frames_played, mode_t = 0, 0, 0
local banner = 0
local spring_anim = {}

local function ch_at(c, r)
  if c < 0 or c >= COLS or r < 0 or r >= ROWS then return "#" end
  return grid_ch[r][c]
end

local function overlaps(ax, ay, aw, ah, bx, by, bw, bh)
  return ax < bx + bw and bx < ax + aw and ay < by + bh and by < ay + ah
end

local function particles(x, y, n, cols, spread, up, grav)
  if SIM then return end
  for _ = 1, n do
    if #parts >= 140 then table.remove(parts, 1) end
    parts[#parts + 1] = {
      x = x, y = y, g = grav or 0.08,
      vx = (math.random() - 0.5) * spread, vy = (math.random() - 0.5) * spread - (up or 0),
      life = 18 + math.random(0, 22), c = cols[math.random(1, #cols)],
    }
  end
end

-- ---------------------------------------------------------------- tiles
local function key_of(c, r) return r * 32 + c end

-- gates and bars by circuit: 1 red, 2 blue; inv = closed while the plate is down
local GATES = { ["|"] = { 1, false }, ["!"] = { 2, false }, ["i"] = { 1, true }, ["u"] = { 2, true } }
local PLATES = { p = 1, q = 2 }

-- the tile for a cell, and its palette bank (2 for the blue circuit)
local function tile_for(c, r)
  local ch = grid_ch[r][c]
  local k = key_of(c, r)
  local gt = GATES[ch]
  if gt then
    if gt[2] then return S.solid[k] and TL.bar or TL.bar_open, gt[1] end
    return S.solid[k] and TL.gate or TL.gate_open, gt[1]
  end
  if PLATES[ch] then return S.pressed[k] and TL.plate_down or TL.plate, PLATES[ch] end
  if ch == "#" then
    if r > 0 and grid_ch[r - 1][c] ~= "#" then return TL.top end
    return hash(c, r, 7) < 22 and TL.brick2 or TL.brick
  elseif ch == "-" then return TL.plank
  elseif ch == "H" then return TL.ladder
  elseif ch == "g" then return S.solid[k] and TL.glass or TL.glass_off
  elseif ch == "s" then return S.solid[k] and TL.shadow or TL.shadow_off
  elseif ch == "j" then return (spring_anim[k] or 0) > 0 and TL.spring_sq or TL.spring
  elseif ch == "w" then return TL.window
  elseif ch == "k" then return TL.chain
  elseif ch == "v" then return TL.vine
  end
  return TL.empty
end

local function redraw(c, r)
  if SIM then return end
  local t, bank = tile_for(c, r)
  local v = t | ((bank or 1) << 12)
  local a = MAP + (r * 32 + c) * 2
  vpoke(a, v & 255)
  vpoke(a + 1, v >> 8)
end

-- ---------------------------------------------------------------- solidity
local function tile_solid(c, r)
  local ch = ch_at(c, r)
  if ch == "#" or ch == "v" then return true end
  if GATES[ch] or ch == "g" or ch == "s" then return S.solid[key_of(c, r)] end
  return false
end

local function tiles_solid(x, y, w, h)
  for r = y // T, (y + h - 1) // T do
    for c = x // T, (x + w - 1) // T do
      if tile_solid(c, r) then return true end
    end
  end
  return false
end

local function crate_at(x, y, w, h, skip)
  for _, b in ipairs(S.crates) do
    if b ~= skip and overlaps(x, y, w, h, b.x, b.y, 16, 16) then return b end
  end
end

-- a one-way surface exactly at the feet of a box: plank, ladder top or spring
local function surface(x, y, w, h)
  local feet = y + h
  if feet % T == 0 then
    local r = feet // T
    for c = x // T, (x + w - 1) // T do
      local ch = ch_at(c, r)
      if ch == "-" then return "plank" end
      if ch == "H" and ch_at(c, r - 1) ~= "H" then return "ladder" end
    end
  elseif feet % T == 8 then
    local r = feet // T
    for c = (x + 2) // T, (x + w - 3) // T do
      if ch_at(c, r) == "j" then return "spring", c, r end
    end
  end
end

-- ---------------------------------------------------------------- light
local function light_sources()
  local src = {}
  for i, l in ipairs(sconces) do
    if S.lit[i] then src[#src + 1] = { l.c * T + 8, l.r * T + 8, R_SCONCE } end
  end
  for _, lp in ipairs(S.lamps) do
    if lp.held then src[#src + 1] = { S.p.x + 4, S.p.y + 4, R_LAMP }
    else src[#src + 1] = { lp.x + 4, lp.y + 4, R_LAMP } end
  end
  return src
end

local function lit_at(src, px, py)
  for _, s in ipairs(src) do
    local dx, dy = px - s[1], py - s[2]
    if dx * dx + dy * dy <= s[3] * s[3] then return true end
  end
  return false
end

local function occupied(c, r)
  local x, y, p = c * T, r * T, S.p
  if overlaps(x, y, T, T, p.x, p.y, p.w, p.h) then return true end
  if crate_at(x, y, T, T) then return true end
  for _, lp in ipairs(S.lamps) do
    if not lp.held and overlaps(x, y, T, T, lp.x, lp.y, 8, 8) then return true end
  end
  return false
end

-- glowglass, shadowstone and gates: what each cell wants to be, held back while
-- something stands inside it
local function update_cells()
  local src = light_sources()
  local formed, melted = false, false
  for _, d in ipairs(dyn) do
    local want
    if d.ch == "g" then want = lit_at(src, d.c * T + 8, d.r * T + 8)
    elseif d.ch == "s" then want = not lit_at(src, d.c * T + 8, d.r * T + 8)
    else
      local gt = GATES[d.ch]
      want = S.open[gt[1]] == gt[2]          -- a gate shuts when its circuit is off, a bar when on
    end
    if want ~= S.solid[d.k] and not (want and occupied(d.c, d.r)) then
      S.solid[d.k] = want
      redraw(d.c, d.r)
      local x, y = d.c * T + 8, d.r * T + TOP + 8
      if d.ch == "g" then
        particles(x, y, want and 3 or 2, { 5, 7 }, 1.2, 0, 0)
        formed = formed or want
      elseif d.ch == "s" and not want then
        particles(x, y, 4, { 2, 12 }, 0.8, 0.4, -0.02)
        melted = true
      end
    end
  end
  return formed, melted
end

-- ---------------------------------------------------------------- rooms
local function reset_room()
  S = {
    p = { x = spawn.x, y = spawn.y, w = 8, h = 12, vx = 0, vy = 0, rx = 0, ry = 0, face = 1,
          coy = 0, jbuf = 0, climb = false, ground = true, push = 0, cut = false, boost = false,
          wallc = 0, walldir = 0, wlock = 0, slide = 0 },
    lit = {}, nlit = 0, solid = {}, pressed = {}, open = { false, false },
    crates = {}, lamps = {}, held = false, held_act = false,
  }
  for _, d in ipairs(dyn) do                 -- shadowstone and gates start solid, bars and glass not
    S.solid[d.k] = d.ch == "s" or (GATES[d.ch] and not GATES[d.ch][2]) or false
  end
  for _, c in ipairs(grid_ch.crates) do S.crates[#S.crates + 1] = { x = c.x, y = c.y, vy = 0, ry = 0 } end
  for _, l in ipairs(grid_ch.lamps) do S.lamps[#S.lamps + 1] = { x = l.x, y = l.y, vy = 0, ry = 0, held = false } end
  spring_anim = {}
  if not SIM then
    for r = 0, ROWS - 1 do for c = 0, COLS - 1 do redraw(c, r) end end
    parts = {}
  end
  update_cells()
end

local function load_room(i)
  room_i = i
  local def = room_def(i)
  ROOM = def
  grid_ch, sconces, door, spawn, dyn, plates = { crates = {}, lamps = {} }, {}, nil, nil, {}, {}
  for r = 0, ROWS - 1 do
    grid_ch[r] = {}
    local row = def.map[r + 1]
    for c = 0, COLS - 1 do
      local ch = row:sub(c + 1, c + 1)
      if ch == "L" then sconces[#sconces + 1] = { c = c, r = r }; ch = "."
      elseif ch == "D" then door = { c = c, r = r }; ch = "."
      elseif ch == "S" then spawn = { x = c * T + 4, y = r * T + 4 }; ch = "."
      elseif ch == "x" then grid_ch.crates[#grid_ch.crates + 1] = { x = c * T, y = r * T }; ch = "."
      elseif ch == "o" then grid_ch.lamps[#grid_ch.lamps + 1] = { x = c * T + 4, y = r * T + 8 }; ch = "."
      elseif ch == "g" or ch == "s" or GATES[ch] then dyn[#dyn + 1] = { c = c, r = r, k = key_of(c, r), ch = ch }
      elseif PLATES[ch] then plates[#plates + 1] = { c = c, r = r, k = key_of(c, r), ch = PLATES[ch] } end
      grid_ch[r][c] = ch
    end
  end
  reset_room()
  if not SIM then
    for n = 1, 40 do spr(n) end
    banner = 360
  end
end

-- ---------------------------------------------------------------- moving boxes
local function approach(v, target, d)
  if v < target then return math.min(v + d, target) end
  return math.max(v - d, target)
end

local function player_blocked(p, x, y)
  return tiles_solid(x, y, p.w, p.h) or crate_at(x, y, p.w, p.h) ~= nil
end

local function crate_blocked(b, x, y)
  if tiles_solid(x, y, 16, 16) or crate_at(x, y, 16, 16, b) then return true end
  local p = S.p
  return overlaps(x, y, 16, 16, p.x, p.y, p.w, p.h)
end

local function lamp_blocked(b, x, y)
  return tiles_solid(x, y, 8, 8) or crate_at(x, y, 8, 8) ~= nil
end

-- a crate pushed one pixel; nothing may stand on it
local function push_crate(b, s)
  local p = S.p
  if crate_at(b.x, b.y - 1, 16, 1, b) then return false end
  if overlaps(b.x, b.y - 1, 16, 1, p.x, p.y, p.w, p.h) then return false end
  if tiles_solid(b.x + s, b.y, 16, 16) or crate_at(b.x + s, b.y, 16, 16, b) then return false end
  b.x = b.x + s
  return true
end

local function grounded(p)
  if player_blocked(p, p.x, p.y + 1) then return true end
  local s = surface(p.x, p.y, p.w, p.h)
  return s == "plank" or s == "ladder"
end

local function move_x(p, amt)
  p.rx = p.rx + amt
  local n = math.floor(p.rx + 0.5)
  p.rx = p.rx - n
  local s = n > 0 and 1 or -1
  local pushed = false
  while n ~= 0 do
    if tiles_solid(p.x + s, p.y, p.w, p.h) then p.vx = 0; p.rx = 0; return pushed end
    local b = crate_at(p.x + s, p.y, p.w, p.h)
    if b then
      if not (p.ground and push_crate(b, s)) then p.vx = 0; p.rx = 0; return pushed end
      pushed = true
    end
    p.x = p.x + s
    n = n - s
  end
  return pushed
end

-- returns "land", "ceiling" or "spring" (with the spring's cell), or nil
local function move_y(p, amt, drop)
  p.ry = p.ry + amt
  local n = math.floor(p.ry + 0.5)
  p.ry = p.ry - n
  local s = n > 0 and 1 or -1
  while n ~= 0 do
    if player_blocked(p, p.x, p.y + s) then p.ry = 0; return s > 0 and "land" or "ceiling" end
    if s > 0 then
      local surf, sc, sr = surface(p.x, p.y, p.w, p.h)
      if surf == "spring" then return "spring", sc, sr end
      if surf and not drop then p.ry = 0; return "land" end
    end
    p.y = p.y + s
    n = n - s
  end
end

-- crates are too heavy for planks and fall through them; lamps rest on them
local function fall_box(b, w, h, blocked, heavy)
  b.vy = math.min(b.vy + G_DOWN, MAXFALL)
  b.ry = b.ry + b.vy
  local n = math.floor(b.ry)
  b.ry = b.ry - n
  for _ = 1, n do
    local surf = surface(b.x, b.y, w, h)
    if heavy and surf == "plank" then surf = nil end
    if blocked(b, b.x, b.y + 1) or surf then b.vy = 0; b.ry = 0; return end
    b.y = b.y + 1
  end
end

-- ---------------------------------------------------------------- ladders
local function ladder_col(p) return (p.x + 4) // T end

local function on_ladder(p)               -- a ladder cell behind the body
  local c = ladder_col(p)
  for r = p.y // T, (p.y + p.h - 1) // T do
    if ch_at(c, r) == "H" then return true end
  end
  return false
end

local function vine_near(p, dir)          -- vines within 4 pixels on that side
  local x = dir < 0 and p.x - 4 or p.x + p.w + 3
  for r = p.y // T, (p.y + p.h - 1) // T do
    for c = math.min(x, p.x + (dir < 0 and -1 or p.w)) // T, math.max(x, p.x + (dir < 0 and -1 or p.w)) // T do
      if ch_at(c, r) == "v" then return true end
    end
  end
  return false
end

local function ladder_below(p)            -- a ladder starts right under the feet
  return (p.y + p.h) % T == 0 and ch_at(ladder_col(p), (p.y + p.h) // T) == "H"
end

-- ---------------------------------------------------------------- one frame
-- inp = {l, r, u, d, jump, act}; returns "exit" or nil
local function step(inp)
  local p = S.p
  local jp = inp.jump and not S.held
  local ap = inp.act and not S.held_act
  S.held, S.held_act = inp.jump, inp.act

  local dir = (inp.r and 1 or 0) - (inp.l and 1 or 0)
  p.ground = not p.climb and grounded(p)
  if p.ground then p.coy = COYOTE elseif p.coy > 0 then p.coy = p.coy - 1 end
  if jp then p.jbuf = BUFFER elseif p.jbuf > 0 then p.jbuf = p.jbuf - 1 end

  -- lamps: put down the one in hand, or pick up one within reach
  if ap then
    local done = false
    for _, lp in ipairs(S.lamps) do
      if lp.held then
        lp.held = false
        lp.x, lp.y, lp.vy, lp.ry = p.x, p.y + p.h - 8, 0, 0
        sfx("drop")
        done = true
      end
    end
    if not done then
      for _, lp in ipairs(S.lamps) do
        if overlaps(p.x - 4, p.y - 2, p.w + 8, p.h + 4, lp.x, lp.y, 8, 8) then
          lp.held = true
          sfx("pickup")
          break
        end
      end
    end
  end

  -- ladders: Up or Down takes hold, a jump or Left/Right lets go
  if not p.climb and ((inp.u and on_ladder(p)) or (inp.d and p.ground and ladder_below(p))) then
    p.climb, p.vx, p.vy, p.rx = true, 0, 0, 0
  end
  if p.climb then
    local cx = ladder_col(p) * T + 4
    if p.x ~= cx and not player_blocked(p, p.x + (cx > p.x and 1 or -1), p.y) then
      p.x = p.x + (cx > p.x and 1 or -1)
    end
    local dy = ((inp.d and 1 or 0) - (inp.u and 1 or 0)) * CLIMB
    if jp then
      p.climb = false; p.vy = JUMP * 0.8; p.jbuf = 0; p.coy = 0; p.cut = false
      sfx("jump")
    elseif dir ~= 0 and dy == 0 then
      p.climb = false; p.vx = dir * 0.8
    else
      local res = move_y(p, dy, true)
      if dy < 0 and not on_ladder(p) then
        p.climb = false; p.vy = 0               -- out of the top: stand on it
        while (p.y + p.h) % T ~= 0 do p.y = p.y + 1 end
      elseif dy > 0 and res == "land" then
        p.climb = false
      elseif not on_ladder(p) and not ladder_below(p) then
        p.climb = false
      end
    end
  end

  if not p.climb then
    -- vines within a few pixels on either side
    local wl, wr = false, false
    if not p.ground then wl, wr = vine_near(p, -1), vine_near(p, 1) end
    if wl or wr then
      p.wallc = WALL_GRACE
      p.walldir = (wl and wr) and p.face or (wl and -1 or 1)
    elseif p.wallc > 0 then
      p.wallc = p.wallc - 1
    end

    local max = p.push > 0 and PUSH or RUN
    local acc = p.ground and ACC or AIR_ACC
    local dec = p.ground and DEC or AIR_DEC
    if p.wlock > 0 then p.wlock = p.wlock - 1; acc = acc * 0.3; dec = 0.02 end
    if dir ~= 0 then
      if p.wlock == 0 then p.face = dir end
      if p.vx * dir < max then p.vx = math.min(p.vx * dir + acc, max) * dir
      else p.vx = approach(p.vx, max * dir, 0.2) end
    else
      p.vx = approach(p.vx, 0, dec)
    end

    -- jumps: buffered presses, and a few frames of grace after leaving a ledge
    if p.jbuf > 0 and p.coy > 0 then
      p.vy = JUMP; p.jbuf = 0; p.coy = 0; p.cut = false
      sfx("jump")
      particles(p.x + 4, p.y + p.h + TOP, 3, { 13 }, 0.8)
    elseif p.jbuf > 0 and p.wallc > 0 then
      -- off the vines: up and away from them
      p.vy = WJUMP_Y; p.vx = -p.walldir * WJUMP_X; p.wlock = WLOCK; p.face = -p.walldir
      p.jbuf = 0; p.wallc = 0; p.cut = false; p.boost = false
      sfx("jump")
      particles(p.x + (p.walldir < 0 and 0 or 8), p.y + 8 + TOP, 4, { 13, 12 }, 1)
    end
    if p.vy < JUMP_CUT and not inp.jump and not p.cut and not p.boost then p.vy = JUMP_CUT; p.cut = true end
    -- pushing into vines while falling: slide
    local maxfall = MAXFALL
    p.slide = 0
    if not p.ground and p.vy > 0 and ((dir < 0 and wl) or (dir > 0 and wr)) then
      maxfall = SLIDE; p.slide = dir
    end
    p.vy = math.min(p.vy + (p.vy < 0 and G_UP or G_DOWN), maxfall)
    if p.vy >= 0 then p.boost = false end

    local fell = p.vy
    if move_x(p, p.vx) then
      p.push = 4
      if now % 14 == 0 then sfx("push") end
    elseif p.push > 0 then p.push = p.push - 1 end
    local drop = inp.d and surface(p.x, p.y, p.w, p.h) == "plank"
    local res, sc, sr = move_y(p, p.vy, drop)
    if res == "spring" then
      p.vy = SPRING; p.boost = true; p.coy = 0; p.jbuf = 0
      spring_anim[key_of(sc, sr)] = 8
      redraw(sc, sr)
      sfx("spring")
    elseif res == "land" then
      if fell > 2.5 then sfx("land"); particles(p.x + 4, p.y + p.h + TOP, 3, { 13 }, 1) end
      p.vy = 0
    elseif res == "ceiling" then
      p.vy = 0
    end
  end

  -- crates and the lamp fall
  for _, b in ipairs(S.crates) do fall_box(b, 16, 16, crate_blocked, true) end
  for _, lp in ipairs(S.lamps) do
    if not lp.held then fall_box(lp, 8, 8, lamp_blocked) end
  end

  -- sconces
  for i, l in ipairs(sconces) do
    if not S.lit[i] and overlaps(p.x, p.y, p.w, p.h, l.c * T + 3, l.r * T + 3, 10, 12) then
      S.lit[i] = true
      S.nlit = S.nlit + 1
      sfx(S.nlit == #sconces and "open" or "light")
      particles(l.c * T + 8, l.r * T + TOP + 8, 16, { 5, 15, 7 }, 2.5)
    end
  end

  -- plates, gates and bars
  local on = { false, false }
  for _, pl in ipairs(plates) do
    local x, floor = pl.c * T + 2, pl.r * T + T
    local down = not p.climb and p.y + p.h == floor and overlaps(p.x, p.y, p.w, p.h, x, floor - 4, 12, 4)
    for _, b in ipairs(S.crates) do
      if b.y + 16 == floor and overlaps(b.x, b.y, 16, 16, x, floor - 4, 12, 4) then down = true end
    end
    if down ~= (S.pressed[pl.k] or false) then
      S.pressed[pl.k] = down or nil
      redraw(pl.c, pl.r)
    end
    if down then on[pl.ch] = true end
  end
  for i = 1, 2 do
    if on[i] ~= S.open[i] then S.open[i] = on[i]; sfx("gate") end
  end

  local formed, melted = update_cells()
  if formed then sfx("glass") elseif melted then sfx("melt") end

  if S.nlit == #sconces and not p.climb and
     overlaps(p.x, p.y, p.w, p.h, door.c * T + 4, door.r * T + 4, 8, 12) then
    return "exit"
  end
  return nil
end

-- the solver's view of the game: see tools/lampsolve.lua
_SIM = {
  count = room_count, room = room_def, load = load_room, step = step,
  state = function() return S end, set_state = function(s) S = s end,
  sconces = function() return #sconces end,
  targets = function()
    local t = { sconces = {}, door = { x = door.c * T + 8, y = door.r * T + 8 } }
    for i, l in ipairs(sconces) do t.sconces[i] = { x = l.c * T + 8, y = l.r * T + 8 } end
    return t
  end,
}

-- ======================================================================= game
local function input()
  return { l = btn(LEFT), r = btn(RIGHT), u = btn(UP), d = btn(DOWN), jump = btn(B), act = btn(A) }
end

local first_room = 1             -- chosen on the title screen (L and R held, then left or right)
local skipped = 0

-- The title is a picture (demos/lamplighter.title.png; tools/titlepic.py makes
-- the cart assets "title" and "titlepal" from it): a 320x240 8 bpp bitmap on
-- layer 1 with PRESS START drawn in palette entry 255, which blinks. vload
-- copies it from the cart straight into VRAM over the helpers' two bitmaps, so
-- it takes no room in the Lua heap; layer 0 is off and nothing is drawn while
-- it shows. The game's palette waits at PAL_SAVE until the picture goes.
local PICTURE, PAL_SAVE = 0x00000, 0x1E800
local picture, picture_t, blank = false, 0, 0

local function show_picture()
  if picture then return end
  poke(0x9F28, 0x01)                       -- nothing shows while VRAM changes
  vcopy(PAL_SAVE, 0x1FA00, 512)
  vload("title", PICTURE)
  vload("titlepal", 0x1FA00)
  poke(0x9F29, 0)
  poke(0x9F3C, 0x07)                       -- layer 1: 8 bpp bitmap
  poke(0x9F3E, PICTURE // 512)
  poke16(0x9F38, 0)
  poke16(0x9F3A, 0)
  picture, picture_t = true, 0
end

local function hide_picture()
  if not picture then return end
  poke(0x9F28, 0x01)
  vcopy(0x1FA00, PAL_SAVE, 512)
  poke(0x9F3C, 0x0C)                       -- layer 1: the tile layer again (see init)
  poke(0x9F3E, TILES // 512)
  poke16(0x9F3A, (-TOP) & 0x1FF)
  applied_light, applied_fade = -1, -1     -- the palette is applied again
  picture, blank = false, 1                -- layer 0 stays off until a frame is drawn in it
end

local function start_game()
  hide_picture()
  restarts, frames_played, skipped = 0, 0, 0
  load_room(first_room)
  fade = 0
  mode, mode_t = "in", 0
  sfx("start")
end

function init()
  if make_art then
    make_art()                    -- the art build: draws what becomes the "art" asset
  else
    vload("art", TILES)           -- the tiles, then the sprite graphics at $14000
    player_frames()
  end
  make_big("LAMPLIGHTER")
  make_big("THE TOWER IS LIT")
  -- layer 1: tile layer, 4 bpp, 16x16 tiles, 32x32 map, scrolled down under the status bar
  for a = MAP, MAP + 32 * 32 * 2 - 1 do vpoke(a, 0) end
  poke(0x9F3C, 0x0C)
  poke(0x9F3D, MAP // 512)
  poke(0x9F3E, TILES // 512)
  poke16(0x9F38, 0)
  poke16(0x9F3A, (-TOP) & 0x1FF)          -- map row 31 (empty) sits behind the status bar
  -- display list: a new backdrop colour every 4 lines
  for i = 0, BANDS - 1 do
    local a = DLIST + i * 4
    vpoke(a, (i * 4) & 255); vpoke(a + 1, (i * 4) >> 8); vpoke(a + 2, 0x29); vpoke(a + 3, SKY + i)
  end
  vpoke(DLIST + BANDS * 4, 0xFF); vpoke(DLIST + BANDS * 4 + 1, 0xFF)
  poke16(0x9F2E, DLIST // 4)
  load_room(1)
  light, fade = 0.3, 1
  make_art, make_big = nil, nil  -- needed once: the heap keeps room for the game
  collectgarbage()
  show_picture()
end

function update()
  now = now + 1
  for i = #events, 1, -1 do
    if events[i][1] <= now then local fn = events[i][2]; table.remove(events, i); fn() end
  end
  music_tick()
  mode_t = mode_t + 1

  for k, n in pairs(spring_anim) do
    if n <= 1 then spring_anim[k] = nil; redraw(k % 32, k // 32) else spring_anim[k] = n - 1 end
  end

  if mode == "title" then
    light = 0.35 + 0.15 * math.sin(now / 40)
    -- the secret: hold L and R to choose the first room (shown without the picture)
    if first_room > 1 or (btn(L) and btn(R)) then hide_picture() else show_picture() end
    if btn(L) and btn(R) then
      if btnp(LEFT) then first_room = (first_room - 2) % room_count() + 1 end
      if btnp(RIGHT) then first_room = first_room % room_count() + 1 end
    end
    if btnp(START) or btnp(A) or btnp(B) then start_game() end
  elseif mode == "end" then
    fade = approach(fade, 1, 0.03)
    if mode_t % 20 == 0 then particles(math.random(40, 280), 230, 4, { 5, 15, 7 }, 1, 1.5) end
    if mode_t > 90 and (btnp(START) or btnp(A) or btnp(B)) then
      mode = "title"; load_room(1); fade = 1
      show_picture()
    end
  else
    if mode == "play" or mode == "in" then frames_played = frames_played + 1 end
    light = approach(light, 0.2 + 0.8 * S.nlit / math.max(1, #sconces), 0.015)
    if mode == "in" then
      fade = approach(fade, 1, 0.06)
      if fade >= 1 then mode = "play" end
    elseif mode == "out" then
      fade = approach(fade, 0, 0.05)
      if fade <= 0 then
        if room_i == room_count() then mode, mode_t = "end", 0; light = 1
        else load_room(room_i + 1); light = 0.15; mode = "in" end
      end
    elseif mode == "restart" then
      fade = approach(fade, 0, 0.12)
      if fade <= 0 then reset_room(); light = 0.2; mode = "in" end
    end
    if mode == "play" or mode == "in" then
      if btnp(SELECT) and btn(L) and btn(R) then
        -- the secret: L and R held, Select skips the room
        sfx("door"); skipped = skipped + 1; mode = "out"
      elseif btnp(SELECT) then
        sfx("restart"); restarts = restarts + 1; mode = "restart"
      elseif step(input()) == "exit" then
        sfx("door"); mode = "out"
      end
    end
  end

  for i = #parts, 1, -1 do
    local q = parts[i]
    q.x = q.x + q.vx; q.y = q.y + q.vy; q.vy = q.vy + q.g; q.life = q.life - 1
    if q.life <= 0 then table.remove(parts, i) end
  end
  if banner > 0 then banner = banner - 1 end
end

-- ---------------------------------------------------------------- drawing
-- a disc of horizontal stripes h pixels high every 3 lines, on a fixed grid so
-- the stripes of overlapping pools line up
local function disc(cx, cy, r, col, h)
  for y = (cy - r) // 3 * 3, cy + r, 3 do
    local yy = y + h / 2 - cy
    local w = math.floor(math.sqrt(math.max(0, r * r - yy * yy)))
    local x0, x1 = math.max(0, cx - w), math.min(320, cx + w)
    local y0, y1 = math.max(TOP, y), math.min(240, y + h)
    if x1 > x0 and y1 > y0 then rect(x0, y0, x1 - x0, y1 - y0, col) end
  end
end

local function draw_backdrop(screen)
  -- tall arches of the tower's far wall, in the bitmap behind the tiles
  for i = 0, 3 do
    local x = 8 + i * 80
    rect(x, TOP, 14, 224, 14)
    rect(x + 14, TOP, 2, 224, 12)
    tri(x + 16, TOP + 40, x + 16, TOP, x + 56, TOP, 14)
    tri(x + 16, TOP + 40, x + 56, TOP, x + 80, TOP + 40, 14)
  end
  -- pools of light: where glowglass holds and shadowstone melts
  if not screen then
    for _, s in ipairs(light_sources()) do
      local wob = (now // 8 + s[1]) % 3 - 1
      local x, y = math.floor(s[1]), math.floor(s[2]) + TOP
      disc(x, y, s[3] + wob, 11, 1)
      disc(x, y, s[3] * 7 // 10 + wob, 9, 2)
      disc(x, y, s[3] * 2 // 5 + wob, 10, 2)
    end
  end
end

local function fmt_time(f)
  local s = f // 60
  return string.format("%d:%02d", s // 60, s % 60)
end

local function draw_status()
  rect(0, 0, 320, TOP, 1)
  rect(0, TOP - 1, 320, 1, 12)
  if mode == "title" then
    text("AN ORIGINAL GAME FOR THE LUA PERSONALITY", 0, 4, 13)
    return
  end
  if mode == "end" then return end
  local hint = ROOM.hint
  if (banner > 0 and banner < 300) or btn(Y) then
    text(hint, 160 - #hint * 4, 4, 5)
    return
  end
  text(string.format("%02d %s", room_i, ROOM.name), 4, 4, banner > 300 and 7 or 13)
  local done = S.nlit == #sconces
  rect(190, 4, 6, 8, done and 5 or 13)
  text(string.format("%d/%d", S.nlit, #sconces), 200, 4, done and 5 or 13)
  text(fmt_time(frames_played), 272, 4, 7)
end

-- the player's animation: picks a frame from what the player is doing
local anim = { face = 1, turn = 0, idle = 0, walk = 0, climb = 0, land = 0, air = false, fell = 0, frame = "idle" }

local function animate()
  local p, a = S.p, anim
  if p.face ~= a.face then
    a.face = p.face
    if p.ground and not p.climb then a.turn = 5 end
  end
  if a.turn > 0 then a.turn = a.turn - 1 end
  if a.land > 0 then a.land = a.land - 1 end
  if not p.ground and not p.climb then
    a.air = true
    a.fell = math.max(a.fell, p.vy)
  elseif a.air then
    a.air = false
    if a.fell > 2 then a.land = 5 end
    a.fell = 0
  end
  local f
  if p.climb then
    a.idle = 0
    a.climb = a.climb + math.abs(p.y - (a.cy or p.y))
    a.cy = p.y
    f = (a.climb // 8) % 2 == 0 and "climb1" or "climb2"
  elseif not p.ground then
    a.idle = 0
    f = p.slide ~= 0 and "slide" or p.vy < -1.2 and "rise" or p.vy < 1.2 and "apex" or "fall"
  elseif a.land > 0 then
    f = "land"
  elseif a.turn > 0 then
    f = "look"
  elseif p.push > 0 then
    a.walk = a.walk + 1
    f = (a.walk // 10) % 2 == 0 and "push1" or "push2"
  elseif math.abs(p.vx) > 0.2 then
    a.idle = 0
    a.walk = a.walk + math.abs(p.vx)           -- by distance, so the feet don't slide
    f = "walk" .. ((math.floor(a.walk / 4) % 6) + 1)
  else
    a.idle = a.idle + 1
    a.walk = 0
    local t = a.idle
    if t > 300 and (t // 150) % 4 == 3 then
      f = (t % 200 < 6) and "look_blink" or "look"   -- now and then, a look at the player
    elseif t % 170 < 6 then f = "blink"
    elseif (t // 36) % 2 == 1 then f = "breath"
    else f = "idle" end
  end
  a.frame = f
end

local function set_bank(n, bank)          -- draw sprite n with another palette bank
  vpoke(0x1FC00 + n * 8 + 7, 0x05 | (bank << 4))
end

local function draw_sprites()
  if mode == "play" or mode == "in" then animate() end
  local flick = (now // 10) % 2
  for i, l in ipairs(sconces) do
    local t = S.lit[i] and (flick == 0 and SP.sconce_on1 or SP.sconce_on2) or SP.sconce_off
    spr(i, t, l.c * T, l.r * T + TOP)
  end
  spr(30, S.nlit == #sconces and SP.door_open or SP.door, door.c * T, door.r * T + TOP)
  for i, b in ipairs(S.crates) do
    spr(10 + i, SP.crate, b.x, b.y + TOP)
    set_bank(10 + i, 1)
  end
  local p = S.p
  local show = not (mode == "out" and fade < 0.7)
  local sx, sy = p.x - 4, p.y - 4 + TOP
  local held = false
  for _, lp in ipairs(S.lamps) do held = held or lp.held end
  local fr = PL[anim.frame .. (held and "_lamp" or "")] or PL[anim.frame]
  local flip = (not p.climb and p.face < 0) and 1 or 0
  for i = 1, 2 do
    local lp = S.lamps[i]
    if lp and show then
      local lx, ly = lp.x - 4, lp.y - 8 + TOP
      if lp.held then
        local hx = flip == 1 and 15 - fr.hx or fr.hx
        lx, ly = sx + hx - 7 - (flip == 1 and 1 or 0), sy + fr.hy - 6
      end
      spr(19 + i, (flick + i) % 2 == 0 and SP.lamp1 or SP.lamp2, lx, ly)
    else
      spr(19 + i)
    end
  end
  if not show then spr(0); return end
  spr(0, fr.t, sx, sy, flip)
end

function draw()
  -- the title and the ending hide the room: no tile layer, no sprites
  if picture then
    -- layer 1 only, from the frame after the picture's palette is in place
    poke(0x9F28, picture_t > 0 and 0x05 or 0x01)
    picture_t = picture_t + 1
    if (now // 30) % 2 == 0 then pal(255, 254, 209, 46)
    else vcopy(0x1FA00 + 255 * 2, 0x1FA00 + vpeek(PICTURE) * 2, 2) end   -- the margin's colour
    return
  end
  local screen = mode == "title" or mode == "end"
  if blank > 0 then
    poke(0x9F28, 0x01)
    blank = blank - 1
  else
    poke(0x9F28, screen and 0x13 or 0x1F)
  end
  if math.abs(light - applied_light) > 0.004 or math.abs(fade - applied_fade) > 0.004 then
    apply_palette(light, fade)
    applied_light, applied_fade = light, fade
  end
  cls(0)
  draw_backdrop(screen)
  if not screen then
    for i, l in ipairs(sconces) do
      if S.lit[i] and (now + i * 7) % 11 == 0 then
        particles(l.c * T + 8, l.r * T + TOP + 6, 1, { 5, 15 }, 0.5, 0.5, -0.01)
      end
    end
  end
  for _, q in ipairs(parts) do
    local x, y = math.floor(q.x), math.floor(q.y)
    if x >= 0 and x < 318 and y >= TOP and y < 238 then rect(x, y, 2, 2, q.c) end
  end
  if screen then
    for n = 0, 40 do spr(n) end
  else
    draw_sprites()
  end
  draw_status()

  if mode == "title" then
    rect(16, 50, 288, 140, 1)
    rect(18, 52, 284, 136, 14)
    draw_big("LAMPLIGHTER", 28, 62, 3, 5, 15)
    do
      local pick = string.format("< ROOM %02d: %s >", first_room, room_name(first_room))
      text(pick, 160 - #pick * 4, 146, 7)
    end
    if (now // 30) % 2 == 0 then text("PRESS START", 116, 166, 5) end
  elseif mode == "end" then
    rect(16, 50, 288, 132, 1)
    rect(18, 52, 284, 128, 14)
    draw_big("THE TOWER IS LIT", 32, 66, 2, 5, 15)
    text(string.format("TIME      %s", fmt_time(frames_played)), 88, 100, 7)
    text(string.format("RESTARTS  %d", restarts), 88, 116, 7)
    text(string.format("ROOMS     %d", room_count() - skipped), 88, 132, 7)
    if mode_t > 90 and (now // 30) % 2 == 0 then text("PRESS START", 116, 156, 5) end
  end
end
