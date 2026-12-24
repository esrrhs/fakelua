
return 1
if true then
  return 2
elseif false then
  return 3
else
  return 4
end
while false do
  return 5
end
repeat
  return 6
until true
for i = 1, 2 do
  return 7
end
for k, v in pairs({}) do
  return 8
end
function nested()
  return 9
end
local function inner()
  return 10
end
