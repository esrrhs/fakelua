# FakeLua
[<img src="https://img.shields.io/github/license/esrrhs/fakelua">](https://github.com/esrrhs/fakelua)
[<img src="https://img.shields.io/github/languages/top/esrrhs/fakelua">](https://github.com/esrrhs/fakelua)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build.yml?branch=master&label=Linux">](https://github.com/esrrhs/fakelua/actions/workflows/build.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_macos.yml?branch=master&label=macOS">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_macos.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_windows.yml?branch=master&label=Windows">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_windows.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/build_with_wasm.yml?branch=master&label=WASM">](https://github.com/esrrhs/fakelua/actions/workflows/build_with_wasm.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/selfhost.yml?branch=master&label=Selfhost">](https://github.com/esrrhs/fakelua/actions/workflows/selfhost.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/cppcheck.yml?branch=master&label=CppCheck">](https://github.com/esrrhs/fakelua/actions/workflows/cppcheck.yml)
[<img src="https://img.shields.io/github/actions/workflow/status/esrrhs/fakelua/fuzz.yml?branch=master&label=Fuzz">](https://github.com/esrrhs/fakelua/actions/workflows/fuzz.yml)
[<img src="https://img.shields.io/badge/Playground-Try%20in%20Browser-brightgreen">](https://esrrhs.github.io/fakelua/)
[<img src="https://img.shields.io/badge/self--hosted-Lua%20compiler-blue">](selfhost/README.zh.md)
[![codecov](https://codecov.io/gh/esrrhs/fakelua/graph/badge.svg?token=9ZCUH1Q632)](https://codecov.io/gh/esrrhs/fakelua)

中文 | [English](README.md)

> **在线 Playground**：直接在浏览器体验 FakeLua：**[esrrhs.github.io/fakelua](https://esrrhs.github.io/fakelua/)** —— 支持选择示例代码、查看生成的字节码与 C 代码，并可切换解释器或浏览器内 `clang.wasm` JIT 运行。

FakeLua 是面向高性能宿主的可嵌入 Lua 子集运行时与自举编译器。脚本可编译为字节码由内置解释器执行（`JIT_INTERP`），也可生成 C 代码，由 TCC 或 GCC JIT 编译为原生机器码（`JIT_TCC` / `JIT_GCC`）；在浏览器中，同样的生成 C 由页面内的 `clang.wasm` 工具链编译为 WebAssembly（`JIT_WASM`）。FakeLua 内置纯 Lua 自举编译前端（`selfhost/src/`），可产出独立单文件可执行程序；提供丰富的 C++ native 标准库（网络/HTTP/数据库/加密等），可选模块以外部动态插件形式加载；采用 Arena 内存池 + 帧重置，无 GC 停顿。

## 设计初衷与内存设计哲学

FakeLua 的设计初衷是为了在**高性能游戏服务器**或类似的实时系统中，解决传统脚本语言（如标准 Lua/LuaJIT）由于**垃圾回收（GC）机制带来的吞吐量抖动和内存膨胀问题**。

### 1. 脚本定位：高内聚的"业务粘合剂"
在典型的实时高性能服务器架构中：
*   **状态与数据驻留 C++**：核心的数据结构（如玩家状态、世界地图、怪物属性、物理引擎）全部保存在高效、紧凑、类型安全的 C++ 宿主侧。
*   **无状态/浅状态的 Lua 逻辑层**：Lua 只用作纯逻辑处理和业务粘合，负责读取 C++ 数据并调用 C++ 函数进行逻辑运算。脚本内不应该长期留存大规模的数据对象。

### 2. 内存设计：极速的 Arena 内存池 + 帧重置
为了配合上述定位，FakeLua **没有引入复杂的动态垃圾回收器**（如三色标记、分代 GC），而是采用了极其高效的 **Arena 内存池（Bump Allocator）**：
*   **指针碰撞分配 ($O(1)$)**：脚本中创建临时变量（Table, String, Multi 等）时，只需在预分配的连续内存块中移动偏移指针，分配效率接近原生堆栈，没有 `malloc` 的碎片和多余开销。
*   **单点瞬间清理 ($O(1)$)**：在每帧逻辑执行结束，或者单次请求处理完毕后，直接调用 `State::Reset()`。它会逆序调用已创建对象的析构函数，但无需单独释放每块内存，而是将内存池的偏移指针直接重置为 0。没有复杂的对象图遍历，没有系统级的 `free` 耗时与内存碎片整理，清理操作瞬时完成。

这种设计使得 FakeLua 在保持 JIT 原生执行速度的同时，能够彻底消除垃圾回收停顿（GC Pause）对帧率的影响，让内存开销保持在一条完全可预测的、极低的水平线上。

### 3. 工程化与语言设计哲学：严谨取舍，拒绝无脑照搬
FakeLua 并非无脑照搬标准 Lua 的所有动态弱约束特性，而是在**执行性能**、**大规模工程协同**和**代码易维护性**上做出了有意识的取舍：

*   **定参函数实参个数严格匹配（Strict Arity Enforcement）**：
    标准 Lua 在调用定参函数时，少传参数会自动补 `nil`，多传参数会被默默丢弃。在大规模多人协作项目中，这种过度宽松的特性极易掩盖接口签名变更、遗漏必要传参或参数错位等隐蔽 bug。FakeLua 刻意严格收紧该语义：
    - 直接调用在**编译期**严格校验参数个数，不一致直接报编译错误；
    - 动态/按名分发在**运行期**严格拦截，实参个数不匹配直接抛出异常；
    - 需要变长实参时必须显式声明可变参数（`...`）。严格匹配不仅让接口契约清晰透明、杜绝隐蔽缺陷，也让 JIT 能够生成最纯粹高效的原生 C 调用，省去运行时动态补 nil 和截断的冗余指令。
*   **杜绝隐式全局变量**：变量必须显式使用 `local` 声明，未声明直接赋值会在编译期拦截，彻底消除拼写错误带来的全局污染。
*   **杜绝隐式类型转换**：算术运算不做字符串到数字的隐式转换（如 `"10" + 1` 明确报错），确保计算意图可预测，支撑编译器激进的原生数值特化。
*   **原生函数静态分发**：C++ 原生函数作为高效宿主接口，在编译期按名静态分发而非作为第一类值闭包，大幅提升热点调用性能。

## 核心特性

- **五种执行后端**：`JIT_TCC`、`JIT_GCC`、`JIT_INTERP`、浏览器 `JIT_WASM` 与进程内 `JIT_LLVM`（默认开启；可用 `-DFAKELUA_ENABLE_LLVM=OFF` 关闭），可按每次 `Call` 选择（见[执行后端](#执行后端与运行发布形态)）。
- **多种运行与发布形态**：可嵌入的 C++ 库、命令行宿主 `flua`、独立 AOT 可执行文件、自举单文件编译器，以及浏览器运行器 `fakelua_web.html` / `fakelua_web.js` / `fakelua_web.wasm`。
- **类型驱动特化**：数值参数特化与 Table 结构体特化，在热路径上生成原生 C 代码（见[编译流程、类型特化与编译缓存](#编译流程类型特化与编译缓存)）。
- **GCC JIT 文件系统缓存**：GCC 编译出的动态库缓存在磁盘上，跨多次编译复用。
- **无 GC 停顿**：Arena（指针碰撞）内存池 + 帧重置，内存开销低且可预测。
- **严格、可分析的方言**：函数实参个数严格匹配、杜绝隐式全局变量、杜绝字符串到数字的隐式转换。
- **丰富的原生标准库**：30+ 个 C++ 模块；依赖第三方库的可选模块默认以外部动态插件形式提供。
- **自举编译器**：纯 Lua 编译前端与 `flua` 宿主，打包为内嵌 SDK 的单可执行文件。

## 执行后端与运行/发布形态

### 执行后端

同一套 `Call` API 可切换任意已注册后端（`include/fakelua.h` 中的 `enum JITType`）：

| 后端 | 取值 | 执行方式 | 适用场景 |
|---|---|---|---|
| `JIT_TCC` | 0 | 内嵌 TinyCC，在内存中编译生成的 C（CMake 自动拉取） | 开发、调试、测试：编译极快 |
| `JIT_GCC` | 1 | 调用系统 GCC（`-O3`；macOS 默认 clang）生成动态库并加载执行 | 生产环境：高质量原生代码 |
| `JIT_INTERP` | 2 | 编译为 FakeLua 字节码，由内置解释器执行（`src/interp/`） | 无需宿主 C 编译器：移植、工具链、浏览器 |
| `JIT_WASM` | 3 | 仅浏览器：生成的 C 由页面侧 `clang.wasm` 工具链编译为 guest WebAssembly 镜像并接入运行时 | 在浏览器中以 JIT 编译后的代码运行脚本 |
| `JIT_LLVM` | 4 | 默认开启（可用 `-DFAKELUA_ENABLE_LLVM=OFF` 关闭）：通过进程内 Clang + LLVM ORC `LLJIT` 直接编译生成的 C，无外部进程、无临时文件、无 `dlopen` | 进程内高优化原生 JIT |

```cpp
int ret = 0;
Call(s, JIT_GCC, "add", ret, 10, 20);    // 生产：GCC (-O3)
Call(s, JIT_TCC, "add", ret, 10, 20);    // 开发/测试：TCC（极速编译）
Call(s, JIT_INTERP, "add", ret, 10, 20); // 字节码虚拟机（无需宿主 C 编译器）
```

`JIT_WASM` 只存在于浏览器构建中：宿主进程内没有产出它的编译器，宿主代码只遍历宿主后端。

### 运行与发布形态

| 形态 | 产物 | 后端 | 说明 |
|---|---|---|---|
| 可嵌入库 | `libfakelua`（默认动态库，`-DFAKELUA_BUILD_SHARED=OFF` 为静态库） | TCC / GCC / INTERP | 链接进 C++ 宿主，见 [C++ API 详细文档](#c-api-详细文档) |
| 命令行宿主 | `flua` | TCC / GCC / INTERP | 以 `init` / `update` / `fini` 生命周期运行脚本 |
| AOT 可执行文件 | `flua --aot_out=<exe>` 的输出 | 原生（GCC / TCC 工具链） | 将单个或多个脚本、或一个目录编译为独立可执行文件（需要静态构建） |
| 自举编译器 | 内嵌 SDK（`FLSDK001`）的 `compiler_v1` / `compiler_v2` 单可执行文件 | TCC / GCC / INTERP，以及 AOT | 见[自举编译器](#自举编译器self-hosting) |
| 浏览器运行器 | `fakelua_web.html` + `fakelua_web.js` + `fakelua_web.wasm` | WASM（页面内 `clang.wasm` JIT）；INTERP 经导出函数 `flweb_eval` | 见 [Web / WebAssembly 构建](#web--webassembly-构建) |

### WebAssembly 浏览器运行器

浏览器运行器由 Emscripten 构建。它在 wasm 模块内把 Lua 片段编译成 C；页面随后在 Web Worker 中懒加载固定版本的 `@live-codes/clang-wasm` 工具链（clang + wasm-ld，约 28MB gz 资产，默认来自 `https://cdn.jsdelivr.net/`）。clang/wasm-ld 把生成的 C 编译成 guest wasm 镜像，该镜像与引擎共享同一块 memory 与 indirect table 完成实例化，作为 `JIT_WASM` 接入后执行，`print` 输出在页面上捕获。字节码解释器（`JIT_INTERP`）同样包含在 wasm 模块中，可通过导出函数 `flweb_eval` 调用，Node 测试套件即使用该入口。

- 原生 TCC/GCC 后端不为 Emscripten 编译。
- WebAssembly 不支持外部原生模块插件。浏览器构建只启用无宿主依赖的模块：JSON、CSV、INI、TOML、YAML 和 XML。
- 自托管工具链时可用 `?clangBase=/clang/` 与 `?clangScript=/clang/toolchain.js` 覆盖工具链地址。覆盖地址只接受同源 http(s) 路径或 `https://cdn.jsdelivr.net/`，其它来源会被拒绝。
- 「重置状态」会销毁 Lua state，并回收此前运行占用的 guest JIT 资源。
- 在线 Playground [https://esrrhs.github.io/fakelua/](https://esrrhs.github.io/fakelua/) 部署的就是这个浏览器运行器：可选择内置示例或输入 Lua 代码，查看解释器字节码反汇编与生成的 C 代码，并用字节码解释器或页面内 `clang.wasm` JIT 运行代码。

## 编译流程、类型特化与编译缓存

### 编译流程

```
Lua 源码
   ↓
[词法分析] → tokens (flexer)
   ↓
[语法分析] → AST (bison + syntax_tree)
   ↓
[文件级语句校验] → 拒绝非声明语句 (semantic_analysis)
   ↓
[预处理] → normalized AST (preprocessor)
   ↓
[语义分析] → analysis result (semantic_analysis)
   ↓
[类型推导] → type hints (type_inferencer)
   ↓
        ┌─────────────────────────────┬──────────────────────────────┐
        ↓                             ↓                              ↓
[C 代码生成]                      [字节码生成]                    （共享 AST）
   (c_gen)                         (interp/codegen)
        ↓                             ↓
[JIT TCC / GCC / WASM]            [解释器虚拟机]
  原生机器码 / guest wasm            (interp/interpreter)
        └───────────── Call(s, JIT_*, …) ─────────────┘
```

#### 数值参数特化（Numeric Specialization）

编译器对函数的数学参数自动做类型推断与特化：

1. [TypeInferencer](src/compile/type_inferencer.h) 对每个顶层函数运行迭代不动点推断（leave-one-out），识别出真正参与算术运算的参数（math params）。
2. [CGen](src/compile/c_gen.h) 为每个含数学参数的函数生成 $2^k$ 个特化版本（`int64_t` / `double` 组合），以及一个运行时入口分发器，根据实际参数类型路由到对应特化体。
3. 特化体内的算术运算直接用原生 C 类型（`int64_t`/`double`）计算，比较表达式也生成原生 C `bool` 而非走 CVar 装箱路径，彻底消除热路径上的类型判断开销。

```lua
-- 示例 Lua 函数：递归计算 Fibonacci
function fib(n)
    if n <= 1 then return n end
    return fib(n - 1) + fib(n - 2)
end
```

编译器自动生成的特化 C 代码：

```c
// 1. 数值参数特化体：形参/返回值直接提升为原生 int64_t，无需 CVar 装箱与运行时类型判断
static int64_t fib_spec_0(int64_t n) {
    if (n <= 1) {
        return n;
    }
    return fib_spec_0(n - 1) + fib_spec_0(n - 2);
}

// 2. 通用入口分发器：快速判断传入类型，零开销路由到原生 C 特化函数
static CVar fib_dispatcher(CVar n_var) {
    if (LIKELY(n_var.type_ == VAR_INT)) {
        return (CVar){.type_ = VAR_INT, .data_.i = fib_spec_0(n_var.data_.i)};
    }
    // ... 动态路由至 double 特化体或通用 CVar 分支
}
```

以递归 Fibonacci（n=32）为例，2026-11-30 这次测量里 GCC 后端比 Lua 5.4 快 **53.5x**，TCC 后端快 **1.3x**（详见 [benchmark/README.zh.md](benchmark/README.zh.md) / [English](benchmark/README.md)）。

#### Table 结构体特化（Table Specialization）

如果 Table 构造函数在编译期可以静态推断出其所有 Key（如字符串字面量、显式/隐式整型索引、布尔型、浮点型），编译器会将其特化为 C 语言结构体：

1. **结构体布局生成**：编译器在编译期动态为该 Table 生成对应的 C 结构体布局，各个特化 Key 映射为结构体中固定偏移的成员变量。
2. **初始化与去重**：构造函数初始化时，会采用单次遍历在 JIT 特化结构体内进行填充（遵循 Lua 左到右的语法顺序），并进行静态 Key 重复性的检查。
3. **极速指针偏移读写**：对于特化的 Key 读取和写入操作，直接使用指针偏移宏（`FL_SPEC`/`FL_SET_SPEC`）进行极速读写，彻底避免了哈希查找与键值对比。
4. **动态降级**：如果读写时使用的 Key 是动态变量，则自动回退到常规运行时动态分发逻辑，通过注册在 Table 上的 `spec_get` / `spec_set` 专有函数指针进行回调查找。

```lua
-- 示例 Lua 代码：定义与读写 Table 字段
local point = { x = 10, y = 20 }
point.x = point.x + 5
```

编译器自动生成的特化 C 结构体与指针偏移访问代码：

```c
// 1. 编译期推断 Key 布局，自动生成 C 结构体定义
typedef struct Table_Spec_1 {
    CVar x;
    CVar y;
} Table_Spec_1;

// 2. 初始化 Table 时绑定专有 struct 布局与 spec 读写句柄
SET_TABLE_SPEC(point, Table_Spec_1, spec_get_fn, spec_set_fn, 2);
FL_SET_SPEC(Table_Spec_1, point, x, 0, (CVar){.type_ = VAR_INT, .data_.i = 10});
FL_SET_SPEC(Table_Spec_1, point, y, 1, (CVar){.type_ = VAR_INT, .data_.i = 20});

// 3. 字段读写转换为极速指针成员偏移（彻底免除哈希表查找开销）
FL_SPEC(Table_Spec_1, point, x) = NativeAdd(FL_SPEC(Table_Spec_1, point, x), (CVar){.type_ = VAR_INT, .data_.i = 5});
```

### GCC JIT 文件系统缓存

GCC JIT 默认缓存编译后的动态库。`StateConfig::gcc_config.enable_cache` 可关闭；
`cache_directory` 为空时使用原有临时目录下的 `cache` 子目录：POSIX 为
`<系统临时目录>/fakelua/cache/uid-<uid>`（Linux 通常如 `/tmp/fakelua/cache/uid-1000`），
Windows 为 `<系统临时目录>/fakelua/cache`。与临时 JIT 文件复用同一目录选择逻辑，
遵循平台临时目录环境设置；macOS/Windows 可能使用用户级临时目录而非 `/tmp`。
显式设置 `cache_directory` 仍可覆盖默认值。POSIX 下目录必须属于当前用户且权限为 0700，
不可信的可写/其他用户所有的父目录会被拒绝。缓存不可用时自动回退正常编译。

缓存键覆盖完整生成 C（含 Lua 调试路径）、优化模式、编译器、相关编译环境和源码/构建 ABI
指纹；命中时校验系统头文件、编译后端、汇编器、链接器及编译支持库内容。
自定义 GCC 头文件/库配置、编译搜索路径环境覆盖、包装脚本及覆盖率构建不使用缓存；TCC 仍在内存编译，INTERP 不变。
有隐藏输入的编译器包装脚本需要关闭缓存，或在输入变化时换用新缓存目录。
不要在编译期间同时修改工具链。

`cache_max_entries` 默认限制每个目录 **256 个完整缓存条目**；`0` 表示不限数量，
完全禁用仍用 `enable_cache=false`。查询和发布时按生成/发布顺序淘汰最老条目（FIFO，
不是 LRU，命中不刷新顺序）。目录级线程/进程锁协调读取、发布和淘汰，实际 C 编译不持有
目录锁。共享目录的客户端应使用相同上限，每次操作按当前客户端配置执行；删除失败时尽力回收，
可能暂时超限，下次操作再尝试。这是条目数限制，不是字节上限，半成品、暂存目录和无关文件不计入。

分条带的键级线程/进程锁及原子发布保证正常并发不会读取半成品，损坏或过期条目自动重建。每次加载均使用独立动态库副本，
一次性绑定 State、堆槽和驻留字符串 ID 到生成 C 的静态变量，避免不同 State 的可变静态
数据互串，保持跨模块字符串身份及生命周期；执行热路径不查询文件缓存。
命中跳过 C 的实际编译/链接，但仍进行 Lua 前端处理及轻量的编译器版本校验。

缓存中是可执行代码，请使用私有本地目录（支持文件锁及原子重命名）。系统是否清理临时目录
取决于操作系统/管理员策略，并不保证清理。条目或缓存子树被删除会变成未命中/重新编译，
不会影响已加载模块（实际加载的是缓存目录外的独立副本）。POSIX 活动锁文件若被外部清理器
删除，不能单靠文件锁保证互斥；实现会尽量识别脱离路径的锁，并通过每个写入者独立暂存、原子
发布和产物校验回退，避免执行半成品。外部清理期间可能重复编译或暂时超限。
锁元数据最多为 256 个键条带锁及 1 个目录锁，淘汰永不删除锁文件。
手动清理最好先停止缓存使用者。进程中断可能遗留 `.tmp.*` 独立暂存目录，不计入上限，
可在缓存闲置时一起清理；旧格式 `.tmp` 由该键下一次发布回收。
可复现的 Release 测量见[基准代码](tools/benchmark_jit_cache.cpp)。

缓存的并发保护不改变 State 本身的线程安全约束。

## 语言特性

### 已支持

- **闭包与 Upvalue 捕获**：静态 AST 分析自动推导作用域与跨函数捕获关系，被捕获变量自动提升为堆分配 `CVar *`，同作用域多闭包共享同一堆指针。
- **多返回值与可变参数**：函数可 `return a, b`，C++ 侧通过 `std::tie(a, b, c)` 接收。vararg 函数 `...` 完整支持。
- **匿名函数与高阶函数**：`function(args) body end` 作为值传递，支持任意 Callee 调用如 `tbl[key]()`。
- **冒号方法调用**：`obj:method(args)` 语法糖，自动将调用者作为 `self` 参数传递。
- **泛型 `for in` 迭代器**：支持无状态迭代器和闭包生成器，`pairs`/`ipairs` 保留原生 C 结构体极速循环。
- **循环变量独立捕获**：每次迭代自动重新 boxing 循环变量，确保闭包绑定独立副本。
- **Package 包管理**：`package "Name"` 命名空间隔离，零 `require` 跨模块互调。
- **全局变量复杂初始化**：文件级变量支持任意复杂表达式初始化器，在生成的 `__fakelua_init()` 中执行。
- **NativeObject 与 C++ 互操作**：支持组粒度 Arena 批量释放、C++ 成员方法 `RegisterMethod` 绑定、冒号语法调用。
- **Lua 5.4 模式匹配**：`string.find`/`match`/`gmatch`/`gsub` 使用自包含的 Lua 模式引擎（`%d`/`%w` 字符类、自定义集合、惰性 `-`、捕获、前沿 `%f[set]`、平衡 `%bxy`），与标准 Lua 完全兼容。
- **字符串算法**：`string.trim`/`trim_left`/`trim_right`/`split`/`join`/`replace`/`starts_with`/`ends_with`/`contains`/`iequals`/`icontains`/`istarts_with`/`iends_with` 底层使用 Boost.Algorithm。

### 未支持 / 与标准 Lua 的设计差异

- **函数实参个数严格匹配**：定参函数的实参与形参个数必须严格一致，少传或多传参数会在编译期/运行时直接报错，杜绝标准 Lua 隐式补 nil 或静默截断掩盖的接口 bug（变长参数请显式声明 `...`）。
- **协程（Coroutine）**：不支持 `coroutine.create`/`resume`/`yield`。
- **元表（Metatable）**：不支持 `__index`、`__newindex` 等元方法。
- **`require`/`module`**：无标准模块系统（由 `package "Name"` 机制替代）。
- **`rawequal`/`rawget`/`rawset`/`rawlen`**：因无元表，这些函数无意义。
- **debug 标准库**：不支持 `debug.*`。
- **隐式类型转换**：算术中不做字符串→数字的隐式转换（`"10" + 1` 会报错）。
- **隐式全局变量**：局部变量必须使用 `local` 声明，不支持隐式全局赋值。
- **文件级 local 为 const 绑定**：初始化后不可整槽再赋，`__fakelua_init` 创建的 Table 深 const；跨帧可变状态请用 NativeObject / `new_global_obj`。
- **文件级只有声明**：包声明可以不写；写了就必须是第一条语句，三种写法都认：`package "Name"`、`package = "Name"`、`package("Name")`。其余文件级形式是 `local`、`local function` 和 `function`。顶层调用、赋值、`return`、`if`、`while` 编译失败（`unsupported file-level statement`）。没有 `require` / `module`。跨包调用写成 `pkg.func(...)`。
- **只有 `nil` 和 `false` 为假**：`0` 为真，`not false` 为真。
- **运算符优先级与 Lua 5.4 一致**。`^` 和 `..` 右结合，其余二元运算符左结合。`//` 与 `*` `/` `%` 同级，所以 `a + b % 7` 是 `a + (b % 7)`，`a * b + c // d` 是 `(a * b) + (c // d)`。

  | 优先级 | 运算符 |
  |---|---|
  | 1 | `or` |
  | 2 | `and` |
  | 3 | `<` `>` `<=` `>=` `~=` `==` |
  | 4 | `\|` |
  | 5 | `~` |
  | 6 | `&` |
  | 7 | `<<` `>>` |
  | 8 | `..` |
  | 9 | `+` `-` |
  | 10 | `*` `/` `//` `%` |
  | 12 | `^` |

- **字符串转义跟 Lua，不跟 C**：`\ddd` 是十进制，最多三位，`\033` 是字节 33。`\xHH` 是正好两位的十六进制。ESC 写成 `\x1b` 或 `\027`。
- **冒号调用插入接收者**：`obj:f(1)` 与 `obj.f(obj, 1)` 都是两个实参。直接调用少传或多传在编译期拒绝。按名字解析的调用，包括跨包 `pkg.func(...)`，实参数不对时在运行期拒绝。`function T:f(...)` 这种方法定义会编译失败（`Unsupported function name with method definition`）。
- **`json.encode` 拒绝数组空洞**：整数键就代表数组意图——键都是正整数但不从 1 起连续的表
  （`t[1]="a"; t[3]="c"`，甚至 `{[1001]=...}`）一律报错，而不会退化成 `{"1":"a","3":"c"}`：上线的
  数据形状不许静默改变。协议数组请保持无洞（用 `""` 或 `{}` 占位，别留 nil）；要按 id 建映射就
  用字符串键（或 `container.map`）。`#t` 仍与标准 Lua 一致只数到第一个 nil；
  `serialize.encode/decode` 会保留非连续键。
- **语法诊断保留自身源码位置**：嵌套编译失败仍报告其自身文件名、行和列；正确计算长字符串和 Lua 各种换行形式，短字符串未闭合时明确提示原因。
- **运行期错误带 Lua 源码位置和调用栈**：各后端都会输出形如 `attempt to perform arithmetic on non-numeric value at main.lua:4` 的消息，后面跟着 `stack traceback:`（最近的调用在前，含文件、行和函数名）。原生函数显式抛出的 `FakeluaException` 也可定位。其他 C++ 异常保留各后端现有传播行为。`stacktrace` 仍是 C++ 堆栈。解释器的尾调用复用当前帧，不另占一帧。

### 内核 profile

`CompileConfig::mode` 选择语言 profile。默认是 `CompileMode::Default`。`flua --mode=kernel` 设为 `CompileMode::Kernel`。

内核模式在编译期拒绝：

- 浮点字面量，例如 `3.14`、`1.0`、`1e2`
- `/` 运算符；整除写成 `//`

诊断是 `floating-point literal is forbidden in --mode=kernel` 和 `float division '/' is forbidden in --mode=kernel`。同一个文件在默认 profile 里仍然可以编译 `3.14` 和 `1 / 2`。浮点特化以及 `CVar` 里的 `double` 留在默认路径。内核模式不为这个开关去保存 XMM，也不把 C 后端变成裸机后端。

### 宿主 `CVar` 不是内核值

每个 JIT 翻译单元嵌入 `src/compile/c_runtime_cov.h`（字符串挂在 `src/compile/c_runtime_header.h` 后面）。这份头文件是宿主运行时：以 `#include <math.h>` 开头，后面是一串依赖宿主 JIT 和带帧 arena 的 `State` 的 `FL_*` 宏。fakecc 没有预处理器，也编不了这套 C++。不要把它接到内核上。

布局是 16 字节，联合体里有 `double`，并用编译期断言锁住大小：

```c
typedef struct CVar {
    int type_;
    int flag_;
    union {
        bool b;
        int64_t i;
        double f;
        VarString *s;
        VarTable *t;
        VarMulti *m;
        VarClosure *cl;
    } data_;
} CVar;
typedef char check_cvar_size[sizeof(CVar) == 16 ? 1 : -1];
```

大小、字段顺序和这条断言保持不动。内核值是另一套表示，由 fakeos 的 `flrt` 定义：一个寄存器宽的 `u64`，低 3 位是标签（`nil`、小整数、完整 `i64`、布尔、字符串、表、闭包、多返回值），联合体里没有 `double`。两套表示不要合成同一种。

## 快速上手

### 构建（Linux / macOS / Windows）

#### 系统要求
- **C++23** 编译器（GCC 11+ / Clang 16+ / MSVC 2022+）
- CMake 3.5+
- make 或 ninja
- LLVM/Clang 开发库（`FAKELUA_ENABLE_LLVM` 默认 ON）：Linux 安装 `llvm-18-dev libclang-18-dev libclang-cpp18-dev`（或 LLVM 19 对应包）；macOS 安装 `brew install llvm@19`。可用 `-DFAKELUA_ENABLE_LLVM=OFF` 在不安装这些库时构建。Emscripten/WASM 构建会强制关闭该选项。

#### Linux / macOS

```bash
cmake -S . -B build
cmake --build build --parallel
```

> macOS 需先 `brew install lua cmake`，并在 cmake 时加 `-DCMAKE_PREFIX_PATH="$(brew --prefix)"`。

仅构建核心库与命令行工具（不含测试/基准）：

```bash
cmake --build build --target fakelua flua --parallel
```

依赖由 CPM 拉取（`CPM_SOURCE_CACHE`，默认 `~/.cache/CPM`）。Boost 是超级构建，每个库都是一
个 git 子模块，缓存里可能「有仓库对象但子模块工作区是空的」，此时 configure 会一个接一个地
报缺 `Boost::*` target。检测到这种情况时 configure 会直接停下并给出修复命令：

```bash
cd ~/.cache/CPM/boost/<hash>
git submodule update --init --depth 1 --jobs 8
git submodule foreach --recursive 'if [ -e .git ]; then git checkout HEAD -- .; fi'
```

#### Windows（MSYS2 + MinGW）

```bash
cmake -S . -B build -G Ninja
cmake --build build --parallel
ctest --test-dir build -V
```

### Web / WebAssembly 构建

需要 Emscripten SDK（`emcc` / `emcmake`；CI 使用 emsdk 7.0.5）：

```bash
emcmake cmake -S . -B build-web -DFAKELUA_BUILD_WEB=ON \
    -DFAKELUA_BUILD_TESTS=OFF -DFAKELUA_BUILD_BENCHMARKS=OFF \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --target fakelua_web --parallel
```

产物为 `build-web/web/fakelua_web.html`、`fakelua_web.js` 和 `fakelua_web.wasm`。需要通过 `http://` 访问（`file://` 会阻止加载 `.wasm` 文件）：

```bash
python3 -m http.server 8124 -d build-web/web
# 打开 http://localhost:8124/fakelua_web.html
```

浏览器运行器的 Node 测试位于 [`web/tests/`](web/tests)：生命周期 smoke 测试、`JIT_INTERP` 兼容性矩阵，以及 `clang.wasm` guest JIT 矩阵（同时按期望结果校验程序输出）。

```bash
cd web/tests
npm ci
FAKELUA_WEB_JS=$PWD/../../build-web/web/fakelua_web.js npm test
```

Emscripten 构建会强制使用静态库，并关闭测试、基准测试和动态外部模块。

### 测试与基准

```bash
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel
ctest --test-dir build -V
./build/bin/bench_mark
```

> 单元测试与 benchmark 依赖 Lua 开发包（头文件 `lua.h` 和库文件）。
> - 在 Linux 上：`sudo apt-get install liblua5.4-dev` 或 `liblua5.3-dev`
> - 在 macOS 上：`brew install lua`
> - 在 Windows MSYS2 上：`pacman -S mingw-w64-ucrt-x86_64-lua`

### 命令行工具 `flua`

```bash
./build/bin/flua <script.lua | dir/> [--once] [--jit_type=<0|1|2>]
```

入口名固定为 package `main` 下的三个函数，不提供改名参数，所有应用写法一致：

```lua
package "main"

function init() ... end      -- 启动时调用一次
function update() ... end    -- 每帧调用一次
function fini() ... end      -- 退出前调用一次
```

- `<script.lua | dir/>`：单个脚本，或一个目录（把目录下所有 `.lua` 按文件名排序编译）
- `--once`：只跑 `init` + `fini`，不进 `update` 循环（一次性脚本 / 自检）
- `--jit_type`：`0`=TCC，`1`=GCC，`2`=INTERP（字节码虚拟机）。只编译选中的后端：选 INTERP
  就不必再为每个文件跑一遍 GCC（约 0.6 秒）去产出永远不会执行的代码。
- `--log_level`：最低日志级别，默认 `3`=Warn（`0`=Trace … `6`=Off）。常驻服务不该被逐文件的
  INFO 编译日志盖掉真正的错误；想看回来就传 `--log_level=2`。
- `--debug`：是否启用调试模式（默认 `false`，若为 `true` 则输出生成的 C 源码 / 更详细诊断）

`update` 返回后宿主立刻再调一次；需要固定节奏的脚本自己在 `update` 末尾 `os.sleep(毫秒)`
（fakelua 的 `os.sleep` 单位是毫秒）。

优雅退出（两种都会先执行 `fini`）：`update` 返回非 0，或 Lua 侧调 `flua.set_exit(code)`。
注意 `os.exit` 仍是立即退出、跳过 `fini`。信号不由 flua 处理——要不要接管
SIGINT / SIGTERM 是应用自己的决定。

三个阶段各自是一次独立的顶层 Call。这一点很关键：fakelua 没有 GC，帧 arena 只在顶层 Call
入口（reentrant 计数回到 0）重置，若把 `while true` 写在一个 Lua Call 里，arena 会无限增长。
`update` 里只做一帧的活（泵 IO/定时器、分发请求）。

### 安装与 CMake 集成

#### 安装到系统

```bash
# 编译
cmake -S . -B build
cmake --build build --parallel

# 安装（默认前缀：/usr/local）
sudo cmake --install build
# 或：cd build && sudo make install
```

`flua` 是单独的 component（`cli`）并标了 `OPTIONAL`，所以「只构建库」之后再执行安装时，
即使没有构建出 `flua` 也能正常完成：

```bash
cmake --build build --target fakelua --parallel
sudo cmake --install build            # 装库，跳过没构建出来的 flua
sudo cmake --install build --component cli   # 或者只装命令行工具
```

#### 在其他 CMake 项目中使用

安装到系统后，其他 CMake 项目可以通过标准的 `find_package` 引入并链接 FakeLua：

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_project CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 查找 FakeLua
find_package(fakelua REQUIRED)

add_executable(my_project main.cpp)

# 链接 fakelua（自动引入头文件路径和链接参数）
target_link_libraries(my_project PRIVATE fakelua::fakelua)
# 同时兼容不带命名空间的别名写法：
# target_link_libraries(my_project PRIVATE fakelua)
```

在 C++ 代码中引用头文件：

```cpp
#include "fakelua.h"
// 或者使用带目录前缀的形式：
// #include <fakelua/fakelua.h>
```

FakeLua 还会同时安装 `fakelua.pc`，支持通过 `pkg-config` 使用。

## C++ API 详细文档

### 快速使用

```cpp
FakeluaStateGuard guard;
State* s = guard.GetState();
CompileFile(s, "script.lua", CompileConfig{.debug_mode = false});

int sum = 0;
Call(s, JIT_GCC, "add", sum, 10, 20); // 嵌入调用 Lua 函数
```

### 状态管理

```cpp
// 手动管理（不推荐，容易泄漏）
State* s = FakeluaNewState(StateConfig{});
// ... 使用 s ...
FakeluaDeleteState(s);

// 或使用 RAII 风格（推荐）
FakeluaStateGuard guard(StateConfig{});
State* s = guard.GetState();
// ... 使用 s ...
// 自动释放
```

### API 概览

| 函数 | 功能 |
|------|------|
| `FakeluaNewState()` | 创建 FakeLua 状态 |
| `FakeluaDeleteState()` | 释放 FakeLua 状态 |
| `CompileFile()` | 编译 Lua 文件 |
| `CompileString()` | 编译 Lua 代码字符串 |
| `Call()` | 调用编译后的函数 |
| `GetLastRecordedCCode()` | 获取最近编译的 C 代码 |
| `SetVarInterfaceNewFunc()` | 设置自定义 VarInterface 工厂 |
| `SetDebugLogLevel(s, level)` | 设置本 State 的日志级别（`LogLevel::Warn` … `LogLevel::Trace`；Lua 侧用 `log.set_level`） |

### 类型转换

宿主代码请用公开助手；`inter::` 那套转换是解释器与 JIT 的内部实现，宿主不该依赖。

```cpp
// 原生回调里读参数（参数缺失或为 nil 时取默认值）
int64_t id = GetNativeIntArg(s, args, n, 0, 0);
std::string name = GetNativeStringArg(s, args, n, 1, "anon");
bool flag = GetNativeBoolArg(s, args, n, 2, false);
double ratio = GetNativeFloatArg(s, args, n, 3, 1.0);

// 返回值
return NativeString(s, name);   // 另有 NativeInt / NativeBool / NativeFloat / NativeNil
```

### 注册原生函数

两种写法。回调式自己读 `CVar` 数组并声明形参个数（`arg_count` + `is_vararg`）：

```cpp
RegisterNativeFunction(s, "greet", 1, false,
    [](State *s, CVar *args, int n) -> CVar {
        return NativeString(s, "hello " + GetNativeStringArg(s, args, n, 0));
    });
```

强类型模板把「首参是 `State *`」的可调用对象包成原生函数。模板形参是 `<Ret, Args...>`，
所以函数类型必须写在 `std::function<>` 里，只有这一种写法能编译：

```cpp
RegisterNativeFunction(s, "hp_of", false,
    std::function<int64_t(State *, int64_t)>([](State *, int64_t id) { return id * 2; }));
```

写成 `RegisterNativeFunction<std::string(State *, int64_t)>(...)` 会把整个函数类型当成
`Ret`；头文件用 `static_assert` 直接点出这一点，而不是刷出一屏
「function cannot return function type」。

### Table 与对象互转

```cpp
class CustomVar : public VarInterface { /* ... */ };
SetVarInterfaceNewFunc(s, []() { return new CustomVar(); });
// Call 中传递的 table 类型参数会自动构造为 CustomVar 实例
```

## 标准库与外部动态插件模块

FakeLua 在 `src/native/` 下提供 30+ 个独立 C++ 原生模块（每个 `State` 创建时自动注册），覆盖数学、字符串、表、IO、网络、定时器、事件、随机数、容器、压缩、加密、序列化、数据库、Protobuf、配置解析、日志、子进程等领域。

> **完整 API 文档：** [src/native/README.zh.md](src/native/README.zh.md) / [English](src/native/README.md)

| 分类 | 模块 |
|------|------|
| 核心 Lua | `basic`、`math`、`table`、`string`、`os`、`utf8`、`io`、`random` |
| 运行时 / IO | `runtime`（`runtime.tick()`）、`net`（TCP/UDP）、`http`（HTTP/1.1）、`url`、`timer`、`event` |
| 数据 | `json`、`csv`、`serialize`、`protobuf`、`container`（Boost.Container deque/vector/list/map/set） |
| 配置解析 | `yaml`、`toml`、`xml`、`ini` |
| 数据库 | `mysql`（异步 + 连接池）、`redis`（异步）、`sqlite`（同步） |
| 加解密 / 压缩 | `compress`（LZ4/zlib/gzip/Zstd）、`crypto`（OpenSSL 摘要/对称加密、UUID、CRC-32、xxHash） |
| 进程 | `process`（`process.run`；不替换 `os.execute`） |
| 日志 | `log`（级别、分类标签输出、文件滚动） |
| 对象 | `object`（NativeObject Lua 侧 API） |

> `string.find`/`match`/`gmatch`/`gsub` 使用 **Lua 5.4 模式**（自包含字节模式引擎，位于 `src/native/string/lua_pattern.*`），不是 ECMAScript/POSIX 正则。

### Lua 模式匹配

`string.find`/`match`/`gmatch`/`gsub` 严格遵循 PUC-Rio Lua 5.4 语义，包括：

- **转义**：标点用 `%.` `%(` `%)` `%%` `%+` 等；`.` 匹配任意单字节。
- **字符类**：`%a %c %d %g %l %p %s %u %w %x`，大写取反；`%z` 匹配零字节。
- **集合/区间**：`[set]`、`[^set]`、`[a-z]`、集合内嵌字符类（`[%d_]`）、开头的 `]`/`-` 按字面量处理。
- **量词**：`* + - ?`，含 Lua 独有的惰性 `-`（`a.-b`）。
- **锚点**：模式开头的 `^` 与末尾的 `$`。
- **捕获**：嵌套 `(...)`、位置捕获 `()`、模式内反向引用 `%1`…，gsub 替换串 `%0`…`%9` 与 `%%`。
- **前沿模式** `%f[set]` 与**平衡匹配** `%bxy`。
- **gsub**：替换值可为字符串/函数/表；函数或表返回 `nil`/`false` 时保留原匹配；`find` 的 `plain=true` 跳过模式引擎。
- **非法模式直接报错**（可被 `pcall` 捕获），而不是静默返回不匹配。

```lua
string.match("limit=15", "%d+")                          --> "15"
string.gsub("hello world", "(%w+) (%w+)", "%2 %1")      --> "world hello", 1
string.match("a(b(c)d)e", "%b()")                       --> "(b(c)d)"
```

> Lua 模式**不是**正则：没有分支交替（`a|b`），转义前缀是 `%` 而非 `\`。按 ECMAScript 正则写法编写的脚本（如 `"\\d+"`、`$1` 替换）需改写为 Lua 写法（`"%d+"`、`"%1"`）。

### 外部动态插件模块

默认 `FAKELUA_DYNAMIC_EXTERNAL_MODULES=ON` 时，依赖第三方库（Boost、libevent、OpenSSL、MariaDB 等）的可选原生模块编为独立动态库 `libfakelua_<模块>.so` / `.dylib` / `.dll`，核心 `libfakelua`、`flua` 和自举单可执行文件只包含核心运行时。每个 `State` 在创建时按需加载这些插件。

- **查找顺序**：`StateConfig::external_module_dirs`，然后是环境变量 `FAKELUA_MODULE_PATH`（POSIX 以 `:` 分隔，Windows 以 `;` 分隔），然后是可执行文件所在目录及其 `lib/` 与 `../lib` 子目录，最后是系统库搜索路径。
- **选择加载**：`StateConfig::external_modules` 限定只加载列出的模块名（空 = 加载全部已启用的外部模块）。插件缺失或加载失败时记录警告并跳过；若 `StateConfig::strict_external_modules` 为 `true`，则抛出错误。
- **模块开关**：`FAKELUA_WITH_NET`、`FAKELUA_WITH_HTTP`、`FAKELUA_WITH_JSON` 等可单独启用或关闭某个原生模块。
- **静态链接**：`-DFAKELUA_DYNAMIC_EXTERNAL_MODULES=OFF` 时，已启用的模块直接链入库中。Windows 静态核心无法承载动态插件，会回退为静态链接。
- **WebAssembly**：不支持动态原生模块。

## 自举编译器（Self-Hosting）

FakeLua 内置完整的纯 Lua 自举编译前端与编译驱动（`selfhost/src/`，按 `package` 拆分为词法、语法、语义、类型推导、特化发射、C 代码生成、内嵌运行时头、驱动与入口等模块）：

- **前端与特化能力完备**：完整覆盖词法、语法、语义校验（`<const>`、`goto`/label、`--mode=kernel`、常量折叠、参数与寄存器上限模拟等）、类型推导、按函数参数数学特化克隆、表结构特化（`flua_spec_*`）、表达式级守卫快路径、内嵌运行时头、流式 C 代码生成，以及纯 Lua 驱动调用 GCC 或内置 TCC 工具链编译链接。
- **完整 `flua` 宿主与三后端对齐**：自举单 exe 同时支持直接运行单文件/多文件/目录脚本（`--once`、默认 `init`/`update`/`fini` 生命周期与 `flua.set_exit`、`--jit_type=0` 内存 TCC JIT、`--jit_type=1` 内存 GCC JIT、`--jit_type=2` 纯 Lua 字节码后端 `bc_gen.lua`、`--mode=kernel`、`--debug`、`--log_level`、`--version` 及参数透传）与单文件/多文件/目录 AOT（`--aot_out=<exe>` 及编译驱动选项），全程由纯 Lua 前端编译，不回退调用 C++ 编译前端。
- **种子与共享运行时边界**：C++ 前端（`flua`）作为引导种子与默认宿主前端保留；种子 `flua`、自举编译器（`v1`/`v2`）及 AOT 产出的用户程序统一链接 C++ 核心运行时（`libfakelua.a`）；Boost、libevent、OpenSSL 等可选第三方模块以外部 `.so` 插件（`lib/libfakelua_*.so`）形式按需动态加载。
- **单可执行文件与洁净室自举**：`flua`、`compiler_v1`、`compiler_v2` 均为单可执行文件，核心运行时归档与 TCC/GCC 编链所需头文件已内嵌（`FLSDK001`），可在脱离仓库构建树的洁净室环境中独立运行并完成自举重建。
- **自举编译器驱动全量单测**：设置环境变量 `FAKELUA_SELFHOST_COMPILER=<path/to/compiler_v2>` 后，所有 `CompileFile` / `CompileString` 调用（`skip_jit` 仅解析请求除外）都会路由到自举单 exe 的 `--worker` 常驻进程：TCC/GCC 后端加载其生成的 C，INTERP 后端加载其生成的 `FLBC0001` 字节码；宿主注册的 native 函数与模块根以符号表形式传给 worker，全程不回退 C++ 种子前端。
- **验证与 CI 门禁**：`test/test_selfhost.cpp` 含 9 项单测（词法逐 token 差分、前端静态差分、`test/lua` 全语料 1,084 文件零排除的 C/TCC 与纯 Lua 字节码/INTERP 双后端运行期差分、数学/表特化生成与运行、多文件自举三代字节一致固定点、多文件目录跨 `package` AOT，以及 `--jit_type=0/1/2` / `--once` / 生命周期 / `--aot_out` / `--mode=kernel` 全套 CLI 验收），并由 `selfhost/e2e_check.sh` / `selfhost/clean_room_check.sh` 与 [`.github/workflows/selfhost.yml`](.github/workflows/selfhost.yml) CI 流水线保障；该流水线还会构建 `unit_tests`，运行 `selfhost_*` 测试，并以洁净室 `compiler_v2` 作为 `FAKELUA_SELFHOST_COMPILER` 运行完整 `unit_tests`。

命令行用法、打包目录结构与洁净室验证详见 [selfhost/README.zh.md](selfhost/README.zh.md)。

## FakeCC 移植版

[`fakecc_port/`](fakecc_port/README.md) 是使用与 [FakeCC](https://github.com/esrrhs/fakecc) 兼容的 `.cpp` 方言编写的 FakeLua 移植版。它复用 FakeLua 的 C 运行时源码，同时支持 GCC JIT 后端（`--jit_type=1`）与进程内寄存器字节码解释器后端（`--jit_type=2`）。

- **库支持**：完整的 Lua 5.4 标准库，以及 `fakecc_port/src/libs/` 中的全部 23 个扩展模块，可选的系统库按需加载。
- **使用接口**：`fakecc_port/build/flua` 命令行宿主、提前编译（`--aot_out`），以及提供 C 嵌入 API 的 `libfakelua_cc.a` 静态库。
- **构建与测试**：FakeCC 版本要求、构建与使用说明、嵌入方式，以及与 C++ 实现的对拍测试，详见 [fakecc_port/README.md](fakecc_port/README.md)。

## 性能基准

对比 Lua 5.4、FakeLua TCC、FakeLua GCC，覆盖 Fibonacci、GCD、快速幂、线性求和、冒泡排序、筛质数等 11 类算法（Release `-O3` 模式）：

| 算法（典型参数） | Lua 5.4 | FakeLua TCC | FakeLua GCC |
|---|---|---|---|
| Fibonacci n=32 | 290.1 ms | 222.4 ms（**1.3x**） | 5.4 ms（**53.5x**） |
| Sum n=5000000 | 33.8 ms | 16.2 ms（**2.1x**） | 2.0 ms（**16.7x**） |
| Popcount n=100000 | 17.5 ms | 3.2 ms（**5.6x**） | 1.0 ms（**16.9x**） |
| BubbleSort n=200 | 1.5 ms | 1.5 ms（1.0x） | 159.7 μs（**9.6x**） |
| Sieve n=5000 | 334.1 μs | 467.2 μs（0.72x） | 62.9 μs（**5.3x**） |
| FloatPoly n=1000000 | 91.2 ms | 13.8 ms（**6.6x**） | 3.7 ms（**24.4x**，与 C++ 持平） |

> 2026-11-30 这次测量里，TCC 在 Fibonacci 上只比 Lua 略快，Sieve 反而更慢。GCC 仍然领先数值场景，FloatPoly 与手写 C++ 持平。完整数据见 [benchmark/README.zh.md](benchmark/README.zh.md) / [English](benchmark/README.md)。

## 架构：关键组件

| 模块 | 职责 |
|------|------|
| `lexer/parser` | Lua 词法和语法解析 |
| `syntax_tree` | AST 表示和遍历 |
| `preprocessor` | Lua 语法规范化（如 functiondef 提升） |
| `semantic_analysis` | 语义和控制流分析 |
| `type_inferencer` | 静态类型推导和 specialization 决策 |
| `c_gen` | C 代码生成和类型驱动优化 |
| `interp/*` | 字节码生成、指令集与解释器虚拟机 |
| `compile_common` | 公共类型推导和代码生成工具 |
| `jit/*` | TCC/GCC 后端、GCC JIT 文件系统缓存与 `Vm` 函数注册表 |
| `native/*` | 内置标准库（net、http、db、crypto 等） |
| `state` | FakeLua 运行时状态管理 |
| `var` | 动态值 CVar 和转换工具 |
| `selfhost/*` | 纯 Lua 自举编译器模块（`selfhost/src/`）、单 exe 打包与洁净室验证脚本 |
| `web/*` | Emscripten 浏览器运行器（`web_main.cpp`、`shell.html`）及其 Node 测试（`web/tests/`） |

## 常见问题

### Q: 为什么选择 Lua 子集而不是完整 Lua？
A: 完整 Lua 的某些动态特性（如 metatable）很难高效编译。子集实现聚焦于可静态分析的常见模式，通过类型推导和 JIT 编译获得接近 C 的性能。

### Q: TCC、GCC、INTERP 与 WASM 如何选择？
A: **GCC** 是生产环境主力（`-O3`）。**TCC** 编译极快，适合开发与 CI。**INTERP** 跑字节码、无需宿主 C 编译器，适合受限环境、工具链与语义校验；热路径仍可与 JIT 闭包混合调用。**WASM** 是浏览器后端，由页面用 `clang.wasm` 编译生成的 C。

### Q: 可以在嵌入式环境中使用吗？
A: 可以——用 **JIT_INTERP**（运行时不依赖 GCC/TCC）或体积很小的 **TCC** 后端。OpenSSL/MySQL 等 native 依赖可按构建需求裁剪。

### Q: 如何调试生成的 C 代码？
A: 启用 `CompileConfig::debug_mode` 查看日志和 C 代码；使用 `GetLastRecordedCCode()` 导出 C 代码进行分析。

### Q: 支持多线程吗？
A: 每个 `State` 当前为线程本地对象，多线程环境中应为每个线程创建独立的 `State`。

## 许可证

FakeLua 基于 [MIT 许可证](LICENSE) 发布。
