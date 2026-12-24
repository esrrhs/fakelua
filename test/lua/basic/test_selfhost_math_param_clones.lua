package "main"
function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
function scale_widen(x, x_in)
  x = x * 1.25
  x_in = x_in * 1.5
  return x + x_in
end
function init()
  print(fib(10))
  print(scale_widen(3, 5))
  flua.set_exit(0)
  return 0
end
function update() return 0 end
function fini() return 0 end
