package "main"
function init()
  local t = { x = 1, y = 2 }
  print(t.x + t.y)
  flua.set_exit(0)
  return 0
end
function update() return 0 end
function fini() return 0 end
