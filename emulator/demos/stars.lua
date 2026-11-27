-- stars.lua - the Lua personality on the same chips as the 6502.
-- title: Lua Starfield
--
-- Drawing helpers (cls, rect, line, tri, text) are blitter jobs on layer 0,
-- a double-buffered 4 bpp bitmap; spr() moves hardware sprites; poke() writes
-- the same I/O registers a 6502 program would. Keyboard: arrows move the ship,
-- X (pad A) fires a sound.

local stars = {}
local ship = { x = 152, y = 180 }
local shots = {}
local hue = 0

function init()
  for i = 1, 60 do
    stars[i] = { x = math.random(0, 319), y = math.random(0, 239), speed = math.random(1, 3) }
  end
  sprdef(0, {
    "......7777......",
    ".....777777.....",
    ".....711117.....",
    "....77111177....",
    "....77711777....",
    "...7777777777...",
    "..777777777777..",
    ".77777222277777.",
    "777777222277777.",
    "77..7777777..77.",
    "7...77....77..7.",
    "....88....88....",
    "....8......8....",
    "................",
    "................",
    "................",
  })
  pal(15, 40, 40, 90)       -- colour 15: dark blue mountains
end

function update()
  if btn(LEFT) and ship.x > 0 then ship.x = ship.x - 3 end
  if btn(RIGHT) and ship.x < 304 then ship.x = ship.x + 3 end
  if btn(UP) and ship.y > 20 then ship.y = ship.y - 2 end
  if btn(DOWN) and ship.y < 200 then ship.y = ship.y + 2 end
  if btnp(A) then
    shots[#shots + 1] = { x = ship.x + 7, y = ship.y }
    sound(0, 880, "saw", 50, 0x03, 0x02)
  end
  for _, s in ipairs(stars) do
    s.y = s.y + s.speed
    if s.y > 239 then s.y = 0; s.x = math.random(0, 319) end
  end
  for i = #shots, 1, -1 do
    shots[i].y = shots[i].y - 6
    if shots[i].y < 0 then table.remove(shots, i) end
  end
  hue = (hue + 1) % 64
end

function draw()
  cls(0)
  for _, s in ipairs(stars) do
    rect(s.x, s.y, 1, s.speed, s.speed == 3 and 1 or 12)
  end
  -- mountains
  tri(0, 239, 70, 170, 150, 239, 15)
  tri(110, 239, 200, 160, 290, 239, 15)
  tri(240, 239, 300, 190, 360, 239, 15)
  for _, s in ipairs(shots) do
    line(s.x, s.y, s.x, s.y + 6, 7)
  end
  spr(0, 0, ship.x, ship.y)
  text("LUA STARFIELD", 4, 4, 7)
  text("FRAME " .. frame() .. "  SHOTS " .. #shots, 4, 14, 3)
  -- the border colour comes straight from the VDP register, as on the 6502
  poke(0x9F29, 0)
end
