-- lampsolve.lua: proves every Lamplighter room can be finished.
--
--   lua tools/lampsolve.lua demos/lamplighter.lua [room]
--   ROUTE=1 lua tools/lampsolve.lua ...     also print the inputs of each route
--   NOPLAN=1, PRELIT=n, CRATE=x,y, LIMIT=n  trap checks: search without the room's
--       plan, with sconce n already lit or the first crate moved to x,y; a room
--       that should then be impossible reports NOT SOLVED
--
-- Loads the cart with the console's drawing and sound helpers stubbed out and
-- searches each room, best first and six frames at a time, over the inputs a
-- player has (walk left or right or stand, with or without a jump; climb up or
-- down; the lamp button), using the game's own step() for everything. A room
-- passes when the door is reached with every sconce lit. Needs a standalone
-- Lua 5.4 (the emulator's third_party/lua builds one:
-- cc -O2 -o lua $(ls third_party/lua/*.c | grep -v luac.c) -lm).
SIM = true
local function noop() end
for _, n in ipairs { "cls", "rect", "line", "tri", "text", "pal", "spr", "sprdef", "sound", "quiet",
                     "vpoke", "vcopy", "poke", "poke16" } do _G[n] = noop end
-- the cart's one asset, the levels file, read into a pretend VRAM
local vram = {}
vload = function(name, addr)
  assert(name == "levels")
  local data = assert(io.open((arg[1]:gsub("%.lua$", ".levels")), "rb")):read("a")
  for i = 1, #data do vram[addr + i - 1] = data:byte(i) end
  return #data
end
vpeek = function(a) return vram[a] or 0 end
peek = function() return 0 end
peek16 = peek
frame = function() return 0 end
btn = function() return false end
btnp = btn
B, Y, SELECT, START, UP, DOWN, LEFT, RIGHT, A, X, L, R = 1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048

dofile(arg[1])
local sim = _SIM
local only = tonumber(arg[2])

-- "crate 12 11 2; at 4 5" -> { {"crate", 12, 11, 2}, {"at", 4, 5} }
local function parse_plan(text)
  if not text or text == "" then return nil end
  local plan = {}
  for step in text:gmatch("[^;]+") do
    local t = {}
    for w in step:gmatch("%S+") do t[#t + 1] = tonumber(w) or w end
    plan[#plan + 1] = t
  end
  return plan
end
local K, LIMIT = tonumber(os.getenv("K") or 6), tonumber(os.getenv("LIMIT") or 3000000)

local function copy(t)
  if type(t) ~= "table" then return t end
  local c = {}
  for k, v in pairs(t) do c[k] = copy(v) end
  return c
end

local function key(s)
  local p = s.p
  local parts = {
    p.x // 3, p.y // 3, math.floor(p.vx * 2 + 0.5), math.floor(p.vy + 0.5),
    p.climb and 1 or 0, s.held and 1 or 0, s.held_act and 1 or 0, (p.wallc or 0) > 0 and 1 or 0,
    (p.wlock or 0) > 0 and 1 or 0,
  }
  local lit = 0
  for i in pairs(s.lit) do lit = lit | (1 << i) end
  parts[#parts + 1] = lit
  for _, b in ipairs(s.crates) do parts[#parts + 1] = b.x // 4; parts[#parts + 1] = b.y // 8 end
  for _, lp in ipairs(s.lamps) do
    if lp.held then parts[#parts + 1] = "H" else parts[#parts + 1] = (lp.x // 4) .. ":" .. (lp.y // 4) end
  end
  local solid = {}
  for k, v in pairs(s.solid) do if v then solid[#solid + 1] = k end end
  table.sort(solid)
  parts[#parts + 1] = table.concat(solid, ".")
  return table.concat(parts, ",")
end

local ACTIONS = {
  { name = "wait" }, { name = "left", l = true }, { name = "right", r = true },
  { name = "jump", jump = true }, { name = "jump-left", l = true, jump = true },
  { name = "jump-right", r = true, jump = true },
  { name = "up", u = true }, { name = "down", d = true }, { name = "lamp", act = true },
}

-- binary heap on .f
local function push(h, v)
  h[#h + 1] = v
  local i = #h
  while i > 1 do
    local j = i // 2
    if h[j].f <= h[i].f then break end
    h[i], h[j] = h[j], h[i]
    i = j
  end
end
local function pop(h)
  local top, last = h[1], h[#h]
  h[#h] = nil
  if #h > 0 then
    h[1] = last
    local i = 1
    while true do
      local l, r, m = i * 2, i * 2 + 1, i
      if l <= #h and h[l].f < h[m].f then m = l end
      if r <= #h and h[r].f < h[m].f then m = r end
      if m == i then break end
      h[i], h[m] = h[m], h[i]
      i = m
    end
  end
  return top
end

-- A room may carry a plan for the solver (the game ignores it): steps such as
-- {"crate", c, r [, i]} (crate i, default the first, on cell c,r), {"carry", c, r}
-- (holding a lamp at c,r), {"lamp", c, r [, i]} (lamp i put down at c,r) or
-- {"at", c, r}. The search follows them in order, then heads for unlit sconces
-- and the door.
local function holding(s)
  for _, lp in ipairs(s.lamps) do if lp.held then return lp end end
end

local function step_done(s, st)
  local kind, cx, cy = st[1], st[2] * 16 + 8, st[3] * 16 + 8
  local p, lp = s.p, s.lamps[st[4] or 1]
  local function near(x, y, d) return (x - cx) ^ 2 + (y - cy) ^ 2 <= d * d end
  if kind == "crate" then local b = s.crates[st[4] or 1]; return near(b.x + 8, b.y + 8, 6) end
  if kind == "carry" then return holding(s) and near(p.x + 4, p.y + 6, 12) end
  if kind == "lamp" then return not lp.held and near(lp.x + 4, lp.y + 4, 12) end
  return near(p.x + 4, p.y + 6, 12)
end

local function step_dist(s, st)
  local kind, cx, cy = st[1], st[2] * 16 + 8, st[3] * 16 + 8
  local p, lp = s.p, s.lamps[st[4] or 1]
  local px, py = p.x + 4, p.y + 6
  if kind == "crate" then
    local b = s.crates[st[4] or 1]
    local bx, by = b.x + 8, b.y + 8
    -- the player must get behind the crate, then the crate must move
    local side = cx < bx and 1 or -1
    return math.abs(bx - cx) * 3 + math.abs(by - cy) * 3 + math.abs(px - (bx + side * 12)) + math.abs(py - by)
  end
  if kind == "carry" and not holding(s) then
    local best = math.huge
    for _, l in ipairs(s.lamps) do best = math.min(best, math.abs(px - l.x - 4) + math.abs(py - l.y - 4)) end
    return 400 + best
  end
  if kind == "lamp" and lp.held then return math.abs(px - cx) + math.abs(py - cy) + 20 end
  return math.abs(px - cx) + math.abs(py - cy)
end

local function score(s, n, targets, plan, pi)
  if plan and pi <= #plan then
    return 100000 + (#plan - pi) * 2000 + step_dist(s, plan[pi]) + n * 0.5
  end
  local px, py = s.p.x + 4, s.p.y + 6
  local best = math.huge
  for i, t in ipairs(targets.sconces) do
    if not s.lit[i] then
      local d = math.sqrt((t.x - px) ^ 2 + (t.y - py) ^ 2)
      if d < best then best = d end
    end
  end
  if best == math.huge then best = math.sqrt((targets.door.x - px) ^ 2 + (targets.door.y - py) ^ 2) end
  return (#targets.sconces - s.nlit) * 1000 + best + n * 0.5
end

local function route(node)
  local list = {}
  while node.parent do list[#list + 1] = node.act; node = node.parent end
  local names, last, count = {}, nil, 0
  for i = #list, 0, -1 do
    local a = list[i]
    if a == last then count = count + 1
    else
      if last then names[#names + 1] = count > 1 and (last .. "x" .. count) or last end
      last, count = a, 1
    end
  end
  return table.concat(names, " ")
end

local ok_all = true
for i = 1, sim.count() do
  if not only or only == i then
    sim.load(i)
    local targets = sim.targets()
    -- trap checks: start with a sconce already lit, or the first crate moved
    if os.getenv("PRELIT") or os.getenv("CRATE") then
      local st = sim.state()
      if os.getenv("PRELIT") then st.lit[tonumber(os.getenv("PRELIT"))] = true; st.nlit = 1 end
      if os.getenv("CRATE") then
        local x, y = os.getenv("CRATE"):match("(%d+),(%d+)")
        st.crates[1].x, st.crates[1].y = tonumber(x), tonumber(y)
      end
      sim.step({})
    end
    local start = copy(sim.state())
    local plan = not os.getenv("NOPLAN") and parse_plan(sim.room(i).plan) or nil
    local heap = { { s = start, n = 0, f = 0, pi = 1 } }
    local seen = { [key(start) .. "/1"] = true }
    local best, solved, nodes = 0, nil, 0
    best_pi = 1
    while #heap > 0 and not solved and nodes < LIMIT do
      local node = pop(heap)
      for _, a in ipairs(ACTIONS) do
        local s = copy(node.s)
        sim.set_state(s)
        local ev
        for _ = 1, K do
          ev = sim.step(a)
          if ev then break end
        end
        nodes = nodes + 1
        local child = { s = s, n = node.n + 1, parent = node, act = a.name, pi = node.pi }
        while plan and child.pi <= #plan and step_done(s, plan[child.pi]) do child.pi = child.pi + 1 end
        if ev == "exit" then solved = child; break end
        if os.getenv("DEBUG") and child.pi > (best_pi or 1) then
          best_pi = child.pi
          local c = {}
          for _, b in ipairs(s.crates) do c[#c + 1] = b.x .. "," .. b.y end
          print("  plan step", child.pi - 1, "done at", s.p.x, s.p.y, "crates", table.concat(c, " "), "n", child.n)
        end
        if s.nlit > best then
          best = s.nlit
          if os.getenv("DEBUG") then
            local lit = {}
            for j in pairs(s.lit) do lit[#lit + 1] = j end
            print("  lit", table.concat(lit, ","), "at", s.p.x, s.p.y, "lamp", s.lamps[1] and (s.lamps[1].held and "held" or (s.lamps[1].x .. "," .. s.lamps[1].y)) or "-", "step", child.pi, "n", child.n)
          end
        end
        local k = key(s) .. "/" .. child.pi
        if not seen[k] then
          seen[k] = true
          child.f = score(s, child.n, targets, plan, child.pi)
          push(heap, child)
        end
      end
    end
    local name = sim.room(i).name
    if solved then
      print(string.format("room %2d %-18s solved, %.1f s of play (%d states searched)", i, name,
        solved.n * K / 60, nodes))
      if os.getenv("ROUTE") then print("   " .. route(solved)) end
    else
      ok_all = false
      print(string.format("room %2d %-18s NOT SOLVED: %d of %d sconces reached (%d states)", i, name,
        best, sim.sconces(), nodes))
    end
  end
end
os.exit(ok_all and 0 or 1)
