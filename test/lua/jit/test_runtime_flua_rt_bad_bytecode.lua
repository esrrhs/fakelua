
package "rt_bc_test"
function run_bad_bc()
    flua_rt.set_log_level(4)
    local vm = flua_rt.create_vm(4, {"arg1", "arg2"})
    local ok1, err1 = flua_rt.load_bc(vm, "BADMAGIC", "bad.lua")
    local ok2, err2 = flua_rt.load_bc(999999, "BADMAGIC", "bad.lua")
    flua_rt.destroy_vm(vm)
    flua_rt.destroy_vm(999999)
    if (not ok1) and err1 ~= nil and (not ok2) and err2 ~= nil then
        return 1
    end
    return 0
end
