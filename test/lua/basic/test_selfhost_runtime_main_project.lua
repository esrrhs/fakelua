
package "main"
function init()
    local st = new_global_obj("rt_cli_st", "state")
    st.ticks = 0
    local acc = helper.make_acc(10)
    local args = os.args()
    print("INIT", helper.fib(8), acc(5), acc(7), #args, args[1] or "none")
    return 0
end
function update()
    local st = get_global_obj("rt_cli_st")
    st.ticks = st.ticks + 1
    print("TICK", st.ticks, helper.fib(st.ticks + 4))
    if st.ticks >= 3 then
        flua.set_exit(7)
    end
    return 0
end
function fini()
    local st = get_global_obj("rt_cli_st")
    print("FINI", st.ticks)
    return 0
end
