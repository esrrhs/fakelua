
package "TimerVararg"
function all_varargs(...)
    local st = get_global_obj("timer_vararg_st")
    st.a = select("#", ...)
    st.done = st.done + 1
end
function fixed_then_varargs(id, ...)
    local st = get_global_obj("timer_vararg_st")
    st.b = select("#", ...)
    st.done = st.done + 1
end
function run_vararg()
    local st = new_global_obj("timer_vararg_st", "state")
    st.done = 0
    st.a = -1
    st.b = -1
    timer.set(1, "TimerVararg.all_varargs")
    timer.set(1, "TimerVararg.fixed_then_varargs")
    for i = 1, 500 do
        runtime.tick()
        if st.done >= 2 then break end
        os.sleep(1)
    end
    print("TIMER VARARG", st.done, st.a, st.b)
    if st.done ~= 2 then return -1 end
    if st.a ~= 2 or st.b ~= 1 then return -2 end
    return 1
end
