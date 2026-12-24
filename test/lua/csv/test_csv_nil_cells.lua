
        package "main"
        function test_csv_nil_cells()

            local rows = {{"a", nil, "c"}, {nil}}
            local ok, out = pcall(function() return csv.encode(rows) end)
            print("CSV", ok, out)

            return 1
        end
    