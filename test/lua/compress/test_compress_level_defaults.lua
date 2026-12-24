
        package "main"
        function test_compress_level_defaults()

            local data = "compress level default payload"
            if compress.zstd_decompress(compress.zstd_compress(data, "fast")) ~= data then return -1 end
            if compress.gzip_decompress(compress.gzip_compress(data, true)) ~= data then return -2 end
            if compress.zlib_decompress(compress.zlib_compress(data, {})) ~= data then return -3 end
            if compress.lz4_decompress(compress.lz4_compress(data)) ~= data then return -4 end
            if compress.zstd_decompress(compress.zstd_compress(data, 1e300)) ~= data then return -5 end

            return 1
        end
    