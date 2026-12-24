package "main"
function init()
  local total = 0
  for i = 1, 4 do
    total = total + i
  end
  local a = flua.args()
  local argc2 = os.argc()
  local a1 = os.argv(1)
  print("TOTAL", total, "argc", #a, a[1], "osargc", argc2, "osargv1", a1)
  flua.set_exit(7)
  return 0
end
function fini()
  print("FINI")
  return 0
end
