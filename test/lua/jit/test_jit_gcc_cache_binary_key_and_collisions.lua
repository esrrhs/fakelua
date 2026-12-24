function cache_binary_key(k) local t={["a\0b"]=42} return t[k] end
function cache_binary_static() return cache_binary_key("a\0b") end
function cache_collision(k)
 local t={ab=1,bA=2,c=3,d=4,e=5,f=6}
 t[k]=t[k]+10
 return t[k]
end
function cache_collisions() return cache_collision("ab")*100+cache_collision("bA") end
