# FakeLua 内置扩展库

所有内置原生库的详细 API 参考。每个模块位于 `src/native/` 下的独立子目录，包含 `.h` 和 `.cpp` 文件对。

> 高层概览请参阅[主 README](../README.md)。

## 模块一览

| 模块 | 目录 | 说明 |
|------|------|------|
| basic | `basic/` | 全局函数：`print`、`type`、`tostring`、`tonumber`、`select`、`error`、`assert`、`pcall`、`xpcall`、`next`、`pairs`、`ipairs`、`collectgarbage` |
| math | `math/` | 数学函数：算术、三角、指数/对数、随机数、常量、特殊函数 |
| table | `table/` | 表操作：`insert`、`remove`、`concat`、`sort`、`pack`、`unpack`、`move`、`create` |
| string | `string/` | 字符串操作：子串、大小写、trim/split/join/replace、Lua 模式匹配、格式化、二进制 pack/unpack、序列化 |
| os | `os/` | 系统接口：时间、日期、环境变量、文件操作、进程执行（Windows 上路径走 Boost.Nowide UTF-8） |
| utf8 | `utf8/` | UTF-8 编解码：`char`、`codepoint`、`codes`、`len`、`offset` |
| io | `io/` | 文件 IO：open、close、read、write、seek、popen、标准流 |
| net | `net/` | TCP/UDP 网络：服务端/客户端、帧协议、自定义解析器、异步事件分发 |
| http | `http/` | HTTP/1.1 客户端和服务端（libevent），由 `runtime.tick()` 驱动 |
| url | `url/` | URL 解析/拼接与百分号编解码（Boost.URL） |
| timer | `timer/` | 定时器：一次性、周期心跳，由 `runtime.tick()` 驱动 |
| runtime | `runtime/` | 统一事件泵：`runtime.tick()` 驱动所有需要周期推进的模块 |
| event | `event/` | 发布/订阅事件系统：`on`、`once`、`off`、`emit`、`clear`、`clear_all` |
| random | `random/` | 可种子随机数（PCG-32）：`int`、`float`、`dice`、`chance`、`weighted`、`get_state`、`set_state` |
| container | `container/` | 跨帧持久 deque / vector / small_vector / list / 有序 map / set（Boost.Container），NativeObject 承载 |
| compress | `compress/` | 压缩：LZ4、zlib、gzip、Zstd |
| crypto | `crypto/` | 加解密：MD5/SHA1/SHA256、hex/base64、UUID、CRC-32、xxHash-64、AES/RC4/Blowfish/DES/3DES |
| csv | `csv/` | CSV 解码/编码 |
| json | `json/` | JSON 编码/解码 |
| yaml | `yaml/` | YAML 解码/编码（yaml-cpp） |
| toml | `toml/` | TOML 解码/编码（toml++） |
| xml | `xml/` | XML 解码/编码（pugixml） |
| ini | `ini/` | INI 解码/编码（inih） |
| mysql | `mysql/` | 异步 MySQL 客户端：直连 + 连接池 |
| redis | `redis/` | 异步 Redis 客户端（hiredis + libevent） |
| sqlite | `sqlite/` | SQLite3 封装：exec、预处理语句、同步 |
| process | `process/` | 子进程（POSIX `fork`/`execve`，Windows `CreateProcessW`）；不替换 `os.execute` |
| serialize | `serialize/` | 二进制序列化：zigzag + varint 编码 + 字符串去重 |
| protobuf | `protobuf/` | 运行时 .proto 解析、标准 protobuf3 wire 编码/解码 |
| log | `log/` | 每 `State` 日志：`trace`、`debug`、`info`、`warn`、`error`、`critical`、`set_level`、`set_file` |
| object | `object/` | NativeObject Lua 侧 API：组管理、对象创建/查找 |

---

## 线程模型

`State` 是单线程实体：同一时刻只能有一个线程访问它，要并发就每个线程一份 `State`。

native 层按这个前提组织：**所有可变状态都挂在 `State` 上**，模块内部通过
`State::GetModuleState<T>()` 取自己的私有状态（首次访问时创建，随 `State` 销毁）。因此各
`State` 之间不共享任何容器，也就不需要加锁。具体说：

- 原生对象、分组、全局对象、id 发号都是每 `State` 一份，见 `State::GetNativeObjectManager()`
  （C++ 侧另有自由函数 `GetNativeObjectManager(State *)`，因为 `State` 对外是不透明类型）；
- 定时器、事件监听、net/mysql/sqlite/io 的对象表、protobuf 的 .proto schema 注册表，都是每
  `State` 一份，一个 `State` 里注册的东西不会泄漏到另一个；
- 复用的临时缓冲区归它服务的那个对象：解包用的线性暂存区在 `CircularBuffer` 上
  （`HeaderScratch` / `PayloadScratch`）。WebSocket 基于 libevent（`bufferevent`），握手与掩码
  由连接对象自行维护；低频随机数（生成临时文件名）直接用局部变量。

JIT 的错误边界链（`jit_error_boundary.h`）也挂在 `State` 上：链顶存在
`State::GetJitErrorBoundary()`，边界对象本身在 C++ 栈上。`RunWithJitErrorBoundary` /
`GuardJitEntry` / `InJitFrame` 都要传 `State`，所以 `inter::DispatchCall` 也带上了 `State`
参数。一个 `State` 只被一个线程持有，脚本也只在它自己的栈上跑，链顶天然是每 `State` 一份。

日志也必须带 `State`：`LOG_*` 宏和 JIT 里的 `FakeluaLogLua` 第一个参数都是 `State *`。
级别和日志文件都是每 `State` 一份（`StateConfig::log_level` / `log_file`，运行期也可用
`log.set_level` / `log.set_file`）。`log_file` 留空就只打控制台；`s` 为 `nullptr`
（例如 `ThrowFakeluaException`）按 Info、只打控制台。控制台仍由一把全进程锁串行化，
因为 stdout/stderr 是进程共享的。

库里不再有 `thread_local`。

---

## Basic（全局函数）

**文件：** `basic/native_basic.h` · **注册：** `RegisterBasicLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `print(...)` | vararg | 打印所有参数（tab 分隔）到 stdout，带换行 |
| `type(v)` | 1 | 返回类型名：`"nil"`、`"boolean"`、`"number"`、`"string"`、`"table"`、`"function"`、`"userdata"` |
| `tostring(v)` | 1 | 值转字符串 |
| `tonumber(v [, base])` | 1-2 | 字符串转数字，可选进制（2-36） |
| `select(n, ...)` | vararg | 选取第 `n` 个起的参数；`select("#", ...)` 返回参数个数 |
| `error(msg [, level])` | 1-2 | 抛出错误 |
| `assert(v, ...)` | vararg | `v` 为假则抛错；否则返回所有参数 |
| `pcall(f, ...)` | vararg | 安全调用；返回 `true, result...` 或 `false, errmsg` |
| `xpcall(f, msgh, ...)` | vararg | 带错误处理器的安全调用 |
| `next(t, ...)` | vararg | 遍历表的下一个键值对 |
| `pairs(t)` | 1 | 通用遍历迭代器 |
| `ipairs(t)` | 1 | 整数索引遍历迭代器 |
| `collectgarbage([opt])` | vararg | 仅 `"count"` 返回内存 KB；其他选项为空操作 |

---

## Math（数学）

**文件：** `math/native_math.h` · **注册：** `RegisterMathLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `math.abs(x)` | 1 | 绝对值（处理 INT64_MIN） |
| `math.floor(x)` | 1 | 向下取整 |
| `math.ceil(x)` | 1 | 向上取整 |
| `math.max(...)` | vararg | 最大值 |
| `math.min(...)` | vararg | 最小值 |
| `math.sqrt(x)` | 1 | 平方根 |
| `math.sin/cos/tan(x)` | 1 | 三角函数 |
| `math.asin/acos/atan(x)` | 1 | 反三角函数 |
| `math.atan2(y, x)` | 2 | 双参数反正切 |
| `math.sinh/cosh/tanh(x)` | 1 | 双曲函数 |
| `math.exp(x)` | 1 | 指数 e^x |
| `math.log(x [, base])` | 1-2 | 对数，可选底数 |
| `math.log10(x)` | 1 | 常用对数 |
| `math.pow(x, y)` | 2 | 幂运算 x^y |
| `math.fmod(x, y)` | 2 | 浮点取模 |
| `math.ldexp(x, exp)` | 2 | x * 2^exp |
| `math.modf(x)` | 1 | 整数和小数部分 |
| `math.frexp(x)` | 1 | 尾数和指数 |
| `math.deg(x)` | 1 | 弧度转角度 |
| `math.rad(x)` | 1 | 角度转弧度 |
| `math.copysign(x, y)` | 2 | 复制符号 |
| `math.type(x)` | 1 | 返回 `"integer"`、`"float"` 或 nil |
| `math.tointeger(x)` | 1 | 无损转整数 |
| `math.ult(x, y)` | 2 | 无符号小于比较 |
| `math.random(...)` | vararg | 随机数：0 参 [0,1)，1 参 [1,u]，2 参 [l,u] |
| `math.randomseed(...)` | vararg | 设置随机种子 |
| `math.erf(x)` | 1 | 误差函数 |
| `math.erfc(x)` | 1 | 余误差函数 |
| `math.gamma(x)` | 1 | Gamma 函数 Γ(x) |
| `math.lgamma(x)` | 1 | Log-gamma ln Γ(x) |
| `math.clamp(x, lo, hi)` | 3 | 将 `x` 限制在 `[lo, hi]`（三个参数都是整数则返回整数） |

**常量：** `math.pi`、`math.huge`、`math.maxinteger`、`math.mininteger`

---

## Table（表操作）

**文件：** `table/native_table.h` · **注册：** `RegisterTableLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `table.insert(t, [pos,] val)` | vararg | 在指定位置或末尾插入值 |
| `table.remove(t, [pos])` | vararg | 删除指定位置或末尾元素，返回该元素 |
| `table.concat(t, [sep, [i, [j]]])` | vararg | 拼接元素，可选分隔符和范围 |
| `table.unpack(t, [i, [j]])` | vararg | 解包范围内的元素 |
| `table.pack(...)` | vararg | 将参数打包为带 `n` 字段的表 |
| `table.move(t1, f, e, t, [t2])` | vararg | 在表之间移动元素 |
| `table.sort(t, [comp])` | vararg | 原地排序，可选比较器 |
| `table.create(n, [val])` | vararg | 创建预分配大小的表，可选填充值 |

---

## String（字符串）

**文件：** `string/native_string.h` · **注册：** `RegisterStringLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `string.len(s)` | 1 | 字节长度 |
| `string.sub(s, i, [j])` | 2-3 | 子串，1-based 索引，支持负数 |
| `string.rep(s, n, [sep])` | 2-3 | 重复字符串 n 次，可选分隔符 |
| `string.reverse(s)` | 1 | 反转字符串 |
| `string.lower(s)` | 1 | ASCII 小写 |
| `string.upper(s)` | 1 | ASCII 大写 |
| `string.trim(s)` | 1 | 去掉两端空白（Boost.Algorithm，C locale） |
| `string.trim_left(s)` / `string.trim_right(s)` | 1 | 只去掉左/右空白 |
| `string.split(s, sep)` | 2 | 按分隔串切开（可多字符；空段保留） |
| `string.join(tbl, sep)` | 2 | 用 `sep` 拼接数组（`split` 的逆操作；空 `sep` 为直接拼接） |
| `string.starts_with(s, prefix)` | 2 | 是否以 `prefix` 开头 |
| `string.ends_with(s, suffix)` | 2 | 是否以 `suffix` 结尾 |
| `string.contains(s, needle)` | 2 | 是否包含子串 `needle` |
| `string.replace(s, from, to)` | 3 | 字面量全局替换（`from` 不能为空） |
| `string.iequals(a, b)` | 2 | 大小写不敏感相等（C locale / ASCII） |
| `string.icontains(s, needle)` | 2 | 大小写不敏感包含（C locale / ASCII） |
| `string.istarts_with(s, prefix)` | 2 | 大小写不敏感 `starts_with`（C locale / ASCII） |
| `string.iends_with(s, suffix)` | 2 | 大小写不敏感 `ends_with`（C locale / ASCII） |
| `string.byte(s, [i, [j]])` | vararg | 范围内的字节值 |
| `string.char(...)` | vararg | 编码点 0-255 转字符 |
| `string.format(fmt, ...)` | vararg | 格式化输出（支持 `%s %d %i %u %x %X %o %f %e %E %g %G %c %q %p`） |
| `string.find(s, pattern, [init, [plain]])` | vararg | Lua 模式或纯子串查找；返回位置 + 捕获 |
| `string.match(s, pattern, [init])` | vararg | Lua 模式匹配；返回捕获或完整匹配 |
| `string.gmatch(s, pattern)` | 2 | Lua 模式匹配迭代器 |
| `string.gsub(s, pattern, repl, [n])` | vararg | Lua 模式替换；支持字符串（`%0`-`%9`、`%%`）/函数/表替换 |
| `string.dump(f, [strip])` | vararg | 将闭包序列化为二进制字符串 |
| `load(source, ...)` | vararg | 编译 Lua 源码为闭包 |
| `loadstring(s, ...)` | vararg | `load` 别名 |
| `loadfile(file, ...)` | vararg | 加载并编译 Lua 文件 |
| `string.pack(fmt, ...)` | vararg | 二进制打包（Lua 5.3 格式；`<`/`>`/`=` 由 Boost.Endian 处理） |
| `string.packsize(fmt)` | 1 | 计算格式打包后大小 |
| `string.unpack(fmt, s, [pos])` | vararg | 二进制解包（Lua 5.3 格式；`<`/`>`/`=` 由 Boost.Endian 处理） |

> `string.find`/`match`/`gmatch`/`gsub` 遵循 **Lua 5.4 模式**（自包含匹配器在 `string/lua_pattern.*`）：`%` 转义（`%.`、`%d`、`%w` 等）、字符类、自定义集合、`* + - ?` 量词、`^`/`$` 锚点、嵌套/位置捕获与反向引用、前沿模式 `%f[set]`、平衡匹配 `%bxy`，gsub 替换串支持 `%0`-`%9` / `%%`。函数/表替换返回 `nil`/`false` 时保留原匹配；非法模式直接报错（可被 `pcall` 捕获），而不是静默返回不匹配。它**不是** POSIX/ECMAScript 正则：没有分支交替，转义用 `%` 而非 `\`。

---

## OS（系统接口）

**文件：** `os/native_os.h` · **注册：** `RegisterOsLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `os.clock()` | 0 | CPU 时间（秒） |
| `os.date([fmt, [time]])` | vararg | 格式化日期/时间；`"*t"` 返回表 `{year, month, day, hour, min, sec, wday, yday, isdst}` |
| `os.difftime(t2, t1)` | 2 | 两个时间戳之差 |
| `os.execute([cmd])` | vararg | 执行 shell 命令；返回 `(status_bool_or_nil, "exit"|"signal"|"error", code)` 三元组。Windows 上走 Boost.Nowide `system`，命令串按 UTF-8。 |
| `os.exit([code, [close]])` | vararg | 终止进程 |
| `os.getenv(name)` | 1 | 获取环境变量 |
| `os.remove(filename)` | 1 | 删除文件或空目录（Boost.Filesystem）；成功 `true`，否则 `nil` |
| `os.rename(old, new)` | 2 | 重命名/移动（Boost.Filesystem）；成功 `true`，否则 `nil` |
| `os.setlocale(locale, [cat])` | vararg | 设置/查询区域 |
| `os.time([table])` | vararg | 当前时间或从表构建时间戳 |
| `os.tmpname()` | 0 | 创建唯一空临时文件并返回路径（Boost.Filesystem） |
| `os.sleep(ms)` | 1 | 休眠毫秒（FakeLua 扩展；`os.sleep(1)` 是 1 毫秒） |
| `os.exists(path)` | 1 | 路径是否存在 |
| `os.isfile(path)` / `os.isdir(path)` | 1 | 普通文件 / 目录 |
| `os.filesize(path)` | 1 | 字节大小，失败 `nil` |
| `os.mtime(path)` | 1 | 最后修改时间（Unix 时间戳），失败 `nil` |
| `os.mkdir(path)` | 1 | 创建目录（含父目录） |
| `os.remove_all(path)` | 1 | 递归删除；返回删除条目数，失败 `nil` |
| `os.copy(from, to)` | 2 | 复制文件或目录树（可覆盖） |
| `os.listdir(path)` | 1 | 排序后的目录项（1-based 表），失败 `nil` |
| `os.getcwd()` / `os.chdir(path)` | 0/1 | 获取/设置工作目录 |
| `os.absolute(path)` / `os.canonical(path)` | 1 | 绝对路径 / 弱规范化路径 |
| `os.join(...)` | vararg | 拼接路径 |
| `os.dirname(path)` / `os.basename(path)` / `os.extension(path)` | 1 | 父目录、文件名、扩展名（含 `.`） |

---

## UTF-8

**文件：** `utf8/native_utf8.h` · **注册：** `RegisterUtf8LibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `utf8.char(...)` | vararg | 编码点转 UTF-8 字符串 |
| `utf8.codepoint(s, [i, [j]])` | vararg | 范围内的编码点 |
| `utf8.codes(s)` | 1 | 简化迭代器支持 |
| `utf8.len(s, [i, [j]])` | vararg | 字符数；非法字节返回 nil + 位置 |
| `utf8.offset(s, n, [i])` | vararg | 第 n 个字符的字节位置 |

**常量：** `utf8.charpattern`

---

## IO（文件 IO）

**文件：** `io/native_io.h` · **注册：** `RegisterIoLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `io.open(filename, [mode])` | vararg | 打开文件；返回文件对象或 nil, err, errno |
| `io.close([file])` | vararg | 关闭文件（默认刷新 stdout） |
| `io.read(...)` | vararg | 从 stdin 按格式读取 |
| `io.write(...)` | vararg | 写入 stdout |
| `io.flush()` | 0 | 刷新 stdout |
| `io.type(v)` | 1 | 返回 `"file"`、`"closed file"` 或 nil |
| `io.tmpfile()` | 0 | 创建临时文件 |
| `io.popen(cmd, [mode])` | vararg | 打开进程管道 |
| `io.input([file])` | vararg | 设置/获取默认输入文件 |
| `io.output([file])` | vararg | 设置/获取默认输出文件 |
| `io.lines([file, ...])` | vararg | 打开文件返回行迭代器 |
| `io.stdin` / `io.stdout` / `io.stderr` | 字段 | 标准流文件对象（不是函数；与 Lua 5.4 一致，调用 `io.stderr()` 会报错） |

Windows 上 `io.open` / `loadfile` / `dofile` / `os.getenv` / `os.tmpname` 以及 Boost.Filesystem 路径走 Boost.Nowide，Lua 字符串按 UTF-8。POSIX 不变。

**文件对象方法**（类型 `iofile`）：

| 方法 | 说明 |
|------|------|
| `file:read([format...])` | 按格式读取 |
| `file:write(...)` | 写入值，返回 self |
| `file:flush()` | 刷新缓冲区 |
| `file:close()` | 关闭文件 |
| `file:seek([whence, [offset]])` | 定位；返回位置 |
| `file:setvbuf(mode, [size])` | 设置缓冲（`"no"`、`"full"`、`"line"`） |
| `file:lines()` | 行迭代器闭包 |

---

## Net（TCP / UDP 网络）

**文件：** `net/native_net.h` · **注册：** `RegisterNetLibraryApi`

**配置表字段：** `ip`、`port`、`maxconn`、`backlog`、`nodelay`、`keepalive`、`framer`、`parser`、`fixed_len`、`ws_path`、`ws_host`、`ws_origin`

**帧协议：**

| 协议 | 说明 |
|------|------|
| `header4` / `header4_be` | 4 字节大端长度头（默认） |
| `header4_le` | 4 字节小端长度头 |
| `header2` / `header2_be` | 2 字节大端长度头 |
| `header2_le` | 2 字节小端长度头 |
| `line` | 换行符分隔，自动去除 |
| `fixed` | 固定长度（需 `fixed_len = N`） |
| `raw` | 原始透传 |
| `websocket` / `ws` | RFC 6455 WebSocket（文本帧，libevent） |

**自定义解析器：** `parser = "Package.func"`（Lua）或 `custom_parser_fn`/`custom_encoder_fn`（C++ `NetConfig`）

**WebSocket 额外配置：** `ws_path`（默认 `"/"`）、`ws_host`（客户端 Host，默认 `ip:port`）、`ws_origin`（可选）。TLS（`wss`）：`tls=true`，服务端 `cert`/`key`，客户端 `tls_verify`（默认 true）和可选 `tls_ca`。

| 函数/方法 | 说明 |
|------|------|
| `net.server(config)` | 创建 TCP 服务端 |
| `net.client(config)` | 创建 TCP 客户端 |
| `net.ws_server(config)` | 创建 WebSocket 服务端（等价于 `framer="websocket"`） |
| `net.ws_client(config)` | 创建 WebSocket 客户端 |
| `net.udp_server(config)` | 绑定 UDP（`ip`、`port`；`port=0` 为临时端口）。`send(data, ip, port)` |
| `net.udp_client(config)` | 已连接 UDP 客户端（`ip`/`port` 为对端）。`send(data)` |
| `obj:dispatch(func_name)` | 注册 Lua 回调函数名 |
| `obj:send(connid, data)` | 发送数据（服务端需指定 connid；客户端省略）。在回调上下文中调用时先入队，由本轮 tick 派发完后统一泵出；发送失败记 WARN 日志 |
| `obj:close()` | 关闭连接/服务端 |
| `obj:close_connection(connid)` | 关闭单个连接（仅服务端） |
| `obj:get_events()` | 事件历史 |
| `obj:get_last_data()` | 最近接收数据 |
| `obj:get_conn_count()` | 连接数 |
| `obj:get_recv_count()` | 收包数 |
| `obj:get_connid()` | 最近连接 ID（仅服务端） |
| `udp:get_port()` | 实际绑定的 UDP 端口 |
| `udp:get_peer()` | 最近数据报对端，返回 `ip, port` |

---

## HTTP

**文件：** `http/native_http.h` · **注册：** `RegisterHttpLibraryApi`

基于 libevent（`bufferevent`）的 HTTP/1.1 客户端和服务端，复用每个 State 一份的 libevent `event_base`。URL 用 Boost.URL 解析。`https://` 走 TLS（OpenSSL）；`http.get`/`http.post` 默认校验证书。完成回调由 `runtime.tick()` 驱动。

**`http.request` 配置：** `{method, url, headers, body, timeout_ms, version, tls_verify, tls_ca}`

**`http.server` 配置：** `{ip, port, backlog, timeout_ms, tls, cert, key}`（`port = 0` 绑定临时端口，读 `srv.port` 或 `srv:get_port()`）。`tls=true` 需要 PEM 的 `cert` 和 `key`。

| 函数/方法 | 说明 |
|------|------|
| `http.request(config, cb)` | 异步请求；回调 `function cb(req, err, resp)` |
| `http.get(url, cb)` | GET 快捷方式 |
| `http.post(url, body, cb)` | POST 快捷方式（`Content-Type: text/plain`） |
| `http.server(config)` | 监听，返回 server 对象 |
| `srv:dispatch(func_name)` | 请求回调 `function cb(typ, connid, req)`（`typ == "request"`）。返回响应表/字符串则立即回复。 |
| `srv:reply(connid, resp)` | 发送 `{status, reason, headers, body}`（或直接传 body 字符串） |
| `srv:get_port()` | 实际绑定的 TCP 端口 |
| `srv:close()` / `req:close()` | 关闭服务端或取消进行中的请求 |

`resp` / `req` 表字段：`status`、`reason`、`headers`、`body`；入站请求还有 `method`、`target`、`path`、`query`、`version`。

---

## URL

**文件：** `url/native_url.h` · **注册：** `RegisterUrlLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `url.parse(str)` | 1 | URI → `{scheme, user, password, host, port, path, query, params, fragment, href}` |
| `url.format(tbl)` | 1 | 表 → URL 字符串 |
| `url.encode(str)` | 1 | 百分号编码（unreserved 字符集） |
| `url.decode(str)` | 1 | 百分号解码（`+` 当空格） |
| `url.encode_query(tbl)` | 1 | 表 → `application/x-www-form-urlencoded` |
| `url.decode_query(str)` | 1 | 查询串 → 表 |

---

## Timer（定时器）

**文件：** `timer/native_timer.h` · **注册：** `RegisterTimerLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `timer.set(delay_ms, func_name)` | 2 | 一次性定时器；返回 `timer_id` |
| `timer.del(timer_id)` | 1 | 删除待触发定时器 |
| `timer.set_heartbeat(interval_ms, func_name)` | 2 | 周期心跳；自动重调度，覆盖前一个 |
| `timer.register_obj_methods(obj)` | 1 | 在 NativeObject 上注册 `get_int`/`set_int`/`add_int` 共享状态 |

**回调签名：** `function cb(type, timer_id)`，其中 `type == "timer"`

---

## Runtime（统一事件泵）

**文件：** `runtime/native_runtime.h` · **注册：** `RegisterRuntimeLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `runtime.tick()` | 0 | 驱动当前 State 上所有需要周期推进的 native 模块 |

脚本只需要这一个泵：它按固定顺序调 `timer::TickAll`、`net::TickAll`、`http::TickAll`、
`mysql::TickAll`、`redis::TickAll`，
和 `FakeluaDeleteState` 里给各模块分发 `OnStateDeleted` 是同一个路子。每个模块遍历自己那份
per-State 对象列表，所以 server/client、连接和连接池都不再有各自的 `tick()` 方法，在主循环里
调用本函数即可。

定时器放最前，让本轮到期的回调能赶上后面的 IO 派发。mysql 内部先池后连接，这样脚本这一轮
取连接之前，心跳和重连已经推进过了。

**泵序与回调时序（重要）：** 顺序固定为 timer → net → http → mysql → redis。各模块的 Lua 回调
都在 tick 内同步执行，因此：

- **回调里发起的 IO 最早在下一轮 tick 才有结果**。net 回调里发起的 mysql query，最早要等下一帧
  才可能派发结果；不要写"回调里发查询并同步等结果"的代码。
- mysql 同一连接上飞行中再次 `conn:query` 会**排队**（而不是报错），连接回到 Ready 后由后续
  tick 自动启动；每轮 tick 至多启动一条排队的 query。

**回调上下文（C++ → Lua）允许/禁止的操作：**

net 的 on_event、mysql/http/redis 的结果回调都运行在受限的派发上下文中。派发入口用
`IoContext::DispatchScope` 把 `InDispatch()` 加一（net 的 DrainEventsWith、mysql 的结果/连接回调、
http 的 `CallNamed`、redis 的结果回调）。这是 State 上的一个整数深度，Linux / macOS / Windows
行为相同。`send` 看到仍在派发中就入队，本轮 tick 在 scope 结束后统一泵出。规则如下：

| 操作 | 是否支持 | 说明 |
|------|---------|------|
| 改"运行时创建的 table"的字段 | ✅ | 回调里新建的 table 挂到长生命周期 table 上是可靠模式 |
| `send` / mysql `query` 等 IO | ✅ | send 会在派发结束后由 tick 统一泵出；query 异步排队 |
| 给文件级 `local` 表的**字段**赋值 | ❌ | 文件级表在 __fakelua_init 里创建时即打 CONST_FLAG（含嵌套），改内容会抛 "attempt to modify a const table" |
| 重绑定文件级数值 `local`（`x = ...`） | ❌ | 字面量初值的文件级数值 local 是常量，函数里再赋值是带行号的编译期错误。`local x = func()` 不能做 C 静态初值：声明先写成 `local x = nil`，加载 so 时由 `__fakelua_init` 赋值一次 |

---

## Event（事件系统）

**文件：** `event/native_event.h` · **注册：** `RegisterEventLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `event.on(event_name, func_name)` | 2 | 订阅处理器 |
| `event.once(event_name, func_name)` | 2 | 订阅一次性（触发后自动移除） |
| `event.off(event_name, func_name)` | 2 | 取消订阅 |
| `event.emit(event_name, ...)` | vararg | 触发事件；最多 4 个参数转发给处理器 |
| `event.clear(event_name)` | 1 | 移除事件的所有处理器 |
| `event.clear_all()` | 0 | 移除所有事件的所有处理器 |

> 可重入安全：`emit` 在迭代前快照处理器列表。

---

## Random（随机数）

**文件：** `random/native_random.h` · **注册：** `RegisterRandomLibraryApi`

PCG-32 算法：64-bit 状态，32-bit 输出，周期 2^64。每个 `random.new(seed)` 创建独立的 RNG 流，由 NativeObject 支撑。不同种子产生不同序列；相同种子产生相同序列。状态序列化为 hex 字符串，避免 32-bit 截断。

| 函数 | 参数 | 说明 |
|------|------|------|
| `random.new(seed)` | 1 | 用给定 seed（整数）创建 RNG 实例 |
| `rng:int(min, max)` | 2 | [min, max] 均匀整数（含端点） |
| `rng:float(min, max)` | 2 | [min, max) 均匀浮点数 |
| `rng:dice(count, sides)` | 2 | `count` 个骰子的总和，每个 [1, sides] |
| `rng:chance(prob)` | 1 | 以概率 `prob`（0.0–1.0）返回 `true` |
| `rng:weighted(weights)` | 1 | 从权重表选取 1-based 下标；零权重项不会被选中 |
| `rng:get_state()` | 0 | 获取 64-bit 内部状态，返回 hex 字符串（如 `"0x1234567890ABCDEF"`） |
| `rng:set_state(hex_str)` | 1 | 从 hex 字符串恢复 64-bit 内部状态 |

> **多流独立：** 为不同系统创建独立 RNG 实例（如战斗 RNG、掉落 RNG、事件 RNG）。使用单一全局 RNG 会导致跨系统关联——消耗一个系统的随机数会改变所有其他系统的序列。

> **存档/读档：** 使用 `get_state()` / `set_state()` 配合 hex 字符串进行序列化。hex 字符串是 JSON 安全的，且完整保留 64-bit 状态无精度损失。

---

## Container（容器）

**文件：** `container/native_container.h` · **注册：** `RegisterContainerLibraryApi`

基于 Boost.Container、存在 NativeObject（C++ 堆）上的结构。它们在 arena reset 之后仍然有效，同位置的 Lua table 则不会。键/值只接受 `nil` / 布尔 / 数字 / 字符串（序列/map 的值还可以是另一个 NativeObject）。普通 Lua table 和函数会拒绝。map/set 键序：nil < bool < int < float < string，再按值比较。整数值的 float 按 int 存。

| 函数 | 参数 | 说明 |
|------|------|------|
| `container.deque()` | 0 | 双端队列（`boost::container::deque`） |
| `d:push_back(v)` / `d:push_front(v)` | 1 | 尾/头插入 |
| `d:pop_back()` / `d:pop_front()` | 0 | 弹出并返回；空则 `nil` |
| `d:front()` / `d:back()` | 0 | 查看两端；空则 `nil` |
| `d:at(i)` | 1 | 1-based 读取；越界 `nil` |
| `d:set(i, v)` | 2 | 1-based 覆盖；越界报错 |
| `d:to_table()` | 0 | 拷成 1-based Lua 数组 |
| `container.vector()` | 0 | 向量（`boost::container::vector`）；只从尾部插入 |
| `v:push_back(v)` / `v:pop_back()` | 1/0 | 追加 / 弹出末尾（空则 `nil`） |
| `v:front()` / `v:back()` / `v:at(i)` / `v:set(i, v)` / `v:to_table()` | | 与 deque 相同的 1-based 下标 |
| `container.small_vector()` | 0 | 同 vector，前 8 个元素走内联存储（`boost::container::small_vector`） |
| `container.list()` | 0 | 双向链表（`boost::container::list`）；`at`/`set` 为 O(n) |
| `l:push_front(v)` / `l:pop_front()` | 1/0 | 头插/头删，其余与 vector 的尾部方法相同 |
| `container.map()` | 0 | 有序映射（`boost::container::flat_map`） |
| `m:set(k, v)` / `m:get(k)` / `m:has(k)` / `m:erase(k)` | 1-2 | 写入、读取（缺失为 `nil`）、是否存在、删除（bool） |
| `m:keys()` / `m:to_table()` | 0 | 有序键数组，或键值 Lua 表 |
| `container.set()` | 0 | 有序去重集合（`boost::container::flat_set`） |
| `s:insert(v)` / `s:has(v)` / `s:erase(v)` | 1 | 插入（是否新元素）、是否存在、删除（bool） |
| `s:values()` | 0 | 有序值，1-based Lua 数组 |
| `*:size()` / `*:empty()` / `*:clear()` / `*:close()` | 0 | 共用：长度、是否空、清空、销毁 |

---

## Compress（压缩）

**文件：** `compress/native_compress.h` · **注册：** `RegisterCompressLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `compress.lz4_compress(data)` | 1 | LZ4 frame 压缩（内嵌原始大小） |
| `compress.lz4_decompress(data)` | 1 | LZ4 解压 |
| `compress.zlib_compress(data, [level])` | 1-2 | zlib deflate，级别 1-9，默认 6 |
| `compress.zlib_decompress(data)` | 1 | zlib inflate |
| `compress.gzip_compress(data, [level])` | 1-2 | gzip 压缩，级别 1-9，默认 6 |
| `compress.gzip_decompress(data)` | 1 | gzip 解压 |
| `compress.zstd_compress(data, [level])` | 1-2 | Zstandard，级别 1-22，默认 3 |
| `compress.zstd_decompress(data)` | 1 | Zstandard 解压 |

---

## Crypto（加解密）

**文件：** `crypto/native_crypto.h` · **注册：** `RegisterCryptoLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `crypto.md5(data)` | 1 | MD5 哈希 → hex 字符串 |
| `crypto.sha1(data)` | 1 | SHA-1 哈希 → hex 字符串 |
| `crypto.sha256(data)` | 1 | SHA-256 哈希 → hex 字符串 |
| `crypto.hex_encode(data)` | 1 | 二进制 → hex 字符串（小写，Boost.Algorithm） |
| `crypto.hex_decode(hex)` | 1 | hex → 二进制（Boost.Algorithm `unhex`） |
| `crypto.base64_encode(data)` | 1 | 二进制 → base64（RFC 4648） |
| `crypto.base64_decode(data)` | 1 | base64 → 二进制 |
| `crypto.uuid()` | 0 | RFC 4122 v4 UUID 字符串 |
| `crypto.crc32(data)` | 1 | CRC-32/ISO-HDLC（PKZIP）→ 无符号 32 位整数 |
| `crypto.xxhash(data)` | 1 | xxHash-64 → 16 位小写 hex（Boost.Hash2；非密码哈希）。MD5/SHA 仍走 OpenSSL。 |
| `crypto.aes_encrypt_ecb(data, key)` | 2 | AES-128-ECB 加密（数据 16 字节对齐） |
| `crypto.aes_decrypt_ecb(data, key)` | 2 | AES-128-ECB 解密 |
| `crypto.aes_encrypt_cbc(data, key, iv)` | 3 | AES-128-CBC 加密（PKCS#7 填充） |
| `crypto.aes_decrypt_cbc(data, key, iv)` | 3 | AES-128-CBC 解密 |
| `crypto.aes_encrypt_ctr(data, key, iv)` | 3 | AES-128-CTR 加密（流模式，无填充） |
| `crypto.aes_decrypt_ctr(data, key, iv)` | 3 | AES-128-CTR 解密 |
| `crypto.rc4(key, data)` | 2 | RC4 流密码（加密 = 解密） |
| `crypto.blowfish_encrypt(key, data)` | 2 | Blowfish ECB 加密 |
| `crypto.blowfish_decrypt(key, data)` | 2 | Blowfish ECB 解密 |
| `crypto.des_encrypt(key, data)` | 2 | DES ECB 加密（key ≥ 8 字节） |
| `crypto.des_decrypt(key, data)` | 2 | DES ECB 解密 |
| `crypto.triple_des_encrypt(key, data)` | 2 | 3DES ECB 加密（key ≥ 24 字节） |
| `crypto.triple_des_decrypt(key, data)` | 2 | 3DES ECB 解密 |

---

## CSV

**文件：** `csv/native_csv.h` · **注册：** `RegisterCsvLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `csv.decode(str, [sep])` | 1-2 | 解析 CSV 为行表；自动转换数字字段；默认分隔符 `,` |
| `csv.encode(rows, [sep])` | 1-2 | 编码行表为 CSV；自动引号特殊字段；默认分隔符 `,` |

---

## JSON

**文件：** `json/native_json.h` · **注册：** `RegisterJsonLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `json.encode(value)` | 1 | Lua 值 → JSON 字符串；连续整数键 1..N → 数组，**空 table 编码为 `[]`**；浮点数用 `%.17g` |
| `json.encode_array(value)` | 1 | 严格数组编码：顶层必须是数组形 table（空 table → `[]`；非空要求 key 为从 1 起的连续整数），否则抛错 |
| `json.decode(str)` | 1 | JSON 字符串 → Lua 值；`null` → `nil` |

> **空 table 的歧义：** Lua 无法区分"空数组"与"空对象"。`json.encode` 按纯数组启发式把空
> table 编码为 `[]`；需要与客户端协议严格对齐时用 `json.encode_array`（要求数组形，否则报错）。
>
> **破坏性变更：** `json.encode({})` 从产出 `{}` 改为产出 `[]`。依赖空对象的调用方要改成带字符串键的表，
> 或在客户端同时接受空数组和空对象。明确要数组时用 `json.encode_array`。

---

## YAML

**文件：** `yaml/native_yaml.h` · **注册：** `RegisterYamlLibraryApi`

基于 [yaml-cpp](https://github.com/jbeder/yaml-cpp) 实现。类型自动推断：整数、浮点、布尔（`true/false/yes/no/on/off` 及其大小写变体）、`null`、字符串、数组（序列）、表（映射）。

| 函数 | 参数 | 说明 |
|------|------|------|
| `yaml.decode(str)` | 1 | YAML 字符串 → Lua 值 |
| `yaml.encode(value)` | 1 | Lua 值 → YAML 字符串 |

---

## TOML

**文件：** `toml/native_toml.h` · **注册：** `RegisterTomlLibraryApi`

基于 [toml++](https://github.com/marzer/tomlplusplus) 实现（header-only，C++17）。完整支持 TOML 类型：字符串、整数、浮点、布尔、日期/时间、数组、表。

| 函数 | 参数 | 说明 |
|------|------|------|
| `toml.decode(str)` | 1 | TOML 字符串 → Lua 值 |
| `toml.encode(value)` | 1 | Lua 值 → TOML 字符串（顶层需为表） |

---

## XML

**文件：** `xml/native_xml.h` · **注册：** `RegisterXmlLibraryApi`

基于 [pugixml](https://github.com/zeux/pugixml) 实现。

**解码约定：**
- 元素节点 → 表
- 属性 → `table["_attr_属性名"] = 值`
- 文本内容 → `table["_text"] = 值`
- 子元素按标签名分组，同名多个兄弟 → 数组
- 纯文本节点 → 直接返回字符串

| 函数 | 参数 | 说明 |
|------|------|------|
| `xml.decode(str)` | 1 | XML 字符串 → Lua 值（根元素表） |
| `xml.encode(value)` | 1 | Lua 值 → XML 字符串 |

---

## INI

**文件：** `ini/native_ini.h` · **注册：** `RegisterIniLibraryApi`

基于 [inih](https://github.com/benhoyt/inih) 实现（纯 C 单文件）。

**结构：** `ini.decode` 返回 `table[section][key] = value`。值自动推断数字/布尔/字符串。`ini.encode` 将顶层每个子表视为一个 `[section]`。

| 函数 | 参数 | 说明 |
|------|------|------|
| `ini.decode(str)` | 1 | INI 字符串 → Lua 值 |
| `ini.encode(value)` | 1 | Lua 值 → INI 字符串（顶层需为表，每个子表为一个 section） |

---

## MySQL

**文件：** `mysql/native_mysql.h`、`mysql/native_mysql_pool.h` · **注册：** `RegisterMysqlLibraryApi`、`RegisterMysqlPoolApi`

**`mysql.connect` 配置：** `{host, port, user, password, db, timeout_ms, ssl, ssl_ca}`

**`mysql_pool.create` 配置：** `{host, port, user, password, db, pool_size, timeout_ms, heartbeat_ms, max_retries, ssl, ssl_ca}`

`ssl`：省略/`false`/`"disable"` 保持明文（默认）。`true`/`"require"` 强制 TLS。`"enable"` 在服务器支持时使用 TLS。可选 `ssl_ca` PEM 会校验证书。

**回调参数：** 所有异步回调 `cb` 只接受**包内全局函数名**（字符串，如 `"on_result"` 或
`"DB.on_result"`），**不支持内联闭包**。fakelua 没有 GC：运行期值在临时 arena 上，顶层
`Call` 会 `Reset` 这块内存，无法安全地跨 tick 持有闭包裸指针。需要上下文时在函数名后面追加
**绑定参数**（纯数据）：`conn:query(sql, "on_result", tag, ctx_table)`。绑定参数在登记当下被
序列化成独立字节串暂存（与 `serialize.encode` 同一 wire 格式），跨任意次 `Reset` 不丢；
结果回来时在派发帧内反序列化，追加在固定参数之后调用。字节串随 query 完成/连接销毁释放，
内存只与在途 query 数相关，不占用 const arena。

- 绑定参数支持 nil/boolean/number/string 及其嵌套表（不可有环）；闭包、native 对象等
  不可序列化类型出现在任意嵌套位置都会直接报 "bad argument"，不会静默丢字段。
- 绑定参数是**登记时刻的值快照**（按值复制），登记之后调用方再改原表，回调看不到；
  需要跨帧共享的可变状态请挂在连接对象字段上（如 `conn.query_done`）。
- 回调在**发起调用的同一引擎**里执行（TCC/GCC/解释器各自闭环），不固定派发到 TCC。
- `pool:with(fn)` 的 fn 是**同帧同步调用**、不跨 tick 暂存，因此仍然支持内联闭包。

**回调契约：** `conn:query` 一旦被调用，其回调**恰好被调用一次**——连接未就绪（握手中/重连中/
上一条 query 仍在飞行）时 query 排队，连接可用后自动执行；连接已关闭或进入错误终态时，回调会
收到错误字符串。所有回调由 `runtime.tick()` 驱动。

| 函数/方法 | 说明 |
|------|------|
| `mysql.connect(config, cb, ...)` | 异步连接；回调 `cb(conn, err, success, ...)`；`...` 为绑定参数，追加在固定参数后 |
| `mysql_pool.create(config)` | 创建连接池 |
| `conn:query(sql, cb, ...)` | 异步查询；回调 `cb(conn, err, result, ...)`；`...` 为绑定参数 |
| `conn:stmt_prepare(sql, cb, ...)` | 预处理语句；回调 `cb(conn, err, stmt_id, ...)` |
| `conn:stmt_execute(id, params, cb, ...)` | 执行预处理语句；绑定参数从第 4 个参数起 |
| `conn:stmt_close(id)` | 关闭预处理语句 |
| `conn:close()` | 关闭连接 |
| `pool:acquire()` | 从池获取连接（无可用连接返回 nil） |
| `pool:release(conn)` | 归还连接到池 |
| `pool:with(fn)` | 租约式用法：取一条连接传给 `fn(conn)`，fn 返回（或抛错）后自动归还，返回 fn 的返回值。避免"忘 release / 回调不触发导致连接永不归还" |
| `pool:close()` | 关闭连接池 |
| `pool:stats()` | 返回 `{total, healthy}` |

**结果表布局（SELECT）：** `result[1] = true`；`result[2]` 为列信息表（每项 `{[1]=列名, [2]=MySQL 类型码}`）；
`result[3]` 为行表，每行按列位置（1 起）索引。

**结果表布局（INSERT/UPDATE/DELETE/DDL）：** `result[1] = false`；`result[4] = affected_rows`；
`result[5] = last_insert_id`；`result[6] = info`。

**行值类型：** 按列类型转换——整数列（TINY/SHORT/LONG/LONGLONG/INT24/YEAR）返回 number（整数），
浮点/小数列（FLOAT/DOUBLE/DECIMAL/NEWDECIMAL）返回 number（浮点），其余列（字符串/日期/BLOB 等）
返回 string，NULL 返回 nil。布尔语义的 `TINYINT(1)` 返回数字（0/1），需要自行换算。

> **DECIMAL / NEWDECIMAL 精度：** 这两类列转成 IEEE 754 `double`，大约 15–16 位有效十进制数字。
> `DECIMAL(18,6)` 这类高精度定义可能丢掉末尾 1–2 位，不适合作为金额的唯一表示。
> 需要精确小数时在 SQL 里 `CAST(price AS CHAR)`，在 Lua 里按字符串处理。

```lua
-- 租约式用法：fn 是同帧同步调用，仍可用内联闭包；fn 返回后连接自动归还，抛错也不泄漏
local ok = pool:with(function(c)
    -- query 是异步的：结果在之后的 runtime.tick() 里通过【具名回调】到达。
    -- 绑定参数（这里的 "kick"）登记时序列化暂存，派发时追加在 result 之后。
    c:query("UPDATE user SET online = 0 WHERE last_login < 100", "on_user_offline", "kick")
    return true
end)

function on_user_offline(conn, err, result, tag)
    -- tag == "kick"，是登记 query 时传入的绑定参数快照
    if err then print("query failed:", err, tag) end
end
```

---

## Redis

**文件：** `redis/native_redis.h` · **注册：** `RegisterRedisLibraryApi`

基于 hiredis（libevent 适配器，复用每个 State 的 `event_base`）的异步客户端。关闭重连和健康检查，连接失败只回调一次。由 `runtime.tick()` 驱动。

**`redis.connect` 配置：** `{host, port, user, password, db, timeout_ms}`

| 函数/方法 | 说明 |
|------|------|
| `redis.connect(config, cb)` | 异步连接；回调 `function cb(conn, err, success)` |
| `conn:command(argv, cb)` | 执行命令；`argv` 为 1 起始字符串数组，回调 `function cb(conn, err, result)` |
| `conn:close()` | 关闭连接 |

连接时不发送 `HELLO 3`，因此 Redis 4+ 可用；配置了 `password` / `db` 时会发 AUTH/SELECT。数组变成 Lua 数组，RESP3 map 变成表，字符串保持字符串。可选执行 `HELLO 3` 后，`HGETALL` 为 map。

> **不支持 Pub/Sub**：`command()` 是一次性 RPC 通道（每条命令对应一次回调），无法承接订阅后的持续推送；`SUBSCRIBE`/`PSUBSCRIBE`/`UNSUBSCRIBE`/`PUNSUBSCRIBE`/`SSUBSCRIBE`/`SUNSUBSCRIBE` 会直接报错。需要消息推送请用拉模式（如 `LPUSH`+`LRANGE`、`ZADD`+`ZREVRANGE`）。

---

## SQLite

**文件：** `sqlite/native_sqlite.h` · **注册：** `RegisterSqliteLibraryApi`

| 函数/方法 | 说明 |
|------|------|
| `sqlite.open(filename)` | 打开/创建数据库，返回 db 对象 |
| `db:exec(sql)` | 执行 SQL；SELECT 返回行表，非 SELECT 返回 nil |
| `db:prepare(sql)` | 返回预处理语句对象 |
| `db:last_insert_rowid()` | 最近插入 rowid |
| `db:changes()` | 最近语句影响的行数 |
| `db:close()` | 关闭数据库 |
| `stmt:bind(...)` | 绑定参数（nil/int/float/string/bool） |
| `stmt:step()` | 执行一步；返回行表或 nil |
| `stmt:reset()` | 重置以重新执行 |
| `stmt:columns()` | 列名表 |
| `stmt:close()` | 销毁语句 |

> 所有操作均为同步，基于 SQLite3 amalgamation 源码。

---

## Process（子进程）

**文件：** `process/native_process.h` · **注册：** `RegisterProcessLibraryApi`

底层使用 POSIX `fork`/`execve`/`waitpid`（Windows 上为 Win32 `CreateProcessW`）。**不**替换 `os.execute`（后者仍返回 Lua 的 `(status, how, code)` 三元组）。

| 函数 | 参数 | 说明 |
|------|------|------|
| `process.run(argv [, opts])` | 1-2 | 以 `argv[1]` 为可执行文件、其余为参数。返回 `stdout, stderr, exit_code`。`opts`：`{stdin, cwd, env, timeout_ms}` |

`env` 是 string→string 表，合并进当前环境。`timeout_ms` 超时会杀掉子进程（非 0 退出码）。找不到可执行文件会抛错。

---

## Serialize（序列化）

**文件：** `serialize/native_serialize.h` · **注册：** `RegisterSerializeLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `serialize.encode(value)` | 1 | Lua 值 → 紧凑二进制 wire 格式 |
| `serialize.decode(data)` | 1 | 紧凑二进制 wire 格式 → Lua 值 |
| `serialize.text_encode(value)` | 1 | Lua 值 → Boost.Serialization 文本归档 |
| `serialize.text_decode(data)` | 1 | 文本归档 → Lua 值 |
| `serialize.xml_encode(value)` | 1 | Lua 值 → Boost.Serialization XML 归档 |
| `serialize.xml_decode(data)` | 1 | XML 归档 → Lua 值 |

**编码方式：** `encode`/`decode` 使用整数 zigzag + varint，浮点数小端 8 字节 memcpy，字符串去重（相同字符串第二次起存 varint 引用 ID），递归表序列化。`text_*` / `xml_*` 走 Boost.Serialization 归档（可读，与紧凑 wire 不互通）。

**支持类型：** `nil`、boolean、integer、float（二进制安全）、string（二进制安全）、table（嵌套）。表中不支持的类型会被跳过；顶层不支持的类型报错。

---

## Protobuf

**文件：** `protobuf/native_protobuf.h` · **注册：** `RegisterProtobufLibraryApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `protobuf.load(proto_text)` | 1 | 解析 proto3 文本，注册所有 message/enum |
| `protobuf.encode(name, table)` | 2 | Lua 表 → protobuf 二进制 |
| `protobuf.decode(name, data)` | 2 | protobuf 二进制 → Lua 表 |
| `protobuf.types()` | 0 | 已注册的 message 名称 |
| `protobuf.fields(name)` | 1 | 字段信息 `{name, number, type, type_name, label}` |

**支持的 proto3 特性：** message（嵌套）、enum、map\<K,V\>、oneof、repeated（默认 packed）、optional（显式存在）、全部 18 种标量类型、import（多文件）。

**Wire 格式：** tag = field_number << 3 | wire_type；整数 varint（sint 用 zigzag）；浮点数小端 memcpy；字符串/字节/消息长度前缀；packed repeated 标量默认。

---

## Log（日志）

**文件：** `log/native_log.h` · **注册：** `RegisterLogLibraryApi`

每 `State` 独立配置的结构化日志，脚本侧统一 tag 为 `"script"`。多个参数按制表符拼接（与 `print` 风格一致）。日志级别对应 `LogLevel`：`0` Trace、`1` Debug、`2` Info、`3` Warn、`4` Error、`5` Critical。

| 函数 | 参数 | 说明 |
|------|------|------|
| `log.trace(msg, ...)` | vararg（≥1） | 输出 Trace 级别日志 |
| `log.debug(msg, ...)` | vararg（≥1） | 输出 Debug 级别日志 |
| `log.info(msg, ...)` | vararg（≥1） | 输出 Info 级别日志 |
| `log.warn(msg, ...)` | vararg（≥1） | 输出 Warn 级别日志 |
| `log.error(msg, ...)` | vararg（≥1） | 输出 Error 级别日志 |
| `log.critical(msg, ...)` | vararg（≥1） | 输出 Critical 级别日志 |
| `log.set_level(level)` | 1 | 设置当前 `State` 最低日志级别（整数 `0`–`5`） |
| `log.set_file(path)` | 1 | 设置当前 `State` 轮转日志文件路径（空串表示关闭文件输出，仅控制台） |

---

## NativeObject（Lua 侧 API）

**文件：** `object/native_object.h` · **注册：** `RegisterNativeObjectApi`

| 函数 | 参数 | 说明 |
|------|------|------|
| `new_native_group()` | 0 | 创建组 arena，返回 `group_id` |
| `new_native_obj(group_id, type, id)` | 3 | 在组内创建对象 |
| `get_native_obj(type, id)` | 2 | 按 type+id 查找对象 |
| `del_native_group(group_id)` | 1 | 销毁组内所有对象，返回数量 |
| `new_global_obj(key, type)` | 2 | 创建全局对象（字符串键索引） |
| `get_global_obj(key)` | 1 | 查找全局对象 |
| `del_global_obj(key)` | 1 | 销毁全局对象 |

**NativeObject C++ API**（宿主侧绑定）：

| 方法 | 说明 |
|------|------|
| `RegisterMethod(name, lambda)` | 绑定 C++ 函数为 Lua 可调用方法 |
| `GetInt/SetInt/GetFloat/SetFloat/GetBool/SetBool/GetString/SetString` | 属性访问器 |
| `GetGroup/GetType/GetId` | 标识访问器 |
| `DestroyGroup(group_id)` | 批量销毁组内所有对象 |
| `SetFinalizer(fn)` | 设置清理回调 |

---

## 共享工具

**文件：** `native_common.h`

| 函数 | 说明 |
|------|------|
| `ThrowBadArgument(argno, fname, expected)` | 抛出标准化 "bad argument" 错误 |
| `CheckNumberArg(a, argno, fname)` | 拒绝非数字参数 |
| `CheckIntegerArg(a, argno, fname)` | Lua 5.4 对齐的整数检查；Int 通过，Float 必须无损整数 |
| `CheckStringArg(a, argno, fname)` | 拒绝非字符串参数 |
| `MakeIteratorClosure(state, fn, iter_state)` | 构造迭代器闭包用于 `pairs`/`ipairs`/`gmatch`/`file:lines` |
