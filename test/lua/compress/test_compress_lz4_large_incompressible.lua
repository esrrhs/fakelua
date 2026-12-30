package "CompressTest"

local function make_pseudo_random_bytes(size)
    local parts = {}
    local seed = 123456789
    local chunk = {}
    local cidx = 0
    local pidx = 0
    for i = 1, size do
        seed = (seed * 1103515245 + 12345) % 2147483648
        cidx = cidx + 1
        chunk[cidx] = string.char(math.floor(seed / 65536) % 256)
        if cidx == 1024 then
            pidx = pidx + 1
            parts[pidx] = table.concat(chunk)
            chunk = {}
            cidx = 0
        end
    end
    if cidx > 0 then
        pidx = pidx + 1
        parts[pidx] = table.concat(chunk)
    end
    return table.concat(parts)
end

function test_lz4_incompressible_64kb_and_256kb()
    local data64 = make_pseudo_random_bytes(65536)
    if #data64 ~= 65536 then return -1 end
    local comp64 = compress.lz4_compress(data64)
    if not comp64 or #comp64 == 0 then return -2 end
    local decomp64 = compress.lz4_decompress(comp64)
    if decomp64 ~= data64 then return -3 end

    local data256 = make_pseudo_random_bytes(262144)
    if #data256 ~= 262144 then return -4 end
    local comp256 = compress.lz4_compress(data256)
    if not comp256 or #comp256 == 0 then return -5 end
    local decomp256 = compress.lz4_decompress(comp256)
    if decomp256 ~= data256 then return -6 end

    return 1
end
