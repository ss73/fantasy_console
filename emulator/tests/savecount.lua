-- savecount.lua - counts its own starts in its save (save() and saved()).
-- title: Save Count (Lua)
--
-- Start it twice: the second start shows 2. On the console the save is
-- /saves/savecount_lua.sav on the card.

local count, kept

function init()
  count = (tonumber(saved() or "") or 0) + 1
  kept = save(tostring(count))
end

function draw()
  cls(0)
  text("STARTS: " .. count, 8, 8, 15)
  if not kept then text("NOT SAVED", 8, 24, 2) end
end
