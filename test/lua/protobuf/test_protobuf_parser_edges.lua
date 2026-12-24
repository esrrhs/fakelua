
        package "main"
        function test_protobuf_parser_edges()
            local deep = "syntax = \"proto3\";"
            for i = 1, 70 do deep = deep .. "message M" .. i .. " { " end
            for i = 1, 70 do deep = deep .. "}" end
            local r = protobuf.load(deep)
            print("PB deep", r)
            local abs = "syntax = \"proto3\"; package pk; message A { .pk.B b = 1; B2 b2 = 2; } message B { int32 x = 1; } message B2 { int32 y = 1; }"
            print("PB abs", protobuf.load(abs))
            local fwd = "syntax = \"proto3\"; package qq; message Outer { Later l = 1; map<string, LaterEnum> m = 2; } message Later { int32 z = 1; } enum LaterEnum { E0 = 0; }"
            print("PB fwd", protobuf.load(fwd))
            local dotbad = "syntax = \"proto3\"; message C { . b = 1; }"
            print("PB dotbad", protobuf.load(dotbad))
            return 1
        end
    