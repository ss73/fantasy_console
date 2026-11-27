-- A deliberately broken Lua cart: draw() calls a function that does not exist.
function draw()
  cls(1)
  not_a_function(42)
end
