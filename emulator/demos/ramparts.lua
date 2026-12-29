-- ramparts.lua - a tower defence game for the Lua personality.
-- title: Ramparts
--
-- Monsters march along the road to the keep in fifteen waves. Build towers
-- on the grass beside the road: archers shoot fast and far, cannons hit
-- everything near where the ball lands (but not bats), frost towers slow
-- what they hit. Each tower can be raised twice. Kills pay gold; every
-- monster that reaches the keep costs lives, and when they run out the keep
-- falls. Three maps; a crown for each life kept.
--
-- Pad: the d-pad moves the cursor (up goes north-east, up the screen to the
-- right, as in Borough), L and R pick a tower, A builds it or raises the
-- tower under the cursor, B sells (press twice), Y sends the next wave (early
-- for a bonus), X switches between normal and double speed, Start pauses and
-- shows the help, Select turns the music off and on. On the title, left and
-- right pick the map.
-- Keyboard: arrows, X (A), Z (B), A (Y), S (X), Q and W (L and R), Return,
-- R-Shift.
--
-- What it shows of the hardware:
-- - layer 1 as an 8 bpp bitmap with all 256 colours, the board drawn once
--   with pixel-mode KEY blits from a sheet in VRAM;
-- - the monsters blitted into that bitmap in depth order, so towers in front
--   hide them, with only the patch around each one drawn again each frame,
--   put together in spare VRAM and copied in with one blit so the screen
--   (on show while Lua draws) never shows a patch half drawn;
-- - 8 bpp hardware sprites for the cursor, the range ring, the shots and the
--   explosions;
-- - the 4-voice sound chip for a march and the effects.
--
-- Graphics: Kenney's Tower Defense tiles (CC0, www.kenney.nl), scaled down,
-- stacked into towers and mapped onto one palette by tools/keepsheet.py,
-- which also writes the ATLAS block below; the monsters are drawn there too.

collectgarbage("collect")                 -- the heap is only 192 KB:
collectgarbage("incremental", 110, 300)   -- keep it close to what is live

-- ATLAS BEGIN (written by tools/keepsheet.py)
-- name = one integer of 8-bit fields, low to high: sheet x, sheet y, width,
-- height, x and y offset from the tile's corner (signed)
local ATLAS = {
  grass = 0x000018202639, -- 57, 38, 32, 24, 0, 0
  path3 = 0x000018202A14, -- 20, 42, 32, 24, 0, 0
  path5 = 0x000018203A74, -- 116, 58, 32, 24, 0, 0
  path6 = 0x000018203A94, -- 148, 58, 32, 24, 0, 0
  path7 = 0x000018203BB4, -- 180, 59, 32, 24, 0, 0
  path9 = 0x000018203BD4, -- 212, 59, 32, 24, 0, 0
  path10 = 0x000018203E34, -- 52, 62, 32, 24, 0, 0
  path11 = 0x000018203E54, -- 84, 62, 32, 24, 0, 0
  path12 = 0x000018204200, -- 0, 66, 32, 24, 0, 0
  path13 = 0x000018205274, -- 116, 82, 32, 24, 0, 0
  path14 = 0x000018205294, -- 148, 82, 32, 24, 0, 0
  path15 = 0x0000182053B4, -- 180, 83, 32, 24, 0, 0
  trees_1 = 0xFD001B201F87, -- 135, 31, 32, 27, 0, -3
  trees_4 = 0xF9001F200087, -- 135, 0, 32, 31, 0, -7
  trees_10 = 0xF9001F2000A7, -- 167, 0, 32, 31, 0, -7
  trees_7 = 0xFB001D201EC7, -- 199, 30, 32, 29, 0, -5
  rocks_1 = 0x0000182053D4, -- 212, 83, 32, 24, 0, 0
  rocks_5 = 0x000018205620, -- 32, 86, 32, 24, 0, 0
  crystals_1 = 0xFD001B201FA7, -- 167, 31, 32, 27, 0, -3
  crystals_3 = 0xFA001E2000C7, -- 199, 0, 32, 30, 0, -6
  archer1 = 0xF2071A122262, -- 98, 34, 18, 26, 7, -14
  archer2 = 0xEA0722120075, -- 117, 0, 18, 34, 7, -22
  archer3 = 0xE2072A120027, -- 39, 0, 18, 42, 7, -30
  cannon1 = 0xF2061A131EE7, -- 231, 30, 19, 26, 6, -14
  cannon2 = 0xEA0622130062, -- 98, 0, 19, 34, 6, -22
  cannon3 = 0xE2062A130014, -- 20, 0, 19, 42, 6, -30
  frost1 = 0xEE061E1400E7, -- 231, 0, 20, 30, 6, -18
  frost2 = 0xE6062614004E, -- 78, 0, 20, 38, 6, -26
  frost3 = 0xDF062D140000, -- 0, 0, 20, 45, 6, -33
  keep = 0xE60626150039, -- 57, 0, 21, 38, 6, -26
}
-- sprite graphics and the font: byte offset into the sheet
local SPRITE = { cursor = 28160, slime1 = 28672, slime2 = 28928, goblin1 = 29184, goblin2 = 29440, knight1 = 29696, knight2 = 29952, bat1 = 30208, bat2 = 30464, ogre1 = 30720, ogre2 = 30976, arrow = 31232, ball = 31296, bolt = 31360, dot = 31424, boom1 = 31488, boom2 = 31744, font = 32000 }
local C = { BLACK = 227, WHITE = 228, INK = 229, PANEL = 230, EDGE = 231, GREY = 232, DIM = 233, YELLOW = 234, RED = 235, GREEN = 236, ORANGE = 237, GOLD = 238, SKY = 239, SKY2 = 240, CURSOR = 241, HP = 242, HPLOW = 243, FROST = 244, SLIME = 245, SLIME2 = 246, SKIN = 247, CLOTH = 248, STEEL = 249, STEEL2 = 250, BAT = 251, BAT2 = 252, OGRE = 253, OGRE2 = 254, EYE = 255 }
-- ATLAS END

local SHEET, SPR = 0x12C00, 0x1FC00       -- the graphics in VRAM; sprite attributes
local SCRATCH, SCRATCH_SIZE = 0x1AC00, 0x1FA00 - 0x1AC00   -- free VRAM after the sheet
local TOP, BAR = 12, 28                   -- status bar and tool bar heights
local VIEW_Y, VIEW_H = TOP, 240 - TOP - BAR
local N = 10                              -- the board is N x N tiles
local CAMX, CAMY = 144, 30                -- where tile (0, 0)'s corner sits in the view
local G = ATLAS
local FONT = SHEET + SPRITE.font

-- ======================================================================= video
local function reg24(a, v) poke(a, v & 255); poke(a + 1, (v >> 8) & 255); poke(a + 2, (v >> 16) & 255) end

-- every blit from here goes to the screen with its origin at column x0 of
-- row y0, clipped to w by h (x0 and w default to the whole width)
local function target(y0, h, x0, w)
  reg24(0x9F43, y0 * 320 + (x0 or 0))
  poke16(0x9F4C, 320)
  poke16(0x9F5C, w or 320); poke16(0x9F5E, h)
end

local function fill(x, y, w, h, c)
  if w <= 0 or h <= 0 then return end
  poke(0x9F50, 0x09); poke(0x9F51, 1); poke(0x9F4E, c)
  poke16(0x9F46, w); poke16(0x9F48, h)
  poke16(0x9F54, x); poke16(0x9F56, y)
  poke(0x9F52, 1)
end

local function signed8(v) return (v & 255 ~ 128) - 128 end

-- a picture from the sheet (an ATLAS entry), placed by its tile corner
local function pic(a, x, y)
  poke(0x9F50, 0x09); poke(0x9F51, 2); poke(0x9F4F, 0)
  reg24(0x9F40, SHEET); poke16(0x9F4A, 256)
  poke16(0x9F46, (a >> 16) & 255); poke16(0x9F48, (a >> 24) & 255)
  poke16(0x9F54, x + signed8(a >> 32)); poke16(0x9F56, y + signed8(a >> 40))
  poke16(0x9F58, a & 255); poke16(0x9F5A, (a >> 8) & 255)
  poke(0x9F52, 1)
end

-- a hand-drawn 16 x 16 graphic (an enemy) blitted at x, y
local function blit16(off, x, y, flip)
  poke(0x9F50, 0x09 | (flip and 2 or 0)); poke(0x9F51, 2); poke(0x9F4F, 0)
  reg24(0x9F40, SHEET + off); poke16(0x9F4A, 16)
  poke16(0x9F46, 16); poke16(0x9F48, 16)
  poke16(0x9F54, x); poke16(0x9F56, y)
  poke16(0x9F58, 0); poke16(0x9F5A, 0)
  poke(0x9F52, 1)
end

local function vaddr(a)
  poke(0x9F20, a & 255); poke(0x9F21, (a >> 8) & 255); poke(0x9F22, ((a >> 16) & 1) | 0x10)
end

-- text through the VDP data port, whole cells with their background
local function text(s, x, y, fg, bg)
  s = tostring(s)
  for i = 1, #s do
    local ch = s:byte(i)
    if ch < 32 or ch > 127 then ch = 63 end
    local g = FONT + (ch - 32) * 8
    local cx = x + (i - 1) * 8
    for r = 0, 7 do
      local bits = vpeek(g + r)
      vaddr((y + r) * 320 + cx)
      for b = 7, 0, -1 do poke(0x9F23, (bits >> b) & 1 == 1 and fg or bg) end
    end
  end
end

-- big letters made of filled squares (target must be the whole screen)
local function big(s, x, y, scale, c)
  for i = 1, #s do
    local g = FONT + (s:byte(i) - 32) * 8
    for r = 0, 7 do
      local bits = vpeek(g + r)
      for b = 7, 0, -1 do
        if (bits >> b) & 1 == 1 then fill(x + (i - 1) * 8 * scale + (7 - b) * scale, y + r * scale, scale, scale, c) end
      end
    end
  end
end

local function sprite(n, off, x, y, size, flip)
  x, y = math.floor(x), math.floor(y)
  local a = SPR + n * 8
  local g = ((SHEET + off) // 32) | 0x8000
  vpoke(a, g & 255); vpoke(a + 1, g >> 8)
  vpoke(a + 2, x & 255); vpoke(a + 3, (x >> 8) & 3)
  vpoke(a + 4, y & 255); vpoke(a + 5, (y >> 8) & 3)
  vpoke(a + 6, 0x0C | (flip or 0))
  vpoke(a + 7, size)
end
local function hide(n) vpoke(SPR + n * 8 + 6, 0) end

-- sprite numbers
local CURSOR_SPR, RING_SPR, SHOT_SPR, BOOM_SPR = 0, 1, 13, 37
local RING_N, MAX_SHOTS, MAX_BOOMS = 12, 24, 4

-- ======================================================================= sound
local events, now = {}, 0
local function later(frames, fn) events[#events + 1] = { now + frames, fn } end
local function note_hz(n) return 440 * 2 ^ ((n - 69) / 12) end
local function tones(voice, wave, notes, gap, vol, ad, sr)
  for i, n in ipairs(notes) do
    later((i - 1) * gap, function() sound(voice, note_hz(n), wave, vol, ad, sr) end)
  end
end

local function sfx(kind)
  if kind == "arrow" then sound(3, 2200, "noise", 8, 0x00, 0x01)
  elseif kind == "ball" then sound(3, 90, "noise", 26, 0x01, 0x05)
  elseif kind == "bolt" then sound(3, 1400, "triangle", 12, 0x01, 0x03)
  elseif kind == "boom" then sound(2, 60, "noise", 30, 0x01, 0x06)
  elseif kind == "die" then sound(2, 600, "pulse", 10, 0x00, 0x02)
  elseif kind == "leak" then tones(2, "saw", { 50, 45, 40 }, 6, 26, 0x01, 0x04)
  elseif kind == "build" then tones(2, "triangle", { 67, 72, 79 }, 3, 24, 0x01, 0x03)
  elseif kind == "sell" then tones(2, "triangle", { 79, 72 }, 3, 20, 0x01, 0x03)
  elseif kind == "error" then tones(2, "saw", { 46, 41 }, 4, 20, 0x01, 0x03)
  elseif kind == "tool" then sound(2, 1046, "triangle", 14, 0x01, 0x01)
  elseif kind == "wave" then tones(2, "pulse", { 60, 60, 67, 72 }, 6, 22, 0x01, 0x05)
  elseif kind == "win" then tones(2, "pulse", { 60, 64, 67, 72, 76, 79, 84 }, 5, 22, 0x01, 0x06)
  elseif kind == "lose" then tones(2, "triangle", { 67, 63, 60, 55, 48 }, 12, 28, 0x02, 0x08)
  elseif kind == "page" then sound(2, 784, "triangle", 14, 0x01, 0x02)
  end
end

-- a march in D minor: bass on voice 0, a tune on voice 1
local BASS = { 38, 45, 38, 45, 34, 41, 36, 43 }
local TUNE = { 62, 0, 62, 65, 69, 0, 67, 65,   64, 0, 64, 67, 65, 0, 62, 0,
               62, 0, 62, 65, 69, 0, 72, 70,   69, 67, 65, 64, 62, 0, 0, 0 }
local music_on, step_n = true, 0
local function music_tick()
  if not music_on or now % 9 ~= 0 then return end
  if step_n % 4 == 0 then sound(0, note_hz(BASS[(step_n // 4) % #BASS + 1]), "triangle", 26, 0x02, 0x06) end
  local m = TUNE[step_n % #TUNE + 1]
  if m > 0 and (step_n // #TUNE) % 2 == 1 then sound(1, note_hz(m), "pulse", 8, 0x02, 0x05) end
  step_n = step_n + 1
end

-- ======================================================================= maps
-- rows go down the screen to the left (gy), columns to the right (gx).
-- S where they come in, # the road, K the keep, t trees, r rocks, c crystals
local MAPS = {
  { name = "MEADOW", gold = 120, hard = 1.0, rows = {
    "S###....t.",
    "...#..r...",
    ".t.#..###.",
    "...#..#.#.",
    "c..####.#.",
    "........#t",
    "..#######.",
    "t.#.....r.",
    "..########",
    ".r..t....K" } },
  { name = "CROSSING", gold = 130, hard = 1.0, rows = {
    "t...c....S",
    "..r......#",
    ".#########",
    ".#....t...",
    ".#..r.....",
    ".#######.t",
    "t......#..",
    "..######..",
    "..#...c..r",
    "t.K.t....." } },
  { name = "SWITCHBACK", gold = 150, hard = 1.3, rows = {
    "t...r....c",
    "S########.",
    "..t.....#.",
    ".########.",
    ".#...c...t",
    ".########.",
    "r.......#.",
    ".########.",
    ".#..t...r.",
    ".K...c...t" } },
}
local SCENERY = { t = { G.trees_1, G.trees_4, G.trees_10, G.trees_7 }, r = { G.rocks_1, G.rocks_5 },
                  c = { G.crystals_1, G.crystals_3 } }
local GRASS, ROAD, ROCK, KEEP = 0, 1, 2, 3
local DX = { [0] = -1, 0, 1, 0 }          -- N, E, S, W: N is up-left on screen,
local DY = { [0] = 0, -1, 0, 1 }          -- E up-right, S down-right, W down-left

local function idx(gx, gy) return gy * N + gx + 1 end
local function inside(gx, gy) return gx >= 0 and gy >= 0 and gx < N and gy < N end
local function cell_xy(i) return (i - 1) % N, (i - 1) // N end
local function cell_screen(gx, gy) return (gx - gy) * 16 + CAMX, (gx + gy) * 8 + CAMY end

local ground, look, towers = {}, {}, {}  -- per cell: what is there, its picture, its tower
local rx, ry = {}, {}                     -- the road from just off the map (0) to the keep

local function load_map(m)
  ground, look, towers, rx, ry = {}, {}, {}, {}, {}
  local start
  for gy = 0, N - 1 do
    local row = MAPS[m].rows[gy + 1]
    for gx = 0, N - 1 do
      local ch, i = row:sub(gx + 1, gx + 1), idx(gx, gy)
      if ch == "#" or ch == "S" then ground[i] = ROAD; if ch == "S" then start = i end
      elseif ch == "K" then ground[i] = KEEP
      elseif ch == "." then ground[i] = GRASS
      else
        ground[i] = ROCK
        local set = SCENERY[ch]
        look[i] = set[(gx * 7 + gy * 3) % #set + 1]
      end
    end
  end
  -- follow the road from the way in to the keep
  local i, from = start, nil
  local route = {}
  while i do
    route[#route + 1] = i
    if ground[i] == KEEP then break end
    local gx, gy = cell_xy(i)
    local nxt
    for d = 0, 3 do
      local x, y = gx + DX[d], gy + DY[d]
      if inside(x, y) then
        local j = idx(x, y)
        if j ~= from and (ground[j] == ROAD or ground[j] == KEEP) then nxt = j end
      end
    end
    from, i = i, nxt
  end
  -- each road tile's picture from its open sides; the first opens off the map
  for k, i in ipairs(route) do
    if ground[i] == ROAD then
      local gx, gy = cell_xy(i)
      local m = 0
      for d = 0, 3 do
        local x, y = gx + DX[d], gy + DY[d]
        if inside(x, y) and (ground[idx(x, y)] == ROAD or ground[idx(x, y)] == KEEP) then m = m | (1 << d) end
      end
      if k == 1 then
        local nx, ny = cell_xy(route[2])
        for d = 0, 3 do
          if DX[d] == gx - nx and DY[d] == gy - ny then m = m | (1 << d) end
        end
      end
      if m == 1 or m == 4 then m = 5 elseif m == 2 or m == 8 then m = 10 end
      look[i] = G["path" .. m]
    end
  end
  for k, i in ipairs(route) do rx[k], ry[k] = cell_xy(i) end
  rx[0], ry[0] = 2 * rx[1] - rx[2], 2 * ry[1] - ry[2]
  collectgarbage()
end

-- ======================================================================= towers and monsters
local TT = {
  { name = "ARCHER", pics = { G.archer1, G.archer2, G.archer3 }, cost = { 40, 50, 70 },
    range = { 2.6, 3.0, 3.4 }, dmg = { 3, 5, 8 }, reload = { 24, 20, 16 }, shot = "arrow", time = 8, air = true },
  { name = "CANNON", pics = { G.cannon1, G.cannon2, G.cannon3 }, cost = { 70, 80, 110 },
    range = { 2.2, 2.5, 2.8 }, dmg = { 8, 14, 22 }, reload = { 70, 64, 58 }, shot = "ball", time = 24, splash = 0.9 },
  { name = "FROST", pics = { G.frost1, G.frost2, G.frost3 }, cost = { 60, 70, 90 },
    range = { 2.0, 2.3, 2.6 }, dmg = { 1, 2, 3 }, reload = { 40, 34, 28 }, shot = "bolt", time = 12, air = true,
    slow = { 0.5, 0.4, 0.3 } },
}
-- monsters: hit points, speed in tiles a frame, gold, armour, lives taken, gap before the next
local MONSTERS = {
  s = { spr = "slime", hp = 10, speed = 0.022, gold = 3, armour = 0, lives = 1, gap = 40 },
  g = { spr = "goblin", hp = 7, speed = 0.04, gold = 3, armour = 0, lives = 1, gap = 26 },
  k = { spr = "knight", hp = 32, speed = 0.016, gold = 7, armour = 3, lives = 2, gap = 56 },
  b = { spr = "bat", hp = 11, speed = 0.032, gold = 5, armour = 0, lives = 1, gap = 30, fly = true },
  o = { spr = "ogre", hp = 200, speed = 0.012, gold = 40, armour = 2, lives = 5, gap = 120 },
}
local WAVES = { "8s", "10s", "8g", "6s 6g", "4k 4s", "10g 3k", "8b", "12s 5k", "6s 1o 6g", "6g 12b",
                "10k", "16g 8b", "10s 10k 4b", "10b 2o", "12g 8k 3o" }

local T                                   -- the game state
local enemies, shots, booms = {}, {}, {}

-- where a monster is along the road (p in tiles), in board coordinates
local function road_at(p)
  local L = #rx
  if p >= L then return rx[L], ry[L] end
  local k = math.floor(p)
  local f = p - k
  return rx[k] + (rx[k + 1] - rx[k]) * f, ry[k] + (ry[k + 1] - ry[k]) * f
end

local function hurt(e, dmg)
  local m = MONSTERS[e.kind]
  e.hp = e.hp - math.max(1, dmg - m.armour)
  if e.hp <= 0 and not e.dead then
    e.dead = true
    T.gold = T.gold + m.gold
    T.kills = T.kills + 1
    T.top_dirty = true
    sfx("die")
  end
end

-- ======================================================================= the board, drawn into the bitmap
-- Monsters are drawn into the board, not shown as sprites, so that towers in
-- front of them cover them: each goes in after the diagonal of tiles it is
-- on. Each frame the patch under each monster is drawn again.
local at_depth = {}                       -- diagonal -> the monsters on it

local function draw_cell(i, x, y)
  local k = ground[i]
  if k == GRASS or k == KEEP then pic(G.grass, x, y) else pic(look[i], x, y) end
  if k == KEEP then pic(G.keep, x, y) end
  local t = towers[i]
  if t then pic(TT[t.kind].pics[t.lv], x, y) end
end

local function draw_enemy(e, ox, oy)
  local m = MONSTERS[e.kind]
  blit16(SPRITE[m.spr .. e.frame], e.x - ox, e.y - oy, e.fl)
  if e.hp < e.max then
    local w = math.max(1, math.floor(12 * e.hp / e.max + 0.5))
    fill(e.x - ox + 2, e.y - oy, 12, 2, C.HPLOW)
    fill(e.x - ox + 2, e.y - oy, w, 2, e.slow > 0 and C.FROST or C.HP)
  end
end

-- the tiles and monsters that reach into a rectangle of the view, drawn from
-- its corner (the target must start there)
local function draw_cells(x0, y0, x1, y1)
  for d = 0, 2 * N - 2 do
    local sy = d * 8 + CAMY
    if sy - 48 < y1 and sy + 24 > y0 then
      for gx = math.max(0, d - N + 1), math.min(d, N - 1) do
        local gy = d - gx
        local sx = (gx - gy) * 16 + CAMX
        if sx > x0 - 32 and sx < x1 then draw_cell(idx(gx, gy), sx - x0, sy - y0) end
      end
    end
    local list = at_depth[d]
    if list then
      for _, e in ipairs(list) do
        if e.x + 16 > x0 and e.x < x1 and e.y + 16 > y0 and e.y < y1 then draw_enemy(e, x0, y0) end
      end
    end
  end
end

local view_y, view_h = VIEW_Y, VIEW_H
local function draw_board()
  target(view_y, view_h)
  fill(0, 0, 320, view_h, C.SKY)
  draw_cells(0, 0, 320, view_h)
end

-- draw a rectangle of the board again (clipped to the view). The screen is
-- on show while Lua draws, so the rectangle is put together off screen and
-- copied in with one blit: the screen shows the old patch or the new one,
-- never the sky between them.
local function repair(x0, y0, x1, y1)
  x0, y0 = math.max(0, x0), math.max(0, y0)
  x1, y1 = math.min(320, x1), math.min(view_h, y1)
  local w, h = x1 - x0, y1 - y0
  if w <= 0 or h <= 0 then return end
  local th = math.min(h, SCRATCH_SIZE // w)   -- in bands that fit the scratch area
  for y = y0, y1 - 1, th do
    local bh = math.min(th, y1 - y)
    reg24(0x9F43, SCRATCH); poke16(0x9F4C, w)
    poke16(0x9F5C, w); poke16(0x9F5E, bh)
    fill(0, 0, w, bh, C.SKY)
    draw_cells(x0, y, x1, y + bh)
    target(view_y, view_h)                  -- then one COPY onto the screen
    poke(0x9F50, 0x09); poke(0x9F51, 0)
    reg24(0x9F40, SCRATCH); poke16(0x9F4A, w)
    poke16(0x9F46, w); poke16(0x9F48, bh)
    poke16(0x9F54, x0); poke16(0x9F56, y)
    poke16(0x9F58, 0); poke16(0x9F5A, 0)
    poke(0x9F52, 1)
  end
end

-- may a monster be drawn at x, y? Not under the title's panels
local panels = {}
local function clear_of_panels(x, y, w, h)
  for _, p in ipairs(panels) do
    if x + w > p[1] and x < p[1] + p[3] + 3 and y + h > p[2] and y < p[2] + p[4] + 3 then return false end
  end
  return true
end

-- place the monsters for this frame and mend the board where any was or is
local was = {}                            -- rectangles drawn last frame
local function show_enemies()
  for d in pairs(at_depth) do at_depth[d] = nil end
  local now_at = {}
  for _, e in ipairs(enemies) do
    local fx, fy = road_at(e.p)
    local sx, sy = (fx - fy) * 16 + CAMX + 16, (fx + fy) * 8 + CAMY + 8
    local m = MONSTERS[e.kind]
    e.x = math.floor(sx + 0.5) - 8
    e.y = math.floor(sy + 0.5) - 14 - (m.fly and 7 + math.floor(math.sin(now / 6 + e.p) * 2) or 0)
    e.fl = rx[math.min(#rx, math.floor(e.p) + 1)] - rx[math.floor(e.p)] < 0
           or ry[math.min(#rx, math.floor(e.p) + 1)] - ry[math.floor(e.p)] > 0
    e.frame = (now // (m.fly and 6 or 12) + e.id) % 2 + 1
    if e.x > -16 and e.x < 320 and e.y > -16 and e.y < view_h and clear_of_panels(e.x, e.y, 16, 16) then
      local k = math.max(0, math.min(#rx, math.floor(e.p + 0.5)))
      local d = math.max(0, rx[k] + ry[k])
      local list = at_depth[d]
      if not list then list = {}; at_depth[d] = list end
      list[#list + 1] = e
      now_at[#now_at + 1] = { e.x, e.y }
    end
  end
  -- mend last frame's rectangles and this frame's: each a 16 x 16 square
  for _, r in ipairs(was) do repair(r[1], r[2], r[1] + 16, r[2] + 16) end
  for _, r in ipairs(now_at) do repair(r[1], r[2], r[1] + 16, r[2] + 16) end
  was = now_at
end

-- ======================================================================= the bars
local msg, msg_t = nil, 0
local function say(s, frames) msg, msg_t = s, frames or 150; T.bar_dirty = true end

local function draw_top()
  target(0, 240)
  fill(0, 0, 320, TOP, C.PANEL)
  fill(0, TOP - 1, 320, 1, C.EDGE)
  text("WAVE " .. T.wave .. "/" .. #WAVES, 4, 2, C.WHITE, C.PANEL)
  text("LIVES " .. T.lives, 100, 2, T.lives <= 5 and C.RED or C.WHITE, C.PANEL)
  text("$" .. T.gold, 188, 2, C.GOLD, C.PANEL)
  local s
  if T.wave == 0 then s = "Y: SEND"
  elseif T.countdown > 0 then s = "Y: NEXT " .. (T.countdown + 59) // 60
  elseif T.fast then s = "FAST" end
  if s then text(s, 316 - #s * 8, 2, C.YELLOW, C.PANEL) end
end

local function cursor_info()
  local i = idx(T.cx, T.cy)
  local k, t = ground[i], towers[i]
  if t then
    local tt = TT[t.kind]
    local s = tt.name .. " " .. t.lv
    local sell = math.floor(t.spent * 0.6)
    if t.lv < 3 then return s .. "  A: UP $" .. tt.cost[t.lv + 1] .. "  B: $" .. sell, C.WHITE end
    return s .. " (TOP)  B: SELL $" .. sell, C.WHITE
  end
  if k == ROAD then return "THE ROAD", C.GREY end
  if k == KEEP then return "THE KEEP: " .. T.lives .. " LIVES LEFT", C.GREY end
  if k == ROCK then return "NO ROOM TO BUILD HERE", C.GREY end
  local tt = TT[T.tool]
  if T.gold < tt.cost[1] then return "BUILD " .. tt.name .. ": $" .. tt.cost[1] .. ", NOT ENOUGH", C.RED end
  return "A: BUILD " .. tt.name .. " FOR $" .. tt.cost[1], C.GREY
end

local function draw_bar()
  target(0, 240)
  local y0 = 240 - BAR
  fill(0, y0, 320, BAR, C.PANEL)
  fill(0, y0, 320, 1, C.EDGE)
  local x = 4
  for n, tt in ipairs(TT) do
    local s = tt.name .. " $" .. tt.cost[1]
    if n == T.tool then
      fill(x - 2, y0 + 3, #s * 8 + 4, 10, C.YELLOW)
      text(s, x, y0 + 4, C.INK, C.YELLOW)
    else
      text(s, x, y0 + 4, C.GREY, C.PANEL)
    end
    x = x + #s * 8 + 14
  end
  if msg then text(msg, 4, y0 + 16, C.YELLOW, C.PANEL)
  else local s, c = cursor_info(); text(s, 4, y0 + 16, c, C.PANEL) end
end

-- ======================================================================= playing
local function new_game(m)
  T = { map = m, gold = MAPS[m].gold, lives = 20, wave = 0, countdown = 0, queue = {}, spawn_t = 0,
        tool = 1, cx = 4, cy = 4, fast = false, kills = 0, next_id = 0, sell_at = nil,
        top_dirty = true, bar_dirty = true, board_dirty = true }
  enemies, shots, booms, was = {}, {}, {}, {}
  load_map(m)
end

local function send_wave()
  if T.wave >= #WAVES then return end
  if T.countdown > 0 then
    local bonus = (T.countdown + 59) // 60
    T.gold = T.gold + bonus
    if bonus > 0 then say("EARLY: $" .. bonus .. " BONUS", 120) end
  end
  T.wave = T.wave + 1
  T.countdown = 0
  for group in WAVES[T.wave]:gmatch("%S+") do
    local n, kind = group:match("(%d+)(%a)")
    for _ = 1, tonumber(n) do T.queue[#T.queue + 1] = kind end
  end
  T.top_dirty = true
  sfx("wave")
end

local function spawn(kind)
  local m = MONSTERS[kind]
  local hp = math.floor(m.hp * (1 + 0.28 * (T.wave - 1)) * MAPS[T.map].hard + 0.5)
  T.next_id = T.next_id + 1
  enemies[#enemies + 1] = { kind = kind, p = 0, hp = hp, max = hp, slow = 0, slowf = 1, id = T.next_id,
                            x = -99, y = -99, frame = 1 }
end

local function dist2(e, gx, gy)
  local fx, fy = road_at(e.p)
  return (fx - gx) ^ 2 + (fy - gy) ^ 2
end

-- a tower's muzzle on screen (view coordinates)
local function muzzle(i, t)
  local gx, gy = cell_xy(i)
  local sx, sy = cell_screen(gx, gy)
  return sx + 16, sy + signed8(TT[t.kind].pics[t.lv] >> 40) + 2
end

local function fire_towers()
  for i, t in pairs(towers) do
    if t.cool > 0 then t.cool = t.cool - 1 end
    if t.cool == 0 then
      local tt = TT[t.kind]
      local r2 = tt.range[t.lv] ^ 2
      local gx, gy = cell_xy(i)
      local best
      for _, e in ipairs(enemies) do
        if not e.dead and e.p > 0.3 and (tt.air or not MONSTERS[e.kind].fly)
           and (not best or e.p > best.p) and dist2(e, gx, gy) <= r2 then best = e end
      end
      if best and #shots < MAX_SHOTS then
        local x, y = muzzle(i, t)
        local s = { kind = t.kind, lv = t.lv, x0 = x, y0 = y, t = 0, e = best }
        if tt.splash then s.tx, s.ty = road_at(best.p + MONSTERS[best.kind].speed * tt.time * best.slowf) end
        shots[#shots + 1] = s
        t.cool = tt.reload[t.lv]
        sfx(tt.shot)
      end
    end
  end
end

local function land(s)
  local tt = TT[s.kind]
  if tt.splash then
    for _, e in ipairs(enemies) do
      if not e.dead and not MONSTERS[e.kind].fly and dist2(e, s.tx, s.ty) <= tt.splash ^ 2 then hurt(e, tt.dmg[s.lv]) end
    end
    if #booms < MAX_BOOMS then
      booms[#booms + 1] = { x = (s.tx - s.ty) * 16 + CAMX + 8, y = (s.tx + s.ty) * 8 + CAMY, t = 0 }
    end
    sfx("boom")
  elseif not s.e.dead then
    hurt(s.e, tt.dmg[s.lv])
    if tt.slow then s.e.slow, s.e.slowf = 70, math.min(s.e.slowf, tt.slow[s.lv]) end
  end
end

local function step()
  -- monsters come out one at a time
  if #T.queue > 0 then
    T.spawn_t = T.spawn_t - 1
    if T.spawn_t <= 0 then
      local kind = table.remove(T.queue, 1)
      spawn(kind)
      T.spawn_t = MONSTERS[kind].gap
    end
  end
  -- they walk; the ones that reach the keep take lives
  local L = #rx
  for n = #enemies, 1, -1 do
    local e = enemies[n]
    if e.slow > 0 then e.slow = e.slow - 1; if e.slow == 0 then e.slowf = 1 end end
    e.p = e.p + MONSTERS[e.kind].speed * e.slowf
    if e.p >= L - 0.4 and not e.dead then
      e.dead = true
      T.lives = math.max(0, T.lives - MONSTERS[e.kind].lives)
      T.top_dirty = true
      sfx("leak")
      say("THE KEEP IS HIT!", 90)
    end
    if e.dead then table.remove(enemies, n) end
  end
  fire_towers()
  for n = #shots, 1, -1 do
    local s = shots[n]
    s.t = s.t + 1
    if s.t >= TT[s.kind].time then land(s); table.remove(shots, n) end
  end
  for n = #booms, 1, -1 do
    booms[n].t = booms[n].t + 1
    if booms[n].t >= 16 then table.remove(booms, n) end
  end
  -- between waves, the next one comes on its own after a while
  if T.wave > 0 and T.wave < #WAVES and #T.queue == 0 and #enemies == 0 and T.countdown == 0 then
    T.countdown = 600
    local bonus = 10 + T.wave * 2
    T.gold = T.gold + bonus
    say("WAVE " .. T.wave .. " BEATEN: $" .. bonus .. " BONUS", 150)
  end
  if T.countdown > 0 then
    T.countdown = T.countdown - 1
    if T.countdown % 60 == 0 then T.top_dirty = true end
    if T.countdown == 0 then send_wave() end
  end
  if T.lives <= 0 then T.over = "lost"
  elseif T.wave == #WAVES and #T.queue == 0 and #enemies == 0 then T.over = "won" end
end

-- the shots and explosions, as sprites
local function show_shots()
  for n = 1, MAX_SHOTS do
    local s = shots[n]
    if s then
      local tt = TT[s.kind]
      local f = s.t / tt.time
      local x1, y1
      if s.tx then
        x1, y1 = (s.tx - s.ty) * 16 + CAMX + 16, (s.tx + s.ty) * 8 + CAMY + 8
      else
        x1, y1 = s.e.x + 8, s.e.y + 8
      end
      local x = s.x0 + (x1 - s.x0) * f
      local y = s.y0 + (y1 - s.y0) * f - (s.tx and math.sin(f * math.pi) * 16 or 0)
      sprite(SHOT_SPR + n - 1, SPRITE[tt.shot], math.floor(x) - 4, view_y + math.floor(y) - 4, 0x00, 0)
    else
      hide(SHOT_SPR + n - 1)
    end
  end
  for n = 1, MAX_BOOMS do
    local b = booms[n]
    if b then sprite(BOOM_SPR + n - 1, b.t < 8 and SPRITE.boom1 or SPRITE.boom2, b.x, view_y + b.y, 0x05, 0)
    else hide(BOOM_SPR + n - 1) end
  end
end

-- the range of the tower under the cursor, or of the one that would be built
local function show_ring()
  local i = idx(T.cx, T.cy)
  local t = towers[i]
  local r
  if t then r = TT[t.kind].range[t.lv]
  elseif ground[i] == GRASS then r = TT[T.tool].range[1] end
  for n = 0, RING_N - 1 do
    if r then
      local a = n * 2 * math.pi / RING_N + now / 40
      local dx, dy = math.cos(a) * r, math.sin(a) * r
      local sx, sy = cell_screen(T.cx, T.cy)
      local x = math.floor(sx + 16 + (dx - dy) * 16 + 0.5) - 4
      local y = math.floor(sy + 8 + (dx + dy) * 8 + 0.5) - 4
      if y > -4 and y < VIEW_H - 4 then sprite(RING_SPR + n, SPRITE.dot, x, VIEW_Y + y, 0x00, 0)
      else hide(RING_SPR + n) end
    else
      hide(RING_SPR + n)
    end
  end
end

local function hide_all() for n = 0, BOOM_SPR + MAX_BOOMS do hide(n) end end

-- ======================================================================= building
local function build()
  local i = idx(T.cx, T.cy)
  local t = towers[i]
  if t then
    if t.lv >= 3 then sfx("error"); say("THIS TOWER IS AS TALL AS IT GETS", 90); return end
    local c = TT[t.kind].cost[t.lv + 1]
    if T.gold < c then sfx("error"); say("NOT ENOUGH GOLD: $" .. c .. " NEEDED", 90); return end
    T.gold = T.gold - c
    t.lv, t.spent = t.lv + 1, t.spent + c
  else
    if ground[i] ~= GRASS then sfx("error"); say("BUILD ON THE GRASS", 90); return end
    local c = TT[T.tool].cost[1]
    if T.gold < c then sfx("error"); say("NOT ENOUGH GOLD: $" .. c .. " NEEDED", 90); return end
    T.gold = T.gold - c
    towers[i] = { kind = T.tool, lv = 1, spent = c, cool = 0 }
  end
  sfx("build")
  local gx, gy = cell_xy(i)
  local sx, sy = cell_screen(gx, gy)
  repair(sx, sy - 48, sx + 32, sy + 24)
  T.top_dirty, T.bar_dirty = true, true
end

local function sell()
  local i = idx(T.cx, T.cy)
  local t = towers[i]
  if not t then return end
  local v = math.floor(t.spent * 0.6)
  if T.sell_at ~= i then
    T.sell_at = i
    say("B AGAIN TO SELL FOR $" .. v, 120)
    return
  end
  towers[i] = nil
  T.sell_at = nil
  T.gold = T.gold + v
  sfx("sell")
  local gx, gy = cell_xy(i)
  local sx, sy = cell_screen(gx, gy)
  repair(sx, sy - 48, sx + 32, sy + 24)
  T.top_dirty, T.bar_dirty = true, true
  msg = nil
end

-- ======================================================================= screens
local mode = "title"
local title_map, help_page = 1, 1

local function panel(x, y, w, h)
  fill(x + 3, y + 3, w, h, C.SKY2)
  fill(x, y, w, h, C.PANEL)
  fill(x, y, w, 1, C.EDGE); fill(x, y + h - 1, w, 1, C.EDGE)
  fill(x, y, 1, h, C.EDGE); fill(x + w - 1, y, 1, h, C.EDGE)
end

local function centred(s, y, fg, bg) text(s, 160 - #s * 4, y, fg, bg) end

local function title_prompt()
  centred("PRESS START", 206, (now // 30) % 2 == 0 and C.YELLOW or C.PANEL, C.PANEL)
end

local function show_title()
  mode = "title"
  hide_all()
  new_game(title_map)
  -- a few towers for show
  local placed = 0
  for i = 1, N * N do
    if ground[i] == GRASS and placed < 6 and (i * 37) % 11 == 0 then
      towers[i] = { kind = placed % 3 + 1, lv = placed % 3 + 1, spent = 0, cool = 0 }
      placed = placed + 1
    end
  end
  view_y, view_h = 0, 240
  panels = { { 56, 4, 208, 52 }, { 72, 186, 176, 42 } }
  draw_board()
  target(0, 240)
  panel(56, 4, 208, 52)
  big("RAMPARTS", 66, 12, 3, C.SKY2)
  big("RAMPARTS", 64, 10, 3, C.YELLOW)
  centred("TILES BY KENNEY.NL", 40, C.DIM, C.PANEL)
  panel(72, 186, 176, 42)
  centred("<  " .. MAPS[title_map].name .. "  >", 192, C.GREY, C.PANEL)
  title_prompt()
  centred("START IN GAME: HELP", 218, C.DIM, C.PANEL)
end

local HELP = {
  { "HOW TO PLAY",
    "",
    "MONSTERS MARCH ALONG THE ROAD TO",
    "THE KEEP. BUILD TOWERS ON THE GRASS",
    "BESIDE IT TO STOP THEM. KILLS PAY",
    "GOLD; EACH MONSTER THAT GETS",
    "THROUGH COSTS LIVES (KNIGHTS 2,",
    "OGRES 5). SURVIVE 15 WAVES.",
    "",
    "Y SENDS THE NEXT WAVE AT ONCE,",
    "WITH A BONUS FOR EACH SECOND OF",
    "WAITING SAVED." },
  { "THE TOWERS",
    "",
    "ARCHER  FAST, LONG REACH",
    "CANNON  HITS ALL NEAR WHERE THE",
    "        BALL LANDS - BUT NOT BATS",
    "FROST   SLOWS WHAT IT HITS",
    "",
    "A ON A TOWER RAISES IT A STOREY:",
    "MORE DAMAGE AND REACH. SELLING",
    "GIVES BACK 60%.",
    "",
    "KNIGHTS AND OGRES WEAR ARMOUR:",
    "SMALL HITS DO LITTLE." },
  { "CONTROLS",
    "",
    "D-PAD   MOVE (UP GOES UP-RIGHT)",
    "L R     PICK A TOWER",
    "A       BUILD OR RAISE",
    "B       SELL (PRESS TWICE)",
    "Y       SEND THE NEXT WAVE",
    "X       NORMAL / DOUBLE SPEED",
    "SELECT  MUSIC ON AND OFF",
    "START   PAUSE AND THIS HELP",
    "",
    "KEYS: ARROWS, X, Z, A, S, Q W,",
    "RETURN, RIGHT SHIFT" },
}

local function draw_help()
  target(0, 240)
  panel(14, 24, 292, 184)
  local page = HELP[help_page]
  centred(page[1], 32, C.YELLOW, C.PANEL)
  for n = 2, #page do text(page[n], 24, 40 + n * 10, C.WHITE, C.PANEL) end
  centred("< PAGE " .. help_page .. " OF " .. #HELP .. " >   START: BACK", 194, C.GREY, C.PANEL)
end

local function draw_end()
  target(0, 240)
  panel(36, 62, 248, 108)
  local function head(s, c) big(s, 160 - #s * 8 + 1, 73, 2, C.SKY2); big(s, 160 - #s * 8, 72, 2, c) end
  if T.over == "won" then
    head("VICTORY!", C.YELLOW)
    centred("ALL " .. #WAVES .. " WAVES HELD OFF", 98, C.WHITE, C.PANEL)
    local crowns = T.lives >= 20 and 3 or T.lives >= 10 and 2 or 1
    centred(T.lives .. " LIVES LEFT: " .. string.rep("*", crowns) .. string.rep("-", 3 - crowns), 112, C.GOLD, C.PANEL)
    centred(crowns == 3 and "A FLAWLESS DEFENCE!" or crowns == 2 and "WELL DEFENDED" or "A CLOSE THING", 126, C.GREY, C.PANEL)
  else
    head("FALLEN", C.RED)
    centred("THE KEEP FELL IN WAVE " .. T.wave, 98, C.WHITE, C.PANEL)
    centred(T.kills .. " MONSTERS STOPPED", 112, C.WHITE, C.PANEL)
  end
  centred("START: TITLE", 150, C.GREY, C.PANEL)
end

local function start_game()
  mode = "play"
  hide_all()
  new_game(title_map)
  view_y, view_h = VIEW_Y, VIEW_H
  panels = {}
  sfx("page")
  say("BUILD, THEN PRESS Y TO SEND WAVE 1", 300)
end

-- ======================================================================= input
local held_t = {}
local function repeat_btn(b)
  if btn(b) then
    held_t[b] = (held_t[b] or 0) + 1
    local t = held_t[b]
    return t == 1 or (t > 12 and t % 4 == 0)
  end
  held_t[b] = 0
  return false
end

local function play_input()
  local nx, ny = T.cx, T.cy
  if repeat_btn(UP) then ny = ny - 1 end
  if repeat_btn(DOWN) then ny = ny + 1 end
  if repeat_btn(LEFT) then nx = nx - 1 end
  if repeat_btn(RIGHT) then nx = nx + 1 end
  nx, ny = math.max(0, math.min(N - 1, nx)), math.max(0, math.min(N - 1, ny))
  if nx ~= T.cx or ny ~= T.cy then T.cx, T.cy, T.sell_at = nx, ny, nil; T.bar_dirty = true end
  if btnp(L) then T.tool = (T.tool - 2) % #TT + 1; sfx("tool"); T.bar_dirty = true; msg = nil end
  if btnp(R) then T.tool = T.tool % #TT + 1; sfx("tool"); T.bar_dirty = true; msg = nil end
  if btnp(A) then build() end
  if btnp(B) then sell() end
  if btnp(Y) then
    if T.wave == 0 or T.countdown > 0 then send_wave() else sfx("error"); say("THE WAVE IS STILL COMING", 90) end
  end
  if btnp(X) then T.fast = not T.fast; T.top_dirty = true; sfx("tool") end
  if btnp(SELECT) then
    music_on = not music_on
    if not music_on then quiet(0); quiet(1) end
    say(music_on and "MUSIC ON" or "MUSIC OFF", 90)
  end
end

-- ======================================================================= frame callbacks
function init()
  poke(0x9F28, 0x0D)                      -- display on, layer 1 and sprites; layer 0 off
  poke16(0x9F38, 0); poke16(0x9F3A, 0)    -- layer 1: no scroll,
  poke(0x9F3C, 0x07)                      -- 8 bpp bitmap,
  poke(0x9F3E, 0); poke(0x9F3F, 0)        -- at VRAM 0
  vload("pal", 0x1FA00)
  vload("gfx", SHEET)
  for n = 0, 127 do hide(n) end
  show_title()
end

local title_t = 0
function update()
  now = now + 1
  for n = #events, 1, -1 do
    if events[n][1] <= now then local e = table.remove(events, n); e[2]() end
  end
  music_tick()

  if mode == "title" then
    local m = title_map
    if btnp(LEFT) then title_map = (title_map - 2) % #MAPS + 1 end
    if btnp(RIGHT) then title_map = title_map % #MAPS + 1 end
    if m ~= title_map then sfx("page"); show_title(); return end
    if btnp(START) then start_game(); return end
    -- slimes wander down the road for show
    title_t = title_t + 1
    if title_t % 70 == 0 then spawn(({ "s", "g", "k", "b" })[title_t // 70 % 4 + 1]) end
    for n = #enemies, 1, -1 do
      local e = enemies[n]
      e.p = e.p + MONSTERS[e.kind].speed
      if e.p >= #rx - 0.4 then table.remove(enemies, n) end
    end
    return
  end

  if mode == "help" then
    if btnp(LEFT) and help_page > 1 then help_page = help_page - 1; sfx("page"); draw_help() end
    if btnp(RIGHT) and help_page < #HELP then help_page = help_page + 1; sfx("page"); draw_help() end
    if btnp(START) or btnp(B) or btnp(A) then
      mode = "play"; T.board_dirty, T.top_dirty, T.bar_dirty = true, true, true; sfx("page")
    end
    return
  end

  if mode == "over" then
    if btnp(START) then sfx("page"); show_title() end
    return
  end

  if btnp(START) then
    mode = "help"; help_page = 1
    hide_all()
    draw_help()
    sfx("page")
    return
  end

  play_input()
  if msg then msg_t = msg_t - 1; if msg_t <= 0 then msg = nil; T.bar_dirty = true end end
  for _ = 1, T.fast and 2 or 1 do
    step()
    if T.over then break end
  end
  if T.over then
    mode = "over"
    hide_all()
    show_enemies()
    draw_top()
    draw_end()
    sfx(T.over == "won" and "win" or "lose")
  end
end

function draw()
  if mode == "title" then
    if now % 30 == 0 then target(0, 240); title_prompt() end
    show_enemies()
    return
  end
  if mode ~= "play" then return end
  if T.board_dirty then draw_board(); was = {}; T.board_dirty = false end
  show_enemies()
  if T.top_dirty then draw_top(); T.top_dirty = false end
  if T.bar_dirty then draw_bar(); T.bar_dirty = false end
  show_shots()
  show_ring()
  local sx, sy = cell_screen(T.cx, T.cy)
  sprite(CURSOR_SPR, SPRITE.cursor, sx, VIEW_Y + sy, 0x06, 0)
end

-- a hook for tests that play without the screen (nil on the console)
if TEST then
  TEST({ state = function() return T end, new_game = new_game, step = step, send = send_wave,
         ground = function() return ground end, towers = function() return towers end,
         road = function() return rx, ry end, N = N, TT = TT, WAVES = WAVES,
         build = function(tool, gx, gy) T.tool, T.cx, T.cy = tool, gx, gy; build() end })
end
