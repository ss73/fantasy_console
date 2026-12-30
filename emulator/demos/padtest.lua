-- padtest.lua - both pad slots drawn as SNES-style pads, lit as their buttons are pressed.
-- title: Pad Test
--
-- A diagnostic: each button lights up and sinks while it is held, and the line under each pad names
-- what is held, so a sticking or dead button shows at once. Slot 1 is btn(b) (with the keyboard's
-- arrows, X and Z), slot 2 btn(b, 2), whatever fills the slots (SNES ports, USB, Bluetooth: the
-- system menu's Controllers page assigns them). Start + Select held for a second opens the system
-- menu, as everywhere.

local floor, cos, sin, pi = math.floor, math.cos, math.sin, math.pi

-- colours
local BG, BODY, SHADE, DARK, LIT, PILL, INK, DIM = 0, 1, 2, 3, 4, 5, 6, 7
local FACE = {                     -- each face button: its letter, dim colour, lit colour, place
  { name = "X", dim = 8,  lit = 9,  dx = 0,   dy = -16 },
  { name = "A", dim = 10, lit = 11, dx = 16,  dy = 0 },
  { name = "B", dim = 12, lit = 13, dx = 0,   dy = 16 },
  { name = "Y", dim = 14, lit = 15, dx = -16, dy = 0 },
}

local ROUND = {}                   -- unit circle points, for the fans below
local function round_table(n)
  local t = {}
  for i = 0, n do t[i] = { cos(i * 2 * pi / n), sin(i * 2 * pi / n) } end
  return t
end

local function circle(x, y, r, c, n)   -- filled, as a fan of n triangles
  local t = ROUND[n]
  local px, py = x + r, y
  for i = 1, n do
    local qx, qy = floor(x + r * t[i][1] + 0.5), floor(y + r * t[i][2] + 0.5)
    tri(x, y, px, py, qx, qy, c)
    px, py = qx, qy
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
  -- the shoulder buttons, behind the body
  rect(lx - 30, cy - 44, 46, 12, on(L) and LIT or SHADE)
  rect(rx - 16, cy - 44, 46, 12, on(R) and LIT or SHADE)
  -- the body: two round lobes and the middle, its lower edge in shade
  circle(lx, cy + 2, 38, SHADE, 20)
  circle(rx, cy + 2, 38, SHADE, 20)
  rect(lx, cy - 34, rx - lx, 74, SHADE)
  circle(lx, cy, 38, BODY, 20)
  circle(rx, cy, 38, BODY, 20)
  rect(lx, cy - 38, rx - lx, 76, BODY)
  -- the D-pad: a dark well, the four arms and the middle
  circle(lx, cy, 25, SHADE, 16)
  local arms = { { UP, -7, -21 }, { DOWN, -7, 7 }, { LEFT, -21, -7 }, { RIGHT, 7, -7 } }
  rect(lx - 7, cy - 7, 14, 14, DARK)
  for _, a in ipairs(arms) do
    local down = on(a[1])
    rect(lx + a[2], cy + a[3] + (down and 1 or 0), 14, 14, down and LIT or DARK)
  end
  -- Select and Start
  pill(cx - 28, cy + 8, on(SELECT) and LIT or PILL)
  pill(cx + 8, cy + 8, on(START) and LIT or PILL)
  text("SEL", cx - 31, cy + 20, DIM)
  text("START", cx - 3, cy + 20, DIM)
  text("PAD " .. slot, cx - 20, cy - 16, INK)
  -- the face buttons: a dark well, then each button, sunk a pixel and lit while held
  circle(rx, cy, 30, SHADE, 16)
  for _, f in ipairs(FACE) do
    local x, y, down = rx + f.dx, cy + f.dy, on(_G[f.name])
    if down then
      circle(x, y + 1, 9, f.lit, 12)
    else
      circle(x, y + 1, 9, DARK, 12)
      circle(x, y, 9, f.dim, 12)
    end
    text(f.name, x - 3, y - 3 + (down and 1 or 0), down and DARK or INK)
  end
end

function init()
  ROUND[12], ROUND[16], ROUND[20] = round_table(12), round_table(16), round_table(20)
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

function update()
end

function draw()
  cls(BG)
  text("PAD TEST", 128, 4, INK)
  pad(1, 160, 66)
  text(held(1), 160 - #held(1) * 4, 112, LIT)
  pad(2, 160, 170)
  text(held(2), 160 - #held(2) * 4, 216, LIT)
  text("START+SELECT HELD: SYSTEM MENU", 40, 230, DIM)
end
