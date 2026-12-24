package "main"
function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
function init()
  print(fib(10))
  flua.set_exit(0)
  return 0
end
function update() return 0 end
function fini() return 0 end
