# 性能基准测试结果

本文件记录 2026-11-30 在本机以 Release（`-O3 -DNDEBUG`）运行 `build/bin/bench_mark` 的 CPU 时间。旧文档里的「解释器没有尾调用优化」和「`string.gsub` 走 ECMAScript Boost.Regex」已经过时，下面的数字取代它们。

## 运行环境

- 日期：2026-11-30
- 机器：AMD EPYC 7551 32-Core Processor，16 vCPU，2.0 GHz
- 构建：GCC 16.2.0，Release `-O3 -DNDEBUG`
- Lua：5.4.7
- 命令：`./build/bin/bench_mark --benchmark_min_time=0.2s --benchmark_repetitions=1`

每个场景取基准注册的最大参数。`INTERP/Lua` 是解释器耗时除以 Lua 耗时，大于 1 表示解释器更慢。`GCC/Lua` 和 `TCC/Lua` 是 Lua 耗时除以对应后端，大于 1 表示 FakeLua 更快。被编译器折叠掉的 C++ 空循环不拿来和 GCC 比。

## 这次测量说明什么

1. **命名调用和闭包已经接近 Lua。** EmptyCall 的解释器耗时是 Lua 的 1.67 倍，Closure 是 1.03 倍，Recursion 是 1.96 倍。旧文档里的 6–8 倍不再成立。调用点会缓存解释器原型，热路径不再每次查哈希表；创建少量 upvalue 的闭包也不再为 upvalue 指针数组做堆分配。
2. **精确自尾调用会复用当前帧。** 套件里的 TailRecursion 基准已经删除，所以这里没有单独一行。非尾递归仍然更贵：Fibonacci n=32 的解释器耗时是 Lua 的 3.09 倍。变参调用是 4.21 倍，因为还要装箱成 `Multi`。
3. **模式匹配是 Lua 5.4 pattern，不是 ECMAScript。** `StringGsub` 解释器耗时是 Lua 的 1.33 倍，GCC 也没有超过 Lua（0.78 倍）。`StringFindPattern` 仍慢，解释器 3.29 倍、GCC 只有 Lua 的 0.35 倍速度。下一步字符串热点应放在 pattern 引擎，而不是再挤 GCC 的 Fibonacci。
4. **GCC 数值热点仍然领先，但倍数以这次为准。** Fibonacci 53.48 倍，FloatPoly 24.40 倍且与手写 C++ 持平。Sum 是 16.73 倍，不再沿用旧文档的 30 倍。
5. **没有 GC 的分配场景解释器可以快过 Lua。** TableChurn、StringChurn、MixedAlloc 的解释器耗时都低于 Lua。

### 算法

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Fibonacci | 32 | 290.1 ms | 896.3 ms | 3.09x | 5.4 ms | 53.48x | 222.4 ms | 1.30x |
| Sum | 5000000 | 33.8 ms | 76.6 ms | 2.27x | 2.0 ms | 16.73x | 16.2 ms | 2.08x |
| Popcount | 100000 | 17.5 ms | 58.6 ms | 3.35x | 1.0 ms | 16.91x | 3.2 ms | 5.55x |
| FloatPoly | 1000000 | 91.2 ms | 131.1 ms | 1.44x | 3.7 ms | 24.40x | 13.8 ms | 6.59x |
| BubbleSort | 200 | 1.5 ms | 4.2 ms | 2.73x | 159.7 μs | 9.60x | 1.5 ms | 1.04x |
| Sieve | 5000 | 334.1 μs | 828.2 μs | 2.48x | 62.9 μs | 5.31x | 467.2 μs | 0.72x |
| InsertionSort | 200 | 712.5 μs | 2.9 ms | 4.12x | 91.5 μs | 7.79x | 1.1 ms | 0.66x |
| BinarySearch | 1000 | 621.6 μs | 1.8 ms | 2.96x | 273.5 μs | 2.27x | 874.3 μs | 0.71x |
| Vector3 | 1000000 | 213.3 ms | 603.5 ms | 2.83x | 12.1 ms | 17.66x | 147.1 ms | 1.45x |
| MatMul | — | 4.4 μs | 7.5 μs | 1.71x | 1.5 μs | 2.92x | 4.0 μs | 1.10x |
| GCD | 832040/514229 | 551 ns | 1.8 μs | 3.23x | 354 ns | 1.56x | 806 ns | 0.68x |
| PowMod | 2/1000/1000000007 | 681 ns | 1.5 μs | 2.23x | 312 ns | 2.18x | 824 ns | 0.83x |
| FastPow | 2/1000/1000000007 | 753 ns | 1.5 μs | 2.05x | 322 ns | 2.34x | 541 ns | 1.39x |

### 函数调用

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| EmptyCall | 100000 | 4.7 ms | 7.8 ms | 1.67x | 384.8 μs | 12.20x | 6.4 ms | 0.74x |
| Recursion | 25 | 15.7 ms | 30.9 ms | 1.96x | 176.4 μs | 89.22x | 8.4 ms | 1.88x |
| Closure | 1000 | 250.5 μs | 257.2 μs | 1.03x | 12.7 μs | 19.76x | 215.0 μs | 1.16x |
| MultiReturn | 10000 | 721.8 μs | 1.1 ms | 1.51x | 31.4 μs | 23.01x | 388.1 μs | 1.86x |
| Variadic | 1 | 661 ns | 2.8 μs | 4.21x | 267 ns | 2.48x | 771 ns | 0.86x |

### 字符串

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| StringLen | 10000 | 2.4 μs | 1.0 μs | 0.44x | 964 ns | 2.45x | 1.0 μs | 2.31x |
| StringSub | 10000 | 3.7 μs | 2.0 μs | 0.53x | 1.9 μs | 1.95x | 1.9 μs | 1.96x |
| StringLower | 10000 | 15.9 μs | 2.9 μs | 0.18x | 2.2 μs | 7.08x | 50.5 μs | 0.31x |
| StringUpper | 10000 | 15.8 μs | 2.7 μs | 0.17x | 2.2 μs | 7.20x | 50.9 μs | 0.31x |
| StringFind | 10000 | 2.6 μs | 2.3 μs | 0.90x | 3.2 μs | 0.81x | 19.7 μs | 0.13x |
| StringGsub | 1000 | 43.6 μs | 57.8 μs | 1.33x | 55.7 μs | 0.78x | 55.8 μs | 0.78x |
| StringFindPattern | 1000 | 872.6 μs | 2.9 ms | 3.29x | 2.5 ms | 0.35x | 2.4 ms | 0.36x |
| StringGmatch | 1000 | 1.2 ms | 2.4 ms | 1.96x | 1.6 ms | 0.77x | 1.8 ms | 0.67x |
| StringFormat | 500 | 186.0 μs | 259.3 μs | 1.39x | 6.6 μs | 27.98x | 44.0 μs | 4.23x |
| StringRep | 1000 | 5.3 μs | 4.7 μs | 0.88x | 4.5 μs | 1.18x | 5.4 μs | 0.98x |
| StringReverse | 10000 | 12.8 μs | 11.2 μs | 0.87x | 8.2 μs | 1.56x | 44.2 μs | 0.29x |
| StringByte | 1000 | 751 ns | 1.0 μs | 1.36x | 455 ns | 1.65x | 540 ns | 1.39x |
| StringChar | 500 | 81.6 μs | 157.7 μs | 1.93x | 12.0 μs | 6.79x | 80.4 μs | 1.02x |
| ToNumber | 1 | 213 ns | 570 ns | 2.68x | 234 ns | 0.91x | 537 ns | 0.40x |
| ToString | 500 | 515 ns | 577 ns | 1.12x | 207 ns | 2.48x | 311 ns | 1.66x |

### 表

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| TableCreate | 5000 | 132.2 μs | 263.1 μs | 1.99x | 51.7 μs | 2.56x | 266.1 μs | 0.50x |
| TableInsert | 5000 | 540.7 μs | 1.7 ms | 3.20x | 64.6 μs | 8.37x | 382.7 μs | 1.41x |
| TableRemove | 5000 | 902.4 μs | 2.0 ms | 2.27x | 62.1 μs | 14.53x | 628.7 μs | 1.44x |
| TableConcat | 1000 | 393.5 μs | 324.5 μs | 0.82x | 29.6 μs | 13.28x | 135.2 μs | 2.91x |
| TableSort | 1000 | 368.5 μs | 152.7 μs | 0.41x | 100.2 μs | 3.68x | 158.2 μs | 2.33x |
| TableMove | 5000 | 231.5 μs | 336.7 μs | 1.45x | 98.5 μs | 2.35x | 533.8 μs | 0.43x |
| TablePack | 1 | 1.4 μs | 952 ns | 0.67x | 420 ns | 3.37x | 1.2 μs | 1.21x |
| HashInsert | 1000 | 570.9 μs | 402.9 μs | 0.71x | 82.5 μs | 6.92x | 316.6 μs | 1.80x |
| HashLookup | 1000 | 442.5 μs | 419.3 μs | 0.95x | 38.5 μs | 11.50x | 183.9 μs | 2.41x |
| NestedTable | 10000 | 2.5 ms | 10.0 ms | 3.95x | 798.1 μs | 3.17x | 5.6 ms | 0.45x |

### 数学

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| MathTrig | 100000 | 28.8 ms | 65.7 ms | 2.28x | 9.1 ms | 3.15x | 18.6 ms | 1.55x |
| MathSqrt | 100000 | 7.5 ms | 20.7 ms | 2.78x | 322.6 μs | 23.13x | 4.8 ms | 1.54x |
| MathExpLog | 100000 | 25.7 ms | 69.6 ms | 2.71x | 5.4 ms | 4.75x | 12.9 ms | 2.00x |
| MathMinMax | 100000 | 34.6 ms | 103.4 ms | 2.99x | 4.6 ms | 7.50x | 17.5 ms | 1.97x |

### 分配

| 场景 | 参数 | Lua 5.4 | INTERP | INTERP/Lua | GCC | GCC/Lua | TCC | TCC/Lua |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| TableChurn | 1000 | 587.6 μs | 324.2 μs | 0.55x | 39.5 μs | 14.88x | 314.6 μs | 1.87x |
| StringChurn | 1000 | 1.1 ms | 775.7 μs | 0.69x | 52.9 μs | 21.28x | 319.3 μs | 3.53x |
| MixedAlloc | 1000 | 1.1 ms | 766.8 μs | 0.68x | 68.6 μs | 16.33x | 398.8 μs | 2.81x |

