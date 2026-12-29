-- borough.lua - a small town builder for the Lua personality.
-- title: Borough
--
-- Lay roads, mark out lots for homes, shops and works, and grow a town on a
-- river plain to 4,000 people before 1930 (a gold medal for under 15 years).
-- Lots only build up when a road within two tiles leads off the map. Homes
-- come when there are jobs, shops when there are customers, works when the
-- town needs goods. Parks, water and trees make homes and shops grow taller;
-- works next door hold homes back. Buildings catch fire: a fire station puts
-- out fires within 5 tiles, elsewhere a fire burns the lot down and spreads.
-- Taxes come in every month; roads, parks and stations cost upkeep, and a
-- year in debt ends the game.
--
-- Pad: the d-pad moves the cursor along the streets (up goes north-east, up
-- the screen to the right), A builds with the tool (hold it to paint a row),
-- B bulldozes (hold to paint), L and R change the tool, Y changes the speed
-- (pause, normal, fast), Start shows the help, Select turns the music off and
-- on. On the title, left and right pick another map.
-- Keyboard: arrows, Z (B), X (A), A (Y), Q and W (L and R), Return, R-Shift.
--
-- What it shows of the hardware:
-- - layer 1 as an 8 bpp bitmap with all 256 colours (set up with poke; the
--   Lua helpers' 4 bpp layer 0 is switched off), redrawn only when something
--   changes;
-- - the blitter in pixel mode: KEY blits with clipping put each tile and
--   building straight from a 256-pixel-wide sheet in VRAM, FILL and LINE do
--   the panels and the zone markers, and the text is written through the
--   VDP's data port;
-- - 8 bpp hardware sprites for the cursor, the smoke and the flames; the
--   cars are blitted into the bitmap in depth order so buildings hide them,
--   and only the patch around each moving car is drawn again; the screen
--   is on show while Lua draws (on the console Lua takes most of a frame), so
--   each patch is put together in spare VRAM and copied in with one blit, and
--   when the view scrolls the picture is moved by copies and only the edges
--   coming into view are drawn;
-- - the 4-voice sound chip for a little tune and the effects.
--
-- Graphics: Kenney's Isometric Roads, Isometric Buildings and Isometric City
-- tiles (CC0, www.kenney.nl), scaled down and mapped onto one palette by
-- tools/townsheet.py, which also writes the ATLAS block below.

collectgarbage("collect")                 -- the compiler's leftovers first: the heap is only 192 KB,
collectgarbage("incremental", 110, 300)   -- then keep it close to what is live

-- ATLAS BEGIN (written by tools/townsheet.py)
local SHEET_W, SHEET_BYTES = 256, 51904
-- name = one integer of 8-bit fields, low to high: sheet x, sheet y, width,
-- height, x and y offset from the tile's corner (signed)
local ATLAS = {
  grass = 0x000015205740, -- 64, 87, 32, 21, 0, 0
  road = 0x000015205780, -- 128, 87, 32, 21, 0, 0
  roadNS = 0x0000152069C0, -- 192, 105, 32, 21, 0, 0
  roadEW = 0x000015206C40, -- 64, 108, 32, 21, 0, 0
  roadNE = 0x000015206C60, -- 96, 108, 32, 21, 0, 0
  roadNW = 0x000015206C80, -- 128, 108, 32, 21, 0, 0
  roadES = 0x000015206EA0, -- 160, 110, 32, 21, 0, 0
  roadSW = 0x000015207000, -- 0, 112, 32, 21, 0, 0
  crossroadNES = 0x000015207020, -- 32, 112, 32, 21, 0, 0
  crossroadNEW = 0x0000152070E0, -- 224, 112, 32, 21, 0, 0
  crossroadNSW = 0x000015207EC0, -- 192, 126, 32, 21, 0, 0
  crossroadESW = 0x000015208140, -- 64, 129, 32, 21, 0, 0
  crossroad = 0x000015208160, -- 96, 129, 32, 21, 0, 0
  endN = 0x000015208180, -- 128, 129, 32, 21, 0, 0
  endE = 0x0000152083A0, -- 160, 131, 32, 21, 0, 0
  endS = 0x000015208500, -- 0, 133, 32, 21, 0, 0
  endW = 0x000015208520, -- 32, 133, 32, 21, 0, 0
  bridgeNS = 0x0000152085E0, -- 224, 133, 32, 21, 0, 0
  bridgeEW = 0x0000152093C0, -- 192, 147, 32, 21, 0, 0
  water = 0x000015209640, -- 64, 150, 32, 21, 0, 0
  waterN = 0x000015209660, -- 96, 150, 32, 21, 0, 0
  waterE = 0x000015209680, -- 128, 150, 32, 21, 0, 0
  waterS = 0x0000152098A0, -- 160, 152, 32, 21, 0, 0
  waterW = 0x000015209A00, -- 0, 154, 32, 21, 0, 0
  waterNE = 0x000015209A20, -- 32, 154, 32, 21, 0, 0
  waterES = 0x000015209AE0, -- 224, 154, 32, 21, 0, 0
  waterSW = 0x00001520A8C0, -- 192, 168, 32, 21, 0, 0
  waterNW = 0x00001520AB40, -- 64, 171, 32, 21, 0, 0
  waterCornerNE = 0x00001520AB60, -- 96, 171, 32, 21, 0, 0
  waterCornerES = 0x00001520AB80, -- 128, 171, 32, 21, 0, 0
  waterCornerSW = 0x00001520ADA0, -- 160, 173, 32, 21, 0, 0
  waterCornerNW = 0x00001520AF00, -- 0, 175, 32, 21, 0, 0
  treeTall = 0xF4FE0C04AF2C, -- 44, 175, 4, 12, -2, -12
  treeShort = 0xF7FE0904AF38, -- 56, 175, 4, 9, -2, -9
  coniferTall = 0xF3FD0D06AF20, -- 32, 175, 6, 13, -3, -13
  coniferShort = 0xF6FE0A04AF34, -- 52, 175, 4, 10, -2, -10
  treeAltTall = 0xF4FE0C04AF30, -- 48, 175, 4, 12, -2, -12
  coniferAltTall = 0xF3FD0D06AF26, -- 38, 175, 6, 13, -3, -13
  homeA1 = 0xF80020203100, -- 0, 49, 32, 32, 0, -8
  homeA2 = 0xF000282000E0, -- 224, 0, 32, 40, 0, -16
  homeA3 = 0xE70031200000, -- 0, 0, 32, 49, 0, -25
  homeB1 = 0xF80020203120, -- 32, 49, 32, 32, 0, -8
  homeB2 = 0xF000282028E0, -- 224, 40, 32, 40, 0, -16
  homeB3 = 0xE80030200040, -- 64, 0, 32, 48, 0, -24
  homeC1 = 0xF800202050E0, -- 224, 80, 32, 32, 0, -8
  homeC2 = 0xF000282029C0, -- 192, 41, 32, 40, 0, -16
  homeC3 = 0xE80030200060, -- 96, 0, 32, 48, 0, -24
  shopA1 = 0xF9001F205100, -- 0, 81, 32, 31, 0, -7
  shopA2 = 0xF10027202FA0, -- 160, 47, 32, 39, 0, -15
  shopA3 = 0xE9002F200080, -- 128, 0, 32, 47, 0, -23
  shopB1 = 0xF9001F205120, -- 32, 81, 32, 31, 0, -7
  shopB2 = 0xF10027203040, -- 64, 48, 32, 39, 0, -15
  shopB3 = 0xE9002F2000A0, -- 160, 0, 32, 47, 0, -23
  workA1 = 0xF70021203060, -- 96, 48, 32, 33, 0, -9
  workA2 = 0xEF00292000C0, -- 192, 0, 32, 41, 0, -17
  workA3 = 0xE70031200020, -- 32, 0, 32, 49, 0, -25
  station = 0xF00028202F80, -- 128, 47, 32, 40, 0, -16
  garden = 0x0000182051C0, -- 192, 81, 32, 24, 0, 0
  fountain = 0x0000182056A0, -- 160, 86, 32, 24, 0, 0
  planter = 0xFD001B205160, -- 96, 81, 32, 27, 0, -3
}
-- sprite graphics and the font: byte offset into the sheet
local SPRITE = { cursor = 50176, car1 = 50688, car2 = 50752, car3 = 50816, car4 = 50880, puff = 50944, fire1 = 51008, fire2 = 51072, font = 51136 }
local C = { BLACK = 227, WHITE = 228, INK = 229, PANEL = 230, PANEL2 = 231, EDGE = 232, GREY = 233, YELLOW = 234, RED = 235, GREEN = 236, BLUE = 237, ORANGE = 238, ZHOME = 239, ZSHOP = 240, ZWORK = 241, CURSOR = 242, SMOKE = 243, SMOKE2 = 244, SKY = 245, SKY2 = 246, DARK = 247, CAR1 = 248, CAR2 = 249, CAR3 = 250, CAR4 = 251, GLASS = 252, MONEY = 253, DIM = 254, LOW = 255 }
-- ATLAS END

local N = 40                              -- the map is N x N tiles
local TOP, BAR = 12, 28                   -- status bar and tool bar heights
local VIEW_Y, VIEW_H = TOP, 240 - TOP - BAR
local SHEET = 0x12C00                     -- the graphics in VRAM, after the 8 bpp screen
local SPR = 0x1FC00                       -- sprite attributes
local SCRATCH, SCRATCH_SIZE = 0x1F6C0, 0x1FA00 - 0x1F6C0   -- the VRAM left after the sheet

local GRASS, WATER, ROAD, TREES, HOME, SHOP, WORK, PARK, STATION = 0, 1, 2, 3, 4, 5, 6, 7, 8
local DX = { [0] = -1, 0, 1, 0 }          -- N, E, S, W: N is up-left on screen,
local DY = { [0] = 0, -1, 0, 1 }          -- E up-right, S down-right, W down-left

local FONT = SHEET + SPRITE.font           -- the font's rows, read back with vpeek

-- ======================================================================= video
local function reg24(a, v) poke(a, v & 255); poke(a + 1, (v >> 8) & 255); poke(a + 2, (v >> 16) & 255) end

local clip_w, clip_h = 320, 240
-- every blit from here goes to the screen with its origin at column x0 of
-- row y0, clipped to w by h (x0 and w default to the whole width)
local function target(y0, h, x0, w)
  w = w or 320
  reg24(0x9F43, y0 * 320 + (x0 or 0))
  poke16(0x9F4C, 320)
  poke16(0x9F5C, w); poke16(0x9F5E, h)
  clip_w, clip_h = w, h
end

local function fill(x, y, w, h, c)
  if w <= 0 or h <= 0 then return end
  poke(0x9F50, 0x09); poke(0x9F51, 1); poke(0x9F4E, c)
  poke16(0x9F46, w); poke16(0x9F48, h)
  poke16(0x9F54, x); poke16(0x9F56, y)
  poke(0x9F52, 1)
end

local function line(x0, y0, x1, y1, c)
  poke(0x9F50, 0x01); poke(0x9F51, 4); poke(0x9F4E, c)
  poke16(0x9F46, clip_w); poke16(0x9F48, clip_h)
  poke16(0x9F54, x0); poke16(0x9F56, y0); poke16(0x9F58, x1); poke16(0x9F5A, y1)
  poke(0x9F52, 1)
end

-- a picture from the sheet (an ATLAS entry), placed by its tile corner
local function pic(a, x, y)
  poke(0x9F50, 0x09); poke(0x9F51, 2); poke(0x9F4F, 0)
  reg24(0x9F40, SHEET); poke16(0x9F4A, SHEET_W)
  poke16(0x9F46, (a >> 16) & 255); poke16(0x9F48, (a >> 24) & 255)
  poke16(0x9F54, x + ((a >> 32) & 255 ~ 128) - 128); poke16(0x9F56, y + ((a >> 40) & 255 ~ 128) - 128)
  poke16(0x9F58, a & 255); poke16(0x9F5A, (a >> 8) & 255)
  poke(0x9F52, 1)
end

-- how far above its tile corner a picture starts (negative)
local function pic_top(a) return ((a >> 40) & 255 ~ 128) - 128 end

-- text through the VDP data port: with a background colour whole cells are
-- written, without one only the letters' pixels
local function vaddr(a)
  poke(0x9F20, a & 255); poke(0x9F21, (a >> 8) & 255); poke(0x9F22, ((a >> 16) & 1) | 0x10)
end

local function text(s, x, y, fg, bg)
  s = tostring(s)
  for i = 1, #s do
    local ch = s:byte(i)
    if ch < 32 or ch > 127 then ch = 63 end
    local g = (ch - 32) * 8
    local cx = x + (i - 1) * 8
    for r = 0, 7 do
      local bits = vpeek(FONT + g + r)
      local a = (y + r) * 320 + cx
      if bg then
        vaddr(a)
        for b = 7, 0, -1 do poke(0x9F23, (bits >> b) & 1 == 1 and fg or bg) end
      elseif bits ~= 0 then
        for b = 7, 0, -1 do
          if (bits >> b) & 1 == 1 then vaddr(a + 7 - b); poke(0x9F23, fg) end
        end
      end
    end
  end
end

-- big letters made of filled squares (target must be the whole screen)
local function big(s, x, y, scale, c)
  for i = 1, #s do
    local g = (s:byte(i) - 32) * 8
    for r = 0, 7 do
      local bits = vpeek(FONT + g + r)
      local b = 7
      while b >= 0 do
        if (bits >> b) & 1 == 1 then
          local run = 0
          while b - run >= 0 and (bits >> (b - run)) & 1 == 1 do run = run + 1 end
          fill(x + (i - 1) * 8 * scale + (7 - b) * scale, y + r * scale, run * scale, scale, c)
          b = b - run
        else
          b = b - 1
        end
      end
    end
  end
end

local function sprite(n, off, x, y, size, flip)
  local a = SPR + n * 8
  local g = ((SHEET + off) // 32) | 0x8000
  vpoke(a, g & 255); vpoke(a + 1, g >> 8)
  vpoke(a + 2, x & 255); vpoke(a + 3, (x >> 8) & 3)
  vpoke(a + 4, y & 255); vpoke(a + 5, (y >> 8) & 3)
  vpoke(a + 6, 0x0C | (flip or 0))
  vpoke(a + 7, size)
end
local function hide(n) vpoke(SPR + n * 8 + 6, 0) end

local function setpal(i, r, g, b) pal(i, r, g, b) end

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
  if kind == "road" then sound(3, 150, "noise", 18, 0x01, 0x02)
  elseif kind == "zone" then tones(3, "triangle", { 79, 84 }, 2, 26, 0x01, 0x03)
  elseif kind == "park" then tones(3, "triangle", { 72, 76, 79 }, 3, 26, 0x01, 0x04)
  elseif kind == "doze" then sound(3, 80, "noise", 28, 0x02, 0x05)
  elseif kind == "error" then tones(3, "saw", { 46, 41 }, 4, 20, 0x01, 0x03)
  elseif kind == "tool" then sound(3, 1046, "triangle", 14, 0x01, 0x01)
  elseif kind == "grow" then sound(3, 1568, "triangle", 8, 0x01, 0x04)
  elseif kind == "speed" then tones(3, "triangle", { 67, 74 }, 2, 18, 0x01, 0x02)
  elseif kind == "rank" then tones(3, "pulse", { 60, 64, 67, 72, 76, 79, 84 }, 4, 22, 0x01, 0x06)
  elseif kind == "start" then tones(3, "triangle", { 65, 69, 72, 77 }, 4, 30, 0x01, 0x06)
  elseif kind == "page" then sound(3, 784, "triangle", 14, 0x01, 0x02)
  elseif kind == "fire" then tones(3, "pulse", { 84, 79, 84, 79, 84, 79 }, 7, 20, 0x01, 0x04)
  elseif kind == "lost" then tones(3, "triangle", { 67, 63, 60, 55 }, 10, 26, 0x02, 0x08)
  end
end

-- a gentle loop in F: bass and arpeggio on voices 0-1, a tune on voice 2
local CHORDS = { { 41, 53, 57, 60 }, { 38, 50, 57, 62 }, { 46, 53, 58, 62 }, { 48, 52, 55, 60 },
                 { 41, 53, 57, 60 }, { 45, 52, 57, 60 }, { 46, 50, 53, 58 }, { 48, 52, 55, 58 } }
local MELODY = { 72, 0, 69, 0, 72, 74, 0, 0,   74, 0, 72, 0, 69, 0, 0, 0,
                 70, 0, 74, 0, 77, 0, 74, 0,   72, 0, 0, 0, 67, 0, 0, 0,
                 69, 0, 72, 0, 77, 0, 76, 0,   76, 0, 72, 0, 69, 0, 0, 0,
                 70, 0, 69, 0, 67, 0, 65, 0,   67, 0, 0, 0, 0, 0, 0, 0 }
local ARP = { 2, 3, 4, 3, 2, 3, 4, 3 }
local music_on, step_n = true, 0
local function music_tick()
  if not music_on or now % 12 ~= 0 then return end
  local ch = CHORDS[(step_n // 8) % #CHORDS + 1]
  local s = step_n % 8
  if s == 0 or s == 4 then sound(0, note_hz(ch[1]), "triangle", 30, 0x03, 0x09) end
  sound(1, note_hz(ch[ARP[s + 1]] + 12), "triangle", 10, 0x02, 0x06)
  local m = MELODY[step_n % #MELODY + 1]
  if m > 0 and (step_n // #MELODY) % 2 == 1 then sound(2, note_hz(m), "pulse", 9, 0x04, 0x08) end
  step_n = step_n + 1
end

-- ======================================================================= the map
-- the map lives in M, four tiles of 16 bits to an integer to keep the heap
-- small: bits 0-3 what is there, 4-5 the building's storeys, 6-12 a random
-- number for its looks, 13 water underneath, 14 a road linked off the map,
-- 15 a lot with such a road near. kind[i], lvl[i] and the rest read and
-- write those bits.
local M = {}
local function field(shift, bits, bool)
  local m = (1 << bits) - 1
  return setmetatable({}, {
    __index = function(_, i)
      local v = (M[((i - 1) >> 2) + 1] >> (((i - 1) & 3) * 16 + shift)) & m
      if bool then return v ~= 0 end
      return v
    end,
    __newindex = function(_, i, v)
      if bool then v = v and 1 or 0 end
      local w, sh = ((i - 1) >> 2) + 1, ((i - 1) & 3) * 16 + shift
      M[w] = (M[w] & ~(m << sh)) | (v << sh)
    end })
end
local kind, lvl, var = field(0, 4), field(4, 2), field(6, 7)
local wet, conn, served = field(13, 1, true), field(14, 1, true), field(15, 1, true)
local road_list = {}                      -- linked roads, for the traffic
local work_list = {}                      -- works, for the smoke
local access_dirty = true

local function idx(gx, gy) return gy * N + gx + 1 end
local function inside(gx, gy) return gx >= 0 and gy >= 0 and gx < N and gy < N end
local function cell_xy(i) return (i - 1) % N, (i - 1) // N end

local function is_wet(gx, gy)             -- past the edge counts as water: shores run off the map
  if not inside(gx, gy) then return true end
  return wet[idx(gx, gy)]
end

-- smooth noise: random values on a coarse grid, blended in between
local function noise(cell)
  local gw = N // cell + 2
  local g = {}
  for i = 0, gw * gw - 1 do g[i] = math.random() end
  return function(gx, gy)
    local fx, fy = gx / cell, gy / cell
    local x0, y0 = math.floor(fx), math.floor(fy)
    local tx, ty = fx - x0, fy - y0
    tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty)
    local a, b = g[y0 * gw + x0], g[y0 * gw + x0 + 1]
    local c, d = g[(y0 + 1) * gw + x0], g[(y0 + 1) * gw + x0 + 1]
    local top, bot = a + (b - a) * tx, c + (d - c) * tx
    return top + (bot - top) * ty
  end
end

local HIGHWAY_Y = 20
local function generate(seed)
  math.randomseed(seed)
  for w = 1, N * N // 4 do M[w] = 0 end
  for i = 1, N * N do var[i] = math.random(0, 127) end
  -- a river from the north-east edge to the south-west one
  local rx, width = math.random(12, 26), 2
  for gy = 0, N - 1 do
    if math.random() < 0.35 then rx = math.max(9, math.min(N - 4, rx + (math.random() < 0.5 and -1 or 1))) end
    if math.random() < 0.12 then width = math.random(2, 3) end
    for gx = rx, rx + width - 1 do kind[idx(gx, gy)] = WATER; wet[idx(gx, gy)] = true end
  end
  -- a pond
  local cx, cy, r = math.random(10, 32), math.random(4, 34), math.random(25, 45) / 10
  if math.abs(cy - HIGHWAY_Y) < 6 and cx < 14 then cy = (cy + 15) % 36 + 2 end
  for gy = 0, N - 1 do
    for gx = 0, N - 1 do
      if (gx - cx) ^ 2 + (gy - cy) ^ 2 < r * r then kind[idx(gx, gy)] = WATER; wet[idx(gx, gy)] = true end
    end
  end
  -- no one-tile channels or spits: those have no tile
  repeat
    local changed = false
    for gy = 0, N - 1 do
      for gx = 0, N - 1 do
        local i = idx(gx, gy)
        if kind[i] == WATER then
          local n, e, s, w = not is_wet(gx - 1, gy), not is_wet(gx, gy - 1), not is_wet(gx + 1, gy), not is_wet(gx, gy + 1)
          local land = (n and 1 or 0) + (e and 1 or 0) + (s and 1 or 0) + (w and 1 or 0)
          if (n and s) or (e and w) or land >= 3 then
            kind[i] = GRASS; wet[i] = false; changed = true
          end
        end
      end
    end
  until not changed
  -- woods
  local woods = noise(7)
  for i = 1, N * N do
    local gx, gy = cell_xy(i)
    if kind[i] == GRASS and (woods(gx, gy) > 0.62 or math.random() < 0.025) then kind[i] = TREES end
  end
  -- the road in from the outside world, along the north-west edge
  for gx = 0, 5 do
    for gy = HIGHWAY_Y - 2, HIGHWAY_Y + 2 do
      local i = idx(gx, gy)
      if kind[i] == TREES then kind[i] = GRASS end
    end
    local i = idx(gx, HIGHWAY_Y)
    kind[i] = ROAD
  end
  access_dirty = true
  woods = nil
  collectgarbage()
end

-- ======================================================================= tiles
local G = ATLAS
local ROAD_NAME = { [0] = "road", "endN", "endE", "roadNE", "endS", "roadNS", "roadES", "crossroadNES",
                    "endW", "roadNW", "roadEW", "crossroadNEW", "roadSW", "crossroadNSW", "crossroadESW", "crossroad" }
local BUILDINGS = {
  [HOME] = { { G.homeA1, G.homeA2, G.homeA3 }, { G.homeB1, G.homeB2, G.homeB3 }, { G.homeC1, G.homeC2, G.homeC3 } },
  [SHOP] = { { G.shopA1, G.shopA2, G.shopA3 }, { G.shopB1, G.shopB2, G.shopB3 } },
  [WORK] = { { G.workA1, G.workA2, G.workA3 } },
}
local PARKS = { G.garden, G.fountain, G.planter }
local TREE_PICS = { G.treeTall, G.coniferTall, G.treeShort, G.coniferShort, G.treeAltTall, G.coniferAltTall }
local TREE_SPOTS = { { 16, 6 }, { 9, 9 }, { 23, 9 }, { 16, 12 } }
local ZONE_COLOUR = { [HOME] = C.ZHOME, [SHOP] = C.ZSHOP, [WORK] = C.ZWORK }

local function is_road(gx, gy)
  if not inside(gx, gy) then return true end   -- roads at the edge run on off the map
  return kind[idx(gx, gy)] == ROAD
end

local function road_pic(gx, gy)
  local m = (is_road(gx - 1, gy) and 1 or 0) | (is_road(gx, gy - 1) and 2 or 0)
          | (is_road(gx + 1, gy) and 4 or 0) | (is_road(gx, gy + 1) and 8 or 0)
  if wet[idx(gx, gy)] then
    if m & 5 == 0 and m & 10 ~= 0 then return G.bridgeEW end
    return G.bridgeNS
  end
  return G[ROAD_NAME[m]]
end

local function water_pic(gx, gy)
  local n, e, s, w = not is_wet(gx - 1, gy), not is_wet(gx, gy - 1), not is_wet(gx + 1, gy), not is_wet(gx, gy + 1)
  if n and e then return G.waterNE elseif e and s then return G.waterES
  elseif s and w then return G.waterSW elseif w and n then return G.waterNW
  elseif n then return G.waterN elseif e then return G.waterE
  elseif s then return G.waterS elseif w then return G.waterW end
  if not is_wet(gx - 1, gy - 1) then return G.waterCornerNE end
  if not is_wet(gx + 1, gy - 1) then return G.waterCornerES end
  if not is_wet(gx + 1, gy + 1) then return G.waterCornerSW end
  if not is_wet(gx - 1, gy + 1) then return G.waterCornerNW end
  return G.water
end

local function building_pic(i)
  local set = BUILDINGS[kind[i]]
  return set[var[i] % #set + 1][lvl[i]]
end

local function draw_cell(gx, gy, x, y)
  local i = idx(gx, gy)
  local k = kind[i]
  if k == GRASS then pic(G.grass, x, y)
  elseif k == WATER then pic(water_pic(gx, gy), x, y)
  elseif k == ROAD then pic(road_pic(gx, gy), x, y)
  elseif k == TREES then
    pic(G.grass, x, y)
    local v = var[i]
    for s = 1, 4 do
      if (v >> s) & 1 == 1 or s == 1 + v % 4 then
        local t = TREE_PICS[(v + s * 3) % #TREE_PICS + 1]
        pic(t, x + TREE_SPOTS[s][1], y + TREE_SPOTS[s][2] + 4)
      end
    end
  elseif k == PARK then pic(PARKS[var[i] % #PARKS + 1], x, y)
  elseif k == STATION then pic(G.station, x, y)
  elseif lvl[i] > 0 then pic(building_pic(i), x, y)
  else
    pic(G.grass, x, y)
    local c = served[i] and ZONE_COLOUR[k] or C.LOW
    line(x + 16, y + 3, x + 26, y + 8, c); line(x + 26, y + 8, x + 16, y + 13, c)
    line(x + 16, y + 13, x + 6, y + 8, c); line(x + 6, y + 8, x + 16, y + 3, c)
    line(x + 16, y + 5, x + 22, y + 8, c); line(x + 22, y + 8, x + 16, y + 11, c)
    line(x + 16, y + 11, x + 10, y + 8, c); line(x + 10, y + 8, x + 16, y + 5, c)
  end
end

local camx, camy = 0, 0                   -- screen position of tile (0, 0)'s corner in the view
local tcamx, tcamy = 0, 0                 -- where the camera is heading

local view_y, view_h = VIEW_Y, VIEW_H        -- the map's part of the screen

-- Cars are drawn into the map, not shown as sprites, so that buildings in
-- front of them cover them: each one goes in after the diagonal of cells it
-- is on. Each frame the patch of map under a car that moved is drawn again.
local cars = {}
local car_at = {}                         -- diagonal -> the slots of the cars on it
local drawn = {}                          -- slot -> where its car was last drawn

local function draw_car(c, ox, oy)
  poke(0x9F50, 0x09 | (c.fl and 2 or 0)); poke(0x9F51, 2); poke(0x9F4F, 0)
  reg24(0x9F40, SHEET + c.spr); poke16(0x9F4A, 8)
  poke16(0x9F46, 8); poke16(0x9F48, 8)
  poke16(0x9F54, c.x - ox); poke16(0x9F56, c.y - oy)
  poke16(0x9F58, 0); poke16(0x9F5A, 0)
  poke(0x9F52, 1)
end

-- the cells and cars that reach into a rectangle of the view, drawn from
-- its corner (the target must start there)
local function draw_cells(x0, y0, x1, y1)
  local dlo = math.max(0, (y0 - 24 - camy) // 8)
  local dhi = math.min(2 * N - 2, (y1 + 72 - camy) // 8 + 1)
  for d = dlo, dhi do
    local sy = d * 8 + camy
    -- sx = (2 gx - d) * 16 + camx: only the cells in the rectangle's columns
    for gx = math.max(0, d - N + 1, ((x0 - 32 - camx) // 16 + d) // 2),
             math.min(d, N - 1, ((x1 - camx) // 16 + d) // 2 + 1) do
      local gy = d - gx
      local sx = (gx - gy) * 16 + camx
      if sx > x0 - 32 and sx < x1 then draw_cell(gx, gy, sx - x0, sy - y0) end
    end
    local list = car_at[d]
    if list then
      for _, n in ipairs(list) do
        local c = cars[n]
        if c.x + 8 > x0 and c.x < x1 and c.y + 8 > y0 and c.y < y1 then draw_car(c, x0, y0) end
      end
    end
  end
end

local function draw_map()
  target(view_y, view_h)
  fill(0, 0, 320, view_h, C.SKY)
  draw_cells(0, 0, 320, view_h)
  for n = 1, #drawn do drawn[n].c = nil end
  for _, list in pairs(car_at) do
    for _, n in ipairs(list) do
      local c, r = cars[n], drawn[n]
      r.c, r.x, r.y = c, c.x, c.y
    end
  end
end

-- draw a rectangle of the map again (clipped to the view). The screen is on
-- show while Lua draws, so each piece is put together in the scratch area and
-- copied in with one blit: the screen shows the old piece or the new one,
-- never the sky between them.
local function repair(x0, y0, x1, y1)
  x0, y0 = math.max(0, x0), math.max(0, y0)
  x1, y1 = math.min(320, x1), math.min(view_h, y1)
  local w, h = x1 - x0, y1 - y0
  if w <= 0 or h <= 0 then return end
  local tw = math.min(w, math.max(32, SCRATCH_SIZE // h))   -- pieces that fit the scratch area
  local th = math.min(h, SCRATCH_SIZE // tw)
  for y = y0, y1 - 1, th do
    local bh = math.min(th, y1 - y)
    for x = x0, x1 - 1, tw do
      local bw = math.min(tw, x1 - x)
      reg24(0x9F43, SCRATCH); poke16(0x9F4C, bw)
      poke16(0x9F5C, bw); poke16(0x9F5E, bh)
      clip_w, clip_h = bw, bh
      fill(0, 0, bw, bh, C.SKY)
      draw_cells(x, y, x + bw, y + bh)
      target(view_y, view_h)                -- then one COPY onto the screen
      poke(0x9F50, 0x09); poke(0x9F51, 0)
      reg24(0x9F40, SCRATCH); poke16(0x9F4A, bw)
      poke16(0x9F46, bw); poke16(0x9F48, bh)
      poke16(0x9F54, x); poke16(0x9F56, y)
      poke16(0x9F58, 0); poke16(0x9F5A, 0)
      poke(0x9F52, 1)
    end
  end
end

-- the camera moved by dx, dy: move the picture with it and draw only what
-- comes into view. The copies go in bands no taller (or wider) than the move,
-- so none reads what another has written.
local function band(sx, sy, tx, ty, w, h)   -- one copy of the shift
  poke16(0x9F46, w); poke16(0x9F48, h)
  poke16(0x9F54, tx); poke16(0x9F56, ty); poke16(0x9F58, sx); poke16(0x9F5A, sy)
  poke(0x9F52, 1)
end

local function shift_map(dx, dy)
  local h = view_h
  if math.abs(dx) >= 320 or math.abs(dy) >= h then draw_map(); return end
  for n = 1, #drawn do
    local r = drawn[n]
    if r.c then r.x, r.y = r.x + dx, r.y + dy end
  end
  target(view_y, h)
  poke(0x9F50, 0x09); poke(0x9F51, 0)
  reg24(0x9F40, view_y * 320); poke16(0x9F4A, 320)
  local w, sx, tx = 320 - math.abs(dx), math.max(0, -dx), math.max(0, dx)
  if dy > 0 then                            -- down: from the bottom up
    local y = h
    while y > dy do local bh = math.min(dy, y - dy); y = y - bh; band(sx, y - dy, tx, y, w, bh) end
  elseif dy < 0 then                        -- up: from the top down
    local y = 0
    while y < h + dy do local bh = math.min(-dy, h + dy - y); band(sx, y - dy, tx, y, w, bh); y = y + bh end
  elseif dx > 0 then                        -- right: from the right
    local x = 320
    while x > dx do local bw = math.min(dx, x - dx); x = x - bw; band(x - dx, 0, x, 0, bw, h) end
  elseif dx < 0 then                        -- left: from the left
    local x = 0
    while x < 320 + dx do local bw = math.min(-dx, 320 + dx - x); band(x - dx, 0, x, 0, bw, h); x = x + bw end
  end
  if dx > 0 then repair(0, 0, dx, h) elseif dx < 0 then repair(320 + dx, 0, 320, h) end
  if dy > 0 then repair(0, 0, 320, dy) elseif dy < 0 then repair(0, h + dy, 320, h) end
end

-- after the cars have moved: mend the map where any car was or now is
local function refresh_cars()
  for n = 1, #drawn do
    local r = drawn[n]
    local c = cars[n]
    if c and not c.vis then c = nil end
    if r.c ~= c or (c and (r.x ~= c.x or r.y ~= c.y)) then
      if r.c and c and math.abs(r.x - c.x) <= 8 and math.abs(r.y - c.y) <= 8 then
        repair(math.min(r.x, c.x), math.min(r.y, c.y), math.max(r.x, c.x) + 8, math.max(r.y, c.y) + 8)
      else
        if r.c then repair(r.x, r.y, r.x + 8, r.y + 8) end
        if c then repair(c.x, c.y, c.x + 8, c.y + 8) end
      end
      r.c = c
      if c then r.x, r.y = c.x, c.y end
    end
  end
end

local function cell_screen(gx, gy) return (gx - gy) * 16 + camx, (gx + gy) * 8 + camy end

local function centre_on(gx, gy)
  tcamx = 144 - (gx - gy) * 16
  tcamy = VIEW_H // 2 - 8 - (gx + gy) * 8
end

-- ======================================================================= the town
local TOOLS = {
  { name = "ROAD", cost = 10 }, { name = "HOME", cost = 20, zone = HOME },
  { name = "SHOP", cost = 20, zone = SHOP }, { name = "WORK", cost = 20, zone = WORK },
  { name = "PARK", cost = 80 }, { name = "FIRE", cost = 200 }, { name = "DOZE", cost = 5 },
}
local T_ROAD, T_PARK, T_FIRE, T_DOZE = 1, 5, 6, 7
local BRIDGE_COST, CLEAR_TREES = 50, 5
local STATION_UPKEEP, COVER = 20, 5       -- a fire station's cost a month, and its reach in tiles
local GOAL_POP, GOAL_YEAR = 4000, 1930    -- a capital before this year begins
local DEBT_MONTHS = 12                    -- months in the red before the council gives up
local RANKS = { { 0, "HAMLET" }, { 150, "VILLAGE" }, { 600, "TOWN" }, { 1800, "CITY" }, { 4000, "CAPITAL" } }
local MONTHS = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" }
local PEOPLE = { [0] = 0, 10, 24, 45 }
local SHOP_JOBS = { [0] = 0, 6, 14, 28 }
local WORK_JOBS = { [0] = 0, 10, 24, 45 }
local SPEEDS = { [0] = 0, 150, 50 }       -- frames per month: paused, normal, fast

local T                                    -- the game state
local function new_town()
  T = { money = 3000, month = 1, year = 1900, pop = 0, shop_jobs = 0, work_jobs = 0, debt = 0,
        rd = 1, cd = 0.4, id = 1, rank = 1, tick = 0, speed = 1, income = 0, last_income = 0,
        cx = 6, cy = HIGHWAY_Y, tool = 1 }
end

local function neighbour(i, d)
  local gx, gy = cell_xy(i)
  gx, gy = gx + DX[d], gy + DY[d]
  if inside(gx, gy) then return idx(gx, gy) end
end

local function recompute_access()
  for w = 1, N * N // 4 do M[w] = M[w] & 0x3FFF3FFF3FFF3FFF end
  road_list = {}
  local q = {}
  for gx = 0, N - 1 do
    for gy = 0, N - 1 do
      if (gx == 0 or gy == 0 or gx == N - 1 or gy == N - 1) then
        local i = idx(gx, gy)
        if kind[i] == ROAD and not conn[i] then conn[i] = true; q[#q + 1] = i end
      end
    end
  end
  local h = 1
  while h <= #q do
    local i = q[h]; h = h + 1
    for d = 0, 3 do
      local j = neighbour(i, d)
      if j and kind[j] == ROAD and not conn[j] then conn[j] = true; q[#q + 1] = j end
    end
  end
  road_list = q
  local front = q
  for _ = 1, 2 do
    local nxt = {}
    for _, i in ipairs(front) do
      for d = 0, 3 do
        local j = neighbour(i, d)
        if j and not conn[j] and not served[j] then served[j] = true; nxt[#nxt + 1] = j end
      end
    end
    front = nxt
  end
  access_dirty = false
end

local function land_value(i)
  local gx, gy = cell_xy(i)
  local v, park, water, trees, works = 20, 0, 0, 0, 0
  for y = math.max(0, gy - 3), math.min(N - 1, gy + 3) do
    for x = math.max(0, gx - 3), math.min(N - 1, gx + 3) do
      local k = kind[idx(x, y)]
      if k == PARK then park = park + 1
      elseif k == WATER then water = water + 1
      elseif k == TREES then trees = trees + 1
      elseif k == WORK and math.abs(x - gx) <= 2 and math.abs(y - gy) <= 2 then works = works + 1 end
    end
  end
  v = v + math.min(park * 8, 24) + math.min(water * 2, 12) + math.min(trees, 6)
  if kind[i] == HOME then v = v - works * 6 end
  return v
end

local function level_cap(i, k)
  local pop = T.pop
  if k == HOME then
    local v = land_value(i)
    if v >= 40 and pop >= 500 then return 3 elseif v >= 27 and pop >= 100 then return 2 end
    return 1
  elseif k == SHOP then
    local v = land_value(i)
    if v >= 32 and pop >= 1000 then return 3 elseif pop >= 250 then return 2 end
    return 1
  end
  if pop >= 700 then return 3 elseif pop >= 150 then return 2 end
  return 1
end

local function clamp(v) return v < -1 and -1 or v > 1 and 1 or v end

local stations = {}                       -- fire stations with a road, which can answer a call
local fires = {}                          -- cell -> true while it burns

-- is a cell within reach of a working fire station?
local function covered(i)
  local gx, gy = cell_xy(i)
  for _, j in ipairs(stations) do
    local sx, sy = cell_xy(j)
    if math.abs(sx - gx) <= COVER and math.abs(sy - gy) <= COVER then return true end
  end
  return false
end

local function tally()
  local pop, sj, wj, roads, parks, st = 0, 0, 0, 0, 0, 0
  work_list = {}
  stations = {}
  for i = 1, N * N do
    local k = kind[i]
    if k == HOME then pop = pop + PEOPLE[lvl[i]]
    elseif k == SHOP then sj = sj + SHOP_JOBS[lvl[i]]
    elseif k == WORK then
      wj = wj + WORK_JOBS[lvl[i]]
      if lvl[i] > 0 then work_list[#work_list + 1] = i end
    elseif k == ROAD then roads = roads + 1
    elseif k == PARK then parks = parks + 1
    elseif k == STATION then
      st = st + 1
      if served[i] then stations[#stations + 1] = i end
    end
  end
  T.pop, T.shop_jobs, T.work_jobs = pop, sj, wj
  local jobs = sj + wj
  -- every job brings a household of two, so the town keeps growing as long
  -- as there are lots: homes follow jobs, shops follow people, works follow
  -- the town and trade beyond it
  T.rd = clamp((jobs * 2 + 30 - pop) / (30 + pop * 0.25))
  T.cd = clamp((pop * 0.2 - sj + 4) / (10 + sj * 0.5))
  T.id = clamp((pop * 0.3 + 20 - wj) / (15 + wj * 0.5))
  T.income = pop * 0.1 + sj * 0.15 + wj * 0.12 - roads * 0.4 - parks * 3 - st * STATION_UPKEEP
end

-- ======================================================================= messages and bars
local msg, msg_t = nil, 0
local top_dirty, bar_dirty, map_dirty = true, true, true

-- cells whose picture has changed, drawn again in the next frame
local touched = {}
local PIC_TOP = 0                         -- the tallest picture's top, above its tile corner
for _, a in pairs(ATLAS) do PIC_TOP = math.min(PIC_TOP, pic_top(a)) end
local function touch(i) touched[i] = true end
local function repair_touched()
  for i in pairs(touched) do
    local sx, sy = cell_screen(cell_xy(i))
    repair(sx, sy + PIC_TOP, sx + 32, sy + 16)
    touched[i] = nil
  end
end

-- which lots a road reaches: the zones whose marker colour changes are drawn
-- again. The served bits (one per cell, four cells to a word of M) are packed
-- before, 16 words' worth to an integer, and compared after.
local before = {}
local function served_bits(w)
  local v = M[w]
  return ((v >> 15) & 1) | ((v >> 30) & 2) | ((v >> 45) & 4) | ((v >> 60) & 8)
end
local function recompute_access_touch()
  for k = 1, N * N // 64 do before[k] = 0 end
  for w = 1, N * N // 4 do
    local k = (w - 1) // 16 + 1
    before[k] = before[k] | (served_bits(w) << ((w - 1) % 16 * 4))
  end
  recompute_access()
  for w = 1, N * N // 4 do
    local diff = served_bits(w) ~ ((before[(w - 1) // 16 + 1] >> ((w - 1) % 16 * 4)) & 15)
    if diff ~= 0 then
      for c = 0, 3 do
        if (diff >> c) & 1 == 1 then touch((w - 1) * 4 + c + 1) end
      end
    end
  end
end

local function say(s, frames) msg, msg_t, bar_dirty = s, frames or 180, true end

local function commas(n)
  local neg = n < 0
  local s = tostring(math.floor(math.abs(n)))
  s = s:reverse():gsub("(%d%d%d)", "%1,"):reverse()
  if s:sub(1, 1) == "," then s = s:sub(2) end
  return (neg and "-" or "") .. s
end

-- The bars are on show while Lua draws, so they are not cleared and drawn
-- again: each piece is written once in its final colours, the text with its
-- background and padded to a fixed width (cut to it if longer)
local function field(s, n) return #s >= n and s:sub(1, n) or s .. string.rep(" ", n - #s) end

local function draw_top(full)
  target(0, 240)
  if full then                            -- the screen was something else
    fill(0, 0, 320, TOP, C.PANEL)
    fill(0, TOP - 1, 320, 1, C.EDGE)
  end
  text(field(MONTHS[T.month] .. " " .. T.year, 9), 4, 2, C.WHITE, C.PANEL)
  text(field(T.speed == 0 and "II" or T.speed == 1 and ">" or ">>", 3), 76, 2, C.YELLOW, C.PANEL)
  text(field("$" .. commas(T.money), 10), 100, 2, T.money < 0 and C.RED or C.MONEY, C.PANEL)
  local r = RANKS[T.rank][2]
  text(field("POP " .. commas(T.pop), 17 - #r), 180, 2, C.WHITE, C.PANEL)
  text(r, 316 - #r * 8, 2, C.YELLOW, C.PANEL)
end

local function info_text()
  local i = idx(T.cx, T.cy)
  local k, l = kind[i], lvl[i]
  if k == GRASS then return "OPEN LAND", C.GREY
  elseif k == TREES then return fires[i] and "WOODLAND: ON FIRE!" or "WOODLAND", fires[i] and C.RED or C.GREY
  elseif k == WATER then return "WATER", C.GREY
  elseif k == PARK then return "PARK: HOMES NEARBY GROW TALLER", C.GREY
  elseif k == STATION then
    if not served[i] then return "FIRE STATION: NO ROAD NEAR", C.LOW end
    return "FIRE STATION: COVERS " .. COVER .. " TILES", C.GREY
  elseif k == ROAD then
    if wet[i] then return conn[i] and "BRIDGE" or "BRIDGE, NOT LINKED TO A WAY OUT", conn[i] and C.GREY or C.LOW end
    if conn[i] then return "ROAD", C.GREY end
    return "ROAD, NOT LINKED TO A WAY OUT", C.LOW
  end
  local name = k == HOME and "HOMES" or k == SHOP and "SHOPS" or "WORKS"
  if not served[i] then return name .. ": NO ROAD WITHIN 2 TILES", C.LOW end
  if l == 0 then return name .. ": LOT FOR SALE", C.GREY end
  if fires[i] then return name .. ": ON FIRE!", C.RED end
  local s = k == HOME and PEOPLE[l] .. " PEOPLE" or (k == SHOP and SHOP_JOBS[l] or WORK_JOBS[l]) .. " JOBS"
  if not covered(i) then return name .. ": " .. s .. ", NO FIRE COVER", C.LOW end
  return name .. ": " .. s, C.GREY
end

local function demand_bar(x, v, c)         -- rows 214-236, each written once
  local h = math.min(11, math.floor(math.abs(v) * 11 + 0.5))
  if v >= 0 then
    fill(x, 214, 6, 11 - h, C.INK); fill(x, 225 - h, 6, h, c); fill(x, 226, 6, 11, C.INK)
  else
    fill(x, 214, 6, 11, C.INK); fill(x, 226, 6, h, C.LOW); fill(x, 226 + h, 6, 11 - h, C.INK)
  end
  fill(x, 225, 6, 1, C.EDGE)
end

local function draw_bar(full)
  target(0, 240)
  local y0 = 240 - BAR
  if full then                            -- the screen was something else
    fill(0, y0, 320, BAR, C.PANEL)
    fill(0, y0, 320, 1, C.EDGE)
  end
  local x = 4
  for t, tool in ipairs(TOOLS) do         -- the chosen one in a box: its edges, then the name
    local w = #tool.name * 8
    local bg, fg = C.PANEL, C.GREY
    if t == T.tool then bg, fg = C.YELLOW, C.INK end
    fill(x - 2, y0 + 3, w + 4, 1, bg); fill(x - 2, y0 + 12, w + 4, 1, bg)
    fill(x - 2, y0 + 4, 2, 8, bg); fill(x + w, y0 + 4, 2, 8, bg)
    text(tool.name, x, y0 + 4, fg, bg)
    x = x + w + 10
  end
  if msg then
    text(field(msg, 35), 4, y0 + 16, C.YELLOW, C.PANEL)
  else
    local tool = TOOLS[T.tool]
    local s = "$" .. tool.cost
    text(s, 4, y0 + 16, C.MONEY, C.PANEL)
    local it, ic = info_text()
    text(field(" " .. it, 35 - #s), 4 + #s * 8, y0 + 16, ic, C.PANEL)
  end
  demand_bar(290, T.rd, C.ZHOME)
  demand_bar(298, T.cd, C.ZSHOP)
  demand_bar(306, T.id, C.ZWORK)
end

-- ======================================================================= building
-- what the tool would do at a cell: cost, or nil and why not
local function check(tool_i, i)
  local k, l = kind[i], lvl[i]
  local tool = TOOLS[tool_i]
  if fires[i] and tool_i ~= T_DOZE then return nil, "IT IS ON FIRE!" end
  if tool_i == T_ROAD then
    if k == ROAD then return nil, nil end
    if k == WATER then return BRIDGE_COST end
    if k == GRASS or (k >= HOME and k <= WORK and l == 0) then return tool.cost end
    if k == TREES then return tool.cost + CLEAR_TREES end
    return nil, "BULLDOZE IT FIRST (B)"
  elseif tool.zone then
    if k == tool.zone then return nil, nil end
    if k == WATER then return nil, "CANNOT BUILD ON WATER" end
    if k == GRASS or (k >= HOME and k <= WORK and l == 0) then return tool.cost end
    if k == TREES then return tool.cost + CLEAR_TREES end
    return nil, "BULLDOZE IT FIRST (B)"
  elseif tool_i == T_PARK or tool_i == T_FIRE then
    if k == (tool_i == T_PARK and PARK or STATION) then return nil, nil end
    if k == WATER then return nil, "CANNOT BUILD ON WATER" end
    if k == GRASS or (k >= HOME and k <= WORK and l == 0) then return tool.cost end
    if k == TREES then return tool.cost end
    return nil, "BULLDOZE IT FIRST (B)"
  end
  -- bulldozer
  if k == GRASS then return nil, nil end
  if k == WATER then return nil, "NOTHING TO CLEAR" end
  return tool.cost + l * 10
end

local function apply(tool_i, quiet)
  local i = idx(T.cx, T.cy)
  local cost, why = check(tool_i, i)
  if not cost then
    if why and not quiet then sfx("error"); say(why, 120) end
    return false
  end
  if T.money < cost then
    if not quiet then sfx("error"); say("NOT ENOUGH MONEY: $" .. cost .. " NEEDED", 120) end
    return false
  end
  T.money = T.money - cost
  local k = kind[i]
  if tool_i == T_ROAD then
    kind[i] = ROAD; lvl[i] = 0
    sfx("road")
  elseif TOOLS[tool_i].zone then
    kind[i] = TOOLS[tool_i].zone; lvl[i] = 0; var[i] = math.random(0, 127)
    sfx("zone")
  elseif tool_i == T_PARK then
    kind[i] = PARK; lvl[i] = 0; var[i] = math.random(0, 127)
    sfx("park")
  elseif tool_i == T_FIRE then
    kind[i] = STATION; lvl[i] = 1
    sfx("park")
  else
    kind[i] = wet[i] and WATER or GRASS; lvl[i] = 0
    fires[i] = nil                        -- a firebreak
    sfx("doze")
  end
  if k == ROAD or kind[i] == ROAD then access_dirty = true end
  if access_dirty then recompute_access_touch() end
  tally()
  touch(i)                                -- and its neighbours: roads and water join up
  for d = 0, 3 do
    local j = neighbour(i, d)
    if j then touch(j) end
  end
  top_dirty, bar_dirty = true, true
  return true
end

-- ======================================================================= the months
local function grow()
  local seen = false
  for i = 1, N * N do
    local k = kind[i]
    if k >= HOME and k <= WORK and not fires[i] then
      local l = lvl[i]
      local d = k == HOME and T.rd or k == SHOP and T.cd or T.id
      if not served[i] then
        if l > 0 and math.random() < 0.2 then lvl[i] = l - 1; touch(i) end
      else
        local cap = level_cap(i, k)
        if l > cap and math.random() < 0.08 then
          lvl[i] = l - 1; touch(i)
        elseif d > 0 and l < cap and math.random() < 0.02 + d * 0.12 then
          lvl[i] = l + 1; touch(i)
          if l == 0 then var[i] = math.random(0, 127) end
          local gx, gy = cell_xy(i)
          local sx, sy = cell_screen(gx, gy)
          if sx > 0 and sx < 288 and sy > 0 and sy < VIEW_H then seen = true end
        elseif d < -0.5 and l > 0 and math.random() < 0.04 then
          lvl[i] = l - 1; touch(i)
        end
      end
    end
  end
  return seen
end

-- fires: a building or a wood catches fire now and then. A month later a
-- fire station within reach has put it out; without one it burns down and
-- may catch its neighbours. Bulldozing a burning cell makes a firebreak.
local function burnable(i)
  local k = kind[i]
  return k == TREES or (k >= HOME and k <= WORK and lvl[i] > 0)
end

local function fire_month()
  local saved, lost, spread = 0, 0, {}
  for i in pairs(fires) do
    if covered(i) then
      saved = saved + 1
    else
      if kind[i] == TREES then kind[i] = GRASS else lvl[i] = 0; lost = lost + 1 end
      touch(i)
      for d = 0, 3 do
        local j = neighbour(i, d)
        if j and not fires[j] and burnable(j) then
          if math.random() < (kind[j] == TREES and 0.35 or 0.5) then spread[#spread + 1] = j end
        end
      end
    end
  end
  for i in pairs(fires) do fires[i] = nil end
  -- new fires: works are the likeliest, then taller buildings
  local new, wild, woods = 0, 0, 0
  local function light(i)
    fires[i] = true
    if kind[i] == TREES then woods = woods + 1
    elseif covered(i) then new = new + 1
    else wild = wild + 1 end
  end
  for i = 1, N * N do
    local k = kind[i]
    local p = k == TREES and 0.0001 or k == WORK and 0.0016 * lvl[i]
              or (k == HOME or k == SHOP) and 0.0008 * lvl[i] or 0
    if p > 0 and math.random() < p then light(i) end
  end
  for _, j in ipairs(spread) do
    if burnable(j) and not fires[j] then light(j) end
  end
  if wild > 0 then
    say("FIRE! NO STATION NEAR - BUILD ONE", 240); sfx("fire")
  elseif new > 0 then
    say("FIRE! THE BRIGADE IS ON ITS WAY", 150); sfx("fire")
  elseif woods > 0 and lost == 0 then
    say("A WOOD IS ON FIRE", 150); sfx("fire")
  elseif lost > 0 then
    say(lost == 1 and "A FIRE HAS BURNT A LOT DOWN" or lost .. " LOTS HAVE BURNT DOWN", 180)
  elseif saved > 0 then
    say("THE BRIGADE HAS PUT THE FIRE OUT", 120)
  end
end

local function month()
  if access_dirty then recompute_access_touch() end
  tally()
  if grow() then sfx("grow") end
  tally()
  T.money = T.money + T.income
  T.month = T.month + 1
  if T.month > 12 then
    T.month = 1; T.year = T.year + 1
    local inc = "$" .. commas(math.floor(T.income + 0.5))
    if T.won then
      say(T.year .. ": " .. inc .. " A MONTH AFTER UPKEEP", 240)
    else
      local left = GOAL_YEAR - T.year
      say(T.year .. ": " .. (left == 1 and "1 YEAR" or left .. " YEARS") .. " LEFT, " .. inc .. " A MONTH", 240)
      if left <= 0 then T.over = "time" end
    end
  end
  fire_month()
  tally()
  if T.money < 0 then
    T.debt = T.debt + 1
    if not T.won then
      local left = DEBT_MONTHS - T.debt
      if left <= 0 then T.over = "broke"
      else say("IN DEBT! " .. left .. " MONTHS TO PAY IT OFF", 240); sfx("error") end
    end
  else
    T.debt = 0
  end
  local rank = 1
  for r = 1, #RANKS do if T.pop >= RANKS[r][1] then rank = r end end
  if rank > T.rank then
    T.rank = rank
    local grant = 500 * (rank - 1)
    T.money = T.money + grant
    sfx("rank")
    if rank == #RANKS and not T.won then
      T.won = true; T.over = "won"
    else
      say("NOW A " .. RANKS[rank][2] .. "! A GRANT OF $" .. commas(grant), 300)
    end
  end
  top_dirty, bar_dirty = true, true
end

-- ======================================================================= traffic and smoke
local puffs = {}
local MAX_CARS, MAX_PUFFS = 20, 8
local PUFF_SPR = 1
for n = 1, MAX_CARS do drawn[n] = {} end
local LANE = { [0] = { 3, -1 }, { 3, 1 }, { -3, 1 }, { -3, -1 } }
local mode = "title"
-- may a sprite at x, y (in the map's coordinates) be shown? Not over the bars
-- or the title's panels
local function sprite_ok(x, y)
  if x <= -8 or x >= 320 then return false end
  if mode == "title" then
    local sy = y + view_y
    return not (sy > 6 and sy < 82 and x > 40 and x < 278) and sy < 178
  end
  return y > 4 and y < VIEW_H - 8
end

-- may a car be drawn at x, y? Anywhere in the view (it is clipped), but
-- never under the title's panels, which a repair would rub out
local function car_ok(x, y)
  if x <= -8 or x >= 320 or y <= -8 or y >= view_h then return false end
  if mode == "title" then
    return not (x + 8 > 46 and x < 278 and y + 8 > 8 and y < 82) and y < 172
  end
  return true
end

local function new_car()
  if #road_list < 4 then return nil end
  local i = road_list[math.random(#road_list)]
  return { i = i, j = i, d = math.random(0, 3), t = 1, len = 1, look = math.random(0, 3) }
end

local function next_leg(c)
  c.i = c.j
  local opts = {}
  for d = 0, 3 do
    local j = neighbour(c.i, d)
    if j and conn[j] and d ~= (c.d + 2) % 4 then opts[#opts + 1] = d end
  end
  if #opts == 0 then
    local j = neighbour(c.i, (c.d + 2) % 4)
    if j and conn[j] then opts[1] = (c.d + 2) % 4 end
  end
  if #opts == 0 then return false end
  c.d = opts[math.random(#opts)]
  c.j = neighbour(c.i, c.d)
  c.t, c.len = 0, 20 + math.random(0, 6)
  return true
end

local function update_traffic(running)
  local want = math.min(MAX_CARS, (T.pop + T.shop_jobs + T.work_jobs) // 30)
  if #road_list < 4 then want = 0 end
  while #cars < want do
    local c = new_car()
    if not c then break end
    cars[#cars + 1] = c
  end
  while #cars > want do cars[#cars] = nil end
  for d in pairs(car_at) do car_at[d] = nil end
  for n = 1, MAX_CARS do
    local c = cars[n]
    if c then
      if not conn[c.i] or not conn[c.j] then cars[n] = new_car(); c = cars[n] end
    end
    if c then
      if running then
        c.t = c.t + 1
        if c.t >= c.len and not next_leg(c) then c.t = c.len end
      end
      local ax, ay = cell_xy(c.i)
      local bx, by = cell_xy(c.j)
      local f = c.len > 0 and c.t / c.len or 0
      local x0, y0 = cell_screen(ax, ay)
      local x1, y1 = cell_screen(bx, by)
      c.x = math.floor(x0 + (x1 - x0) * f + 0.5) + 12 + LANE[c.d][1]
      c.y = math.floor(y0 + (y1 - y0) * f + 0.5) + 2 + LANE[c.d][2]
      c.fl = c.d % 2 == 1
      c.spr = SPRITE["car" .. (c.look + 1)]
      c.vis = car_ok(c.x, c.y)
      if c.vis then
        local d = f < 0.5 and ax + ay or bx + by   -- the diagonal of the cell it is mostly on
        local list = car_at[d]
        if not list then list = {}; car_at[d] = list end
        list[#list + 1] = n
      end
    end
  end
end

local function update_puffs(running)
  if running and #work_list > 0 and #puffs < MAX_PUFFS and math.random() < 0.06 then
    local i = work_list[math.random(#work_list)]
    if kind[i] == WORK and lvl[i] > 0 then
      local a = building_pic(i)
      puffs[#puffs + 1] = { i = i, oy = pic_top(a) + 4, ox = 12 + math.random(0, 8), t = 0 }
    end
  end
  for n = 1, MAX_PUFFS do
    local p = puffs[n]
    local shown = false
    if p then
      if running then p.t = p.t + 1 end
      if p.t > 48 or kind[p.i] ~= WORK then
        table.remove(puffs, n); p = puffs[n]
      end
    end
    if p then
      local gx, gy = cell_xy(p.i)
      local sx, sy = cell_screen(gx, gy)
      local x = sx + p.ox + p.t // 8
      local y = sy + p.oy - p.t // 3
      if sprite_ok(x, y) then
        sprite(PUFF_SPR + n - 1, SPRITE.puff, x, view_y + y, 0x00, 0)
        shown = true
      end
    end
    if not shown then hide(PUFF_SPR + n - 1) end
  end
end

-- flames over whatever is burning, two to a fire
local FIRE_SPR, MAX_FLAMES = PUFF_SPR + MAX_PUFFS, 24
local function update_fires()
  local n = 0
  for i in pairs(fires) do
    local gx, gy = cell_xy(i)
    local sx, sy = cell_screen(gx, gy)
    local top = kind[i] == TREES and -10 or lvl[i] > 0 and pic_top(building_pic(i)) + 2 or -2
    for f = 0, 1 do
      local x, y = sx + 7 + f * 10, sy + top + f * 3
      if n < MAX_FLAMES and sprite_ok(x, y) then
        local spr = (now // 5 + f + i) % 2 == 0 and SPRITE.fire1 or SPRITE.fire2
        sprite(FIRE_SPR + n, spr, x, view_y + y, 0x00, (now // 10 + f) % 2)
        n = n + 1
      end
    end
  end
  for k = n, MAX_FLAMES - 1 do hide(FIRE_SPR + k) end
end

local function hide_all()
  for n = 0, FIRE_SPR + MAX_FLAMES do hide(n) end
end

-- ======================================================================= screens
local title_map = 1
local help_page = 1

local function panel(x, y, w, h)
  fill(x + 3, y + 3, w, h, C.SKY2)
  fill(x, y, w, h, C.PANEL)
  fill(x, y, w, 1, C.EDGE); fill(x, y + h - 1, w, 1, C.EDGE)
  fill(x, y, 1, h, C.EDGE); fill(x + w - 1, y, 1, h, C.EDGE)
end

local function centred(s, y, fg, bg) text(s, 160 - #s * 4, y, fg, bg) end

-- the title's backdrop: a little town laid out and left to grow for some years
local function demo_town()
  local function put(gx, gy, k)
    if not inside(gx, gy) then return end
    local i = idx(gx, gy)
    if kind[i] == WATER and k ~= ROAD then return end
    kind[i] = k; lvl[i] = 0
  end
  for gx = 0, 18 do put(gx, HIGHWAY_Y, ROAD) end
  for gy = HIGHWAY_Y - 6, HIGHWAY_Y + 6 do put(9, gy, ROAD); put(15, gy, ROAD) end
  for gy = HIGHWAY_Y - 6, HIGHWAY_Y + 6 do
    for gx = 7, 17 do
      local i = idx(gx, gy)
      if kind[i] ~= ROAD and kind[i] ~= WATER then
        local k = (gx >= 16 or gx <= 7) and HOME or (math.abs(gy - HIGHWAY_Y) <= 1 and SHOP)
                  or (gy > HIGHWAY_Y + 3 and gx > 10 and WORK) or HOME
        put(gx, gy, k)
      end
    end
  end
  put(12, HIGHWAY_Y - 3, PARK); put(12, HIGHWAY_Y + 3, PARK)
  recompute_access()
  for _ = 1, 72 do
    tally(); grow()
  end
  tally()
end

local function title_prompt()
  local on = (now // 30) % 2 == 0
  centred("PRESS START", 198, on and C.YELLOW or C.PANEL, C.PANEL)
end

local function draw_title()
  map_dirty = false
  view_y, view_h = 0, 240
  draw_map()
  target(0, 240)
  panel(48, 10, 224, 66)
  big("BOROUGH", 78, 18, 3, C.SKY2)
  big("BOROUGH", 76, 16, 3, C.YELLOW)
  centred("A SMALL TOWN BUILDER", 50, C.WHITE, C.PANEL)
  centred("TILES BY KENNEY.NL", 62, C.DIM, C.PANEL)
  panel(72, 180, 176, 46)
  centred("<  MAP " .. title_map .. "  >", 186, C.GREY, C.PANEL)
  title_prompt()
  centred("START IN GAME: HELP", 212, C.DIM, C.PANEL)
end

local function show_title()
  mode = "title"
  hide_all()
  cars, puffs = {}, {}
  for d in pairs(car_at) do car_at[d] = nil end
  for i in pairs(fires) do fires[i] = nil end
  generate(title_map * 7919)
  new_town()
  demo_town()
  centre_on(12, HIGHWAY_Y)
  camx, camy = tcamx, tcamy + 12
  draw_title()
end

local HELP = {
  { "HOW TO PLAY",
    "",
    "GROW THE TOWN TO 4,000 PEOPLE",
    "BEFORE 1930. SOONER WINS A BETTER",
    "MEDAL: GOLD IN UNDER 15 YEARS.",
    "",
    "LAY ROADS FROM THE ONE COMING IN,",
    "THEN MARK OUT LOTS BESIDE THEM:",
    "GREEN HOMES, BLUE SHOPS, YELLOW",
    "WORKS. A LOT ONLY BUILDS UP WITH A",
    "ROAD WITHIN 2 TILES THAT LEADS OFF",
    "THE MAP. THE BARS AT BOTTOM RIGHT",
    "SHOW WHAT THE TOWN WANTS." },
  { "GROWING TALLER",
    "",
    "HOMES COME WHEN THERE ARE JOBS.",
    "SHOPS NEED CUSTOMERS. WORKS GROW",
    "WITH THE TOWN.",
    "",
    "PARKS, WATER AND TREES NEARBY LET",
    "HOMES AND SHOPS GROW TALLER. WORKS",
    "NEXT DOOR HOLD HOMES BACK.",
    "",
    "TALL HOMES ALSO NEED A BIG TOWN:",
    "100 PEOPLE FOR 2 STOREYS, 500",
    "FOR 3." },
  { "FIRE AND MONEY",
    "",
    "BUILDINGS CATCH FIRE, WORKS MOST.",
    "A FIRE STATION ($200) PUTS OUT",
    "FIRES 5 TILES AROUND IT; WITHOUT",
    "ONE A FIRE BURNS THE LOT DOWN AND",
    "SPREADS. BULLDOZE A FIREBREAK.",
    "",
    "TAXES COME IN MONTHLY. ROADS, PARKS",
    "AND STATIONS ($20) COST UPKEEP.",
    "A YEAR IN DEBT AND THE COUNCIL",
    "VOTES YOU OUT." },
  { "CONTROLS",
    "",
    "D-PAD   MOVE ALONG THE STREETS",
    "        (UP GOES UP AND RIGHT)",
    "A       BUILD - HOLD TO PAINT",
    "B       BULLDOZE - HOLD TO PAINT",
    "L R     CHANGE TOOL",
    "Y       PAUSE / NORMAL / FAST",
    "SELECT  MUSIC ON AND OFF",
    "START   THIS HELP",
    "",
    "KEYS: ARROWS, X BUILD, Z DOZE,",
    "Q W TOOL, A SPEED, RETURN HELP" },
}

local function draw_end()
  target(0, 240)
  panel(36, 62, 248, 108)
  local o = T.over
  local function head(s, c) big(s, 160 - #s * 8 + 1, 73, 2, C.SKY2); big(s, 160 - #s * 8, 72, 2, c) end
  if o == "won" then
    local y = T.year - 1900
    local medal, mc = "BRONZE", C.ORANGE
    if y < 15 then medal, mc = "GOLD", C.YELLOW elseif y < 22 then medal, mc = "SILVER", C.WHITE end
    head("A CAPITAL!", C.YELLOW)
    centred(commas(T.pop) .. " PEOPLE IN " .. y .. " YEARS", 98, C.WHITE, C.PANEL)
    centred("THE " .. medal .. " MEDAL", 112, mc, C.PANEL)
    centred("A: KEEP BUILDING", 138, C.GREY, C.PANEL)
    centred("START: TITLE", 152, C.GREY, C.PANEL)
  else
    if o == "time" then
      head("TIME'S UP", C.RED)
      centred("IT IS " .. GOAL_YEAR .. " AND THE TOWN HAS", 98, C.WHITE, C.PANEL)
      centred(commas(T.pop) .. " PEOPLE, NOT " .. commas(GOAL_POP) .. ".", 112, C.WHITE, C.PANEL)
    else
      head("BANKRUPT", C.RED)
      centred("A YEAR IN DEBT, AND THE", 98, C.WHITE, C.PANEL)
      centred("COUNCIL HAS VOTED YOU OUT.", 112, C.WHITE, C.PANEL)
    end
    centred("START: TRY AGAIN", 145, C.GREY, C.PANEL)
  end
end

local function draw_help()
  target(0, 240)
  panel(14, 24, 292, 184)
  local page = HELP[help_page]
  centred(page[1], 32, C.YELLOW, C.PANEL)
  for n = 2, #page do text(page[n], 24, 40 + n * 10, C.WHITE, C.PANEL) end
  centred("< PAGE " .. help_page .. " OF " .. #HELP .. " >   START: BACK", 194, C.GREY, C.PANEL)
end

local function start_game()
  mode = "play"
  view_y, view_h = VIEW_Y, VIEW_H
  hide_all()
  cars, puffs = {}, {}
  for d in pairs(car_at) do car_at[d] = nil end
  for i in pairs(fires) do fires[i] = nil end
  generate(title_map * 7919)
  new_town()
  recompute_access()
  tally()
  centre_on(T.cx + 4, T.cy)
  camx, camy = tcamx, tcamy
  map_dirty, top_dirty, bar_dirty = true, true, true
  sfx("start")
  say("GROW TO " .. commas(GOAL_POP) .. " PEOPLE BY " .. GOAL_YEAR .. "!", 300)
end

-- ======================================================================= input
local held_t = {}
local function repeat_btn(b)
  if btn(b) then
    held_t[b] = (held_t[b] or 0) + 1
    local t = held_t[b]
    return t == 1 or (t > 12 and t % 3 == 0)
  end
  held_t[b] = 0
  return false
end

local last_paint = nil
local function play_input()
  local moved = false
  local nx, ny = T.cx, T.cy
  if repeat_btn(UP) then ny = ny - 1 end
  if repeat_btn(DOWN) then ny = ny + 1 end
  if repeat_btn(LEFT) then nx = nx - 1 end
  if repeat_btn(RIGHT) then nx = nx + 1 end
  nx = math.max(0, math.min(N - 1, nx)); ny = math.max(0, math.min(N - 1, ny))
  if nx ~= T.cx or ny ~= T.cy then T.cx, T.cy = nx, ny; moved = true; bar_dirty = true end

  if btnp(L) then T.tool = (T.tool - 2) % #TOOLS + 1; sfx("tool"); bar_dirty = true; msg = nil end
  if btnp(R) then T.tool = T.tool % #TOOLS + 1; sfx("tool"); bar_dirty = true; msg = nil end
  if btnp(Y) then T.speed = (T.speed + 1) % 3; sfx("speed"); top_dirty = true end
  if btnp(SELECT) then
    music_on = not music_on
    if not music_on then quiet(0); quiet(1); quiet(2) end
    say(music_on and "MUSIC ON" or "MUSIC OFF", 90)
  end

  -- building: on the press, then on every new cell while held
  local here = idx(T.cx, T.cy)
  if btnp(A) then apply(T.tool, false); last_paint = here
  elseif btn(A) and here ~= last_paint then apply(T.tool, true); last_paint = here
  elseif btnp(B) then apply(T_DOZE, false); last_paint = here
  elseif btn(B) and here ~= last_paint then apply(T_DOZE, true); last_paint = here
  elseif not btn(A) and not btn(B) then last_paint = nil end

  -- keep the cursor well inside the view
  if moved then
    local sx, sy = cell_screen(T.cx, T.cy)
    if sx < 40 or sx > 248 or sy < 28 or sy > VIEW_H - 44 then centre_on(T.cx, T.cy) end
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

function update()
  now = now + 1
  for n = #events, 1, -1 do
    if events[n][1] <= now then local e = table.remove(events, n); e[2]() end
  end
  music_tick()

  if mode == "title" then
    local m = title_map
    if btnp(LEFT) then title_map = title_map > 1 and title_map - 1 or 99 end
    if btnp(RIGHT) then title_map = title_map < 99 and title_map + 1 or 1 end
    if m ~= title_map then sfx("page"); show_title() end
    if btnp(START) then start_game() end
    return
  end

  if mode == "over" then
    if T.over == "won" and btnp(A) then
      T.over = nil; mode = "play"
      map_dirty, top_dirty, bar_dirty = true, true, true
      sfx("page"); say("NO MORE DEADLINE: BUILD AWAY!", 240)
    elseif btnp(START) then
      sfx("page"); show_title()
    end
    return
  end

  if mode == "help" then
    if btnp(LEFT) and help_page > 1 then help_page = help_page - 1; sfx("page"); draw_help() end
    if btnp(RIGHT) and help_page < #HELP then help_page = help_page + 1; sfx("page"); draw_help() end
    if btnp(START) or btnp(B) or btnp(A) then
      mode = "play"; map_dirty, top_dirty, bar_dirty = true, true, true; sfx("page")
    end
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
  if msg then msg_t = msg_t - 1; if msg_t <= 0 then msg = nil; bar_dirty = true end end
  local per = SPEEDS[T.speed]
  if per > 0 then
    T.tick = T.tick + 1
    if T.tick >= per then
      T.tick = 0; month()
      if T.over then
        mode = "over"
        hide_all()
        draw_top(); top_dirty = false
        draw_end()
        sfx(T.over == "won" and "rank" or "lost")
      end
    end
  end
end

function draw()
  if mode == "title" then
    if now % 30 == 0 then title_prompt() end
    update_traffic(true)
    refresh_cars()
    update_puffs(true)
    return
  end
  if mode ~= "play" then return end
  -- glide the camera towards where it is heading
  local dx, dy = 0, 0
  if camx ~= tcamx or camy ~= tcamy then
    local function step(a, b)
      local d = b - a
      if d == 0 then return a end
      local s = d // 3
      if math.abs(s) < 4 then s = math.abs(d) < 4 and d or (d > 0 and 4 or -4) end
      return a + s
    end
    local ox, oy = camx, camy
    camx, camy = step(camx, tcamx), step(camy, tcamy)
    dx, dy = camx - ox, camy - oy
  end
  local running = T.speed > 0
  update_traffic(running)
  local full = map_dirty                  -- the whole screen is drawn again
  if map_dirty then
    draw_map(); map_dirty = false
    for i in pairs(touched) do touched[i] = nil end
  else
    if dx ~= 0 or dy ~= 0 then shift_map(dx, dy) end
    repair_touched()
    refresh_cars()
  end
  if top_dirty then draw_top(full); top_dirty = false end
  if bar_dirty then draw_bar(full); bar_dirty = false end

  -- the cursor: white, yellow while painting, red where the tool cannot go
  local sx, sy = cell_screen(T.cx, T.cy)
  local i = idx(T.cx, T.cy)
  local tool = btn(B) and T_DOZE or T.tool
  local cost, why = check(tool, i)
  local p = (math.sin(now / 8) + 1) / 2
  if why then setpal(C.CURSOR, 255, 90 + math.floor(p * 60), 80)
  elseif btn(A) or btn(B) then setpal(C.CURSOR, 255, 220, 90)
  else local v = 200 + math.floor(p * 55); setpal(C.CURSOR, v, v, v) end
  sprite(0, SPRITE.cursor, sx, VIEW_Y + sy, 0x06, 0)
  update_puffs(running)
  update_fires()
end

-- a hook for tests that play the town without the screen (nil on the console)
if TEST then
  TEST({ state = function() return T end, start = start_game, month = month, kind = kind, lvl = lvl,
         served = served, N = N, HIGHWAY_Y = HIGHWAY_Y,
         build = function(tool, gx, gy) T.cx, T.cy = gx, gy; return apply(tool, true) end })
end
