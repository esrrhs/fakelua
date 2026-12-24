
package "TimerArity"
function no_params()
    local st = get_global_obj("timer_arity_st")
    st.none = st.none + 1
end
function one_param(id)
    local st = get_global_obj("timer_arity_st")
    st.one = st.one + 1
end
function four_params(id, a, b, c)
    local st = get_global_obj("timer_arity_st")
    if b == nil and c == nil then st.four = st.four + 1 end
end
function run_arity()
    local st = new_global_obj("timer_arity_st", "state")
    st.none = 0
    st.one = 0
    st.four = 0
    timer.set(1, "TimerArity.no_params")
    timer.set(1, "TimerArity.one_param")
    timer.set(1, "TimerArity.four_params")
    for i = 1, 500 do
        runtime.tick()
        if st.none > 0 and st.one > 0 and st.four > 0 then break end
        os.sleep(1)
    end
    print("TIMER ARITY", st.none, st.one, st.four)
    return st.none + st.one + st.four
end
