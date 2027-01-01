-- padtest.lua - both pad slots drawn as SNES-style pads, lit as their buttons are pressed.
-- title: Pad Test
--
-- A diagnostic: each button lights up while it is held (the face buttons sink), and the line under each pad names
-- what is held, so a sticking or dead button shows at once. Slot 1 is btn(b) (with the keyboard's
-- arrows, X and Z), slot 2 btn(b, 2), whatever fills the slots (SNES ports, USB, Bluetooth: the
-- system menu's Controllers page assigns them). Start + Select held for a second opens the system
-- menu, as everywhere.

local floor, sqrt, max, min = math.floor, math.sqrt, math.max, math.min

-- colours
local BG, BODY, SHADE, DARK, LIT, PILL, INK, DIM = 0, 1, 2, 3, 4, 5, 6, 7
local FACE = {                     -- each face button: its letter, dim colour, lit colour, place
  { name = "X", dim = 8,  lit = 9,  dx = 0,   dy = -16 },
  { name = "A", dim = 10, lit = 11, dx = 16,  dy = 0 },
  { name = "B", dim = 12, lit = 13, dx = 0,   dy = 16 },
  { name = "Y", dim = 14, lit = 15, dx = -16, dy = 0 },
}

local SPAN = {}                    -- SPAN[r][j]: a disc of radius r's half width, j rows from its middle
local function spans(r)
  if not SPAN[r] then
    local t = {}
    for j = 0, r do t[j] = floor(sqrt((r + 0.5) ^ 2 - j * j)) end
    SPAN[r] = t
  end
  return SPAN[r]
end

-- A filled disc, a row at a time (so it is round), cut to x0..x1 and to rows above ymax if given
local function disc(x, y, r, c, x0, x1, ymax)
  local t = spans(r)
  local j = -r
  local last = ymax and min(r, ymax - y) or r
  while j <= last do
    local w = t[j < 0 and -j or j]
    local k = j                      -- rows of the same width go in one rect
    while k < last and t[(k + 1) < 0 and -(k + 1) or (k + 1)] == w do k = k + 1 end
    local a, b = x - w, x + w
    if x0 then a = max(a, x0) end
    if x1 then b = min(b, x1) end
    if b >= a then rect(a, y + j, b - a + 1, k - j + 1, c) end
    j = k + 1
  end
end

local function pill(x, y, c)       -- Select and Start: a short bar leaning right
  tri(x, y + 6, x + 4, y, x + 18, y, c)
  tri(x, y + 6, x + 18, y, x + 14, y + 6, c)
end

local NAMES = { { "UP", UP }, { "DOWN", DOWN }, { "LEFT", LEFT }, { "RIGHT", RIGHT }, { "SELECT", SELECT },
                { "START", START }, { "Y", Y }, { "X", X }, { "B", B }, { "A", A }, { "L", L }, { "R", R } }

local function held(slot)          -- the names of what is held, or "-"
  local s = ""
  for _, n in ipairs(NAMES) do
    if btn(n[2], slot) then s = s .. (s == "" and "" or " ") .. n[1] end
  end
  return s == "" and "-" or s
end

local function pad(slot, cx, cy)
  local function on(b) return btn(b, slot) end
  local lx, rx = cx - 60, cx + 60  -- the lobes' centres
  -- the shoulder buttons, behind the body: the lobes' top edges, raised, over their outer halves
  disc(lx, cy - 4, 38, on(L) and LIT or SHADE, lx - 40, lx + 12, cy - 22)
  disc(rx, cy - 4, 38, on(R) and LIT or SHADE, rx - 12, rx + 40, cy - 22)
  -- the body: two round lobes and the middle, its lower edge in shade
  disc(lx, cy + 2, 38, SHADE)
  disc(rx, cy + 2, 38, SHADE)
  rect(lx, cy + 2, rx - lx, 38, SHADE)
  disc(lx, cy, 38, BODY)
  disc(rx, cy, 38, BODY)
  rect(lx, cy - 38, rx - lx, 77, BODY)
  -- the D-pad: a dark well, the cross, then each held arm lit in place
  disc(lx, cy, 25, SHADE)
  rect(lx - 7, cy - 21, 15, 43, DARK)
  rect(lx - 21, cy - 7, 43, 15, DARK)
  local arms = { { UP, -7, -21 }, { DOWN, -7, 8 }, { LEFT, -21, -7 }, { RIGHT, 8, -7 } }
  for _, a in ipairs(arms) do
    if on(a[1]) then rect(lx + a[2], cy + a[3], a[2] == -7 and 15 or 14, a[2] == -7 and 14 or 15, LIT) end
  end
  -- Select and Start
  pill(cx - 28, cy + 8, on(SELECT) and LIT or PILL)
  pill(cx + 8, cy + 8, on(START) and LIT or PILL)
  text("SEL", cx - 31, cy + 20, DIM)
  text("START", cx - 3, cy + 20, DIM)
  text("PAD " .. slot, cx - 20, cy - 16, INK)
  -- the face buttons: a dark well, then each button, sunk a pixel and lit while held
  disc(rx, cy, 30, SHADE)
  for _, f in ipairs(FACE) do
    local x, y, down = rx + f.dx, cy + f.dy, on(_G[f.name])
    if down then
      disc(x, y + 1, 9, f.lit)
    else
      disc(x, y + 1, 9, DARK)
      disc(x, y, 9, f.dim)
    end
    text(f.name, x - 3, y - 3 + (down and 1 or 0), down and DARK or INK)
  end
end

function init()
  pal(BG, 22, 24, 52)
  pal(BODY, 196, 196, 204)
  pal(SHADE, 132, 132, 148)
  pal(DARK, 46, 46, 54)
  pal(LIT, 255, 232, 96)
  pal(PILL, 92, 92, 104)
  pal(INK, 236, 236, 244)
  pal(DIM, 150, 150, 180)
  pal(8, 56, 78, 170)  pal(9, 110, 160, 255)      -- X blue
  pal(10, 160, 34, 44) pal(11, 255, 84, 92)       -- A red
  pal(12, 170, 146, 24) pal(13, 255, 228, 72)     -- B yellow
  pal(14, 34, 120, 56) pal(15, 90, 220, 120)      -- Y green
end

local shown, redraw = nil, 2

function update()
  local now = held(1) .. "/" .. held(2)
  if now ~= shown then shown, redraw = now, 2 end
end

function draw()                    -- only when something changed: once into each of the two buffers
  if redraw == 0 then return end
  redraw = redraw - 1
  cls(BG)
  text("PAD TEST", 128, 4, INK)
  pad(1, 160, 66)
  text(held(1), 160 - #held(1) * 4, 112, LIT)
  pad(2, 160, 170)
  text(held(2), 160 - #held(2) * 4, 216, LIT)
  text("START+SELECT HELD: SYSTEM MENU", 40, 230, DIM)
end
