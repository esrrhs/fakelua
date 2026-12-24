
        package "main"
        
        function on_ready_throw(kind, id)
            error("ready queue head failed")
        end
        function on_ready_ok(kind, id)
            local o = get_global_obj("ready_timer_result")
            if o then o:add_int("count", 1) end
        end
        function test_delete_ready_timer()
            local obj = new_global_obj("ready_timer_result", "ready_timer_result")
            timer.register_obj_methods(obj)
            obj:set_int("count", 0)
            local first = timer.set(0, "on_ready_throw")
            local second = timer.set(0, "on_ready_ok")
            local third = timer.set(0, "on_ready_ok")
            local ok_tick = pcall(function() runtime.tick() end)
            local deleted_second = timer.del(second)
            local deleted_first = timer.del(first)
            for i = 1, 5 do runtime.tick() end
            local fired_count = obj:get_int("count")
            del_global_obj("ready_timer_result")
            if fired_count ~= 1 then return -1 end
            if not deleted_second then return -2 end
            return 1
        end
    