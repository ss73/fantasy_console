-- bars.lua - raster bars, music and sound effects in a Lua cart.
-- title: Raster Bars
--
-- raster(line, fn) runs fn as the picture reaches a line; pal() in it changes the colour shown
-- from that line on, so colour 0 (the background) is set again every 4 lines, a bar of colour
-- moving down the screen. Each callback moves the next one 4 lines further down. music() plays
-- the cart's MUS chunk (bars.mus), sfx() a sound effect from it, sample() a PCM sample.
-- Keyboard: X (pad A) a sound effect, Z (pad B) a drum sample, Enter (Start) stops the music.

local SONG_LOOP, SFX_ZAP = 0, 1
local SAMPLE_SNARE = 1
local STEP = 4                      -- lines between colour changes

local t = 0
local playing = true

local function bar(line)
  -- a band of colour moves down: brightness from the distance to its centre
  local d = math.abs((line - t * 2) % 240 - 120)
  local v = math.max(40, 255 - d * 3)
  local hue = (line + t) // 30 % 3
  if hue == 0 then pal(0, v, v // 3, 0)
  elseif hue == 1 then pal(0, 0, v // 2, v)
  else pal(0, v // 2, 0, v) end
  raster(line + STEP < 240 and line + STEP or 0, bar)
end

function init()
  raster(0, bar)
  music(SONG_LOOP)
end

function update()
  t = t + 1
  if btnp(A) then sfx(SFX_ZAP) end
  if btnp(B) then sample(SAMPLE_SNARE) end
  if btnp(START) then
    playing = not playing
    if playing then music(SONG_LOOP) else music() end
  end
end

function draw()
  cls(0)
  local x = 104 + math.floor(math.sin(t / 20) * 60)
  rect(x - 4, 108, 120, 24, 1)
  text("RASTER BARS", x + 12, 116, 7)
  text(playing and "START: STOP MUSIC" or "START: PLAY MUSIC", 92, 220, 15)
end
