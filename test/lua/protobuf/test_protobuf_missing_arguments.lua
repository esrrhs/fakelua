
        package "main"
        function test_protobuf_missing_arguments()
            if pcall(function() return protobuf.load() end) then return -1 end
            if pcall(function() return protobuf.encode("Some.Msg") end) then return -2 end
            if pcall(function() return protobuf.decode("Some.Msg") end) then return -3 end
            if pcall(function() return protobuf.fields() end) then return -4 end
            if protobuf.load("syntax = \"proto3\"; message PbMissingArgs { int32 id = 1; }") ~= "ok" then return -5 end
            local bin = protobuf.encode("PbMissingArgs", {id = 7})
            if protobuf.decode("PbMissingArgs", bin).id ~= 7 then return -6 end
            return 1
        end
    