## 0.10.3 — Windows：`rename()` 覆盖目标文件

Windows CI（`windows-x64 (MSVC)`）上 47 个 ctest 里 46 个通过，只有 `cli_sec_session` 失败。
原因不在测试：`js_rename()` 在 Windows 上直接调用 MSVC 的 `rename()`，而它在**目标已存在**时
失败（POSIX 的 `rename()` 与 PHP 的 `rename()` 都是原子替换）。会话持久化每次写入都是
`写临时文件 → rename(tmp, 会话文件)`：Windows 上第一次 `session_write_close()` 成功，
**此后每一次都失败**——返回 `false`，旧会话文件原样留着，临时文件被删掉。也就是说，Windows 上
会话数据只能写一次，之后永远不更新，而且不报错。

### 修

- `src/core/jhp_std_fs.c`：`_WIN32` 下 `js_rename()` 改用
  `MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING)`，与 POSIX/PHP 的覆盖语义对齐；
  替换目录仍不支持（MoveFileEx 不能做）。POSIX 分支仍是 `rename()`，行为不变。
  PHP 层的 `rename()` 与会话写入同时受益。
- `tests/cases/sec_session.jhp`：每条断言带名字，失败时输出
  `sec_session FAIL: <名字,…>`，不在本机运行的平台（Windows CI）也能从日志直接定位；
  保留“重写后仍是 0600”的断言，它现在也间接验证了覆盖写入。
- 版本号 0.10.3（`JHP_VERSION`）。`JHP_API_VERSION`（20261226u）与 `JHP_MODULE_ABI` 未变，
  扩展无需重编。

### 测试

Linux Release 47/47、ASan/UBSan 47/47。Windows 结果以随后一次 job 日志为准。

---

## 0.10.2 — 基于 0.10.0-fixed 的修正

基线是 0.10.0 的安全补丁（即 `0.10.0-fixed`）。这一版只做两件事：把 0.10.1 里经复核成立的
改进挑过来，再修掉基线上遗留的问题。**0.10.1 把 `random_bytes()` 改成 `Uint8Array` 的方案不采纳**
（理由见下）。

### 从 0.10.1 挑过来的改进

- **HTTP 客户端请求头校验**：`method` 必须是 RFC 7230 token；头块逐行校验（禁空行、obs-fold、
  裸 LF、非头行）；`httpFetch()` 第 3 个参数接受 `{"Name":"value"}` 对象并由运行时拼装
  （名字非 token / 值带 CR/LF 直接 `TypeError`）；`Host:` 在非 80 端口带 `:port`；
  `extra_owned` 标志补上重定向路径上的释放遗漏。用例：`cli_sec_http`。
- **`J.writeFile(path, data, mode)`**：新增 `jhp_write_file_mode()`（`open(..., O_CREAT, mode)`
  + `fchmod`），会话与上传的临时文件都以 0600 直接创建，没有“先按 umask 落盘再 chmod”的窗口。
- **`randomHex()` 去掉 256 字节上限**：改为动态分配（上限 1 MiB），请求长随机串不再被静默截断。
- **Windows `BCryptGenRandom` 分块**：超过 64 KiB 的请求按 64 KiB 分块取熵。
- **QuickJS tarball 校验 SHA-256**：`tools/fetch_quickjs.py` 钉了 `v0.19.0` 的归档哈希，缓存复用
  也要过校验；可用 `-DJHP_QUICKJS_SHA256=<hex>` 覆盖、`none` 跳过。默认仍然钉版本
  （`-DJHP_QUICKJS_VERSION=latest` 才跟上游），构建是可复现的。

### 修

- **`password_hash()` 对未知算法静默降级**（高）：原来 `password_hash($pw, "bcrypt")` 照样吐一个
  `$jhp2$pbkdf2-sha256$…`，调用方以为拿到的是 bcrypt。现在只认 `PASSWORD_DEFAULT`/`PASSWORD_JHP`/
  `"jhp-pbkdf2-sha256"`，其余返回 `false`；`password_needs_rehash()` 对未知算法返回 `true`。
  用例：`cli_sec_password`。
- **`random_bytes()` 逐字符系统调用**：原来的拒绝采样每个字节要 `J.randomHex(1)` 一次，n 字节就是
  约 2.7n 次调用。改为按批读字节再拒绝采样（`v < 94` 才接受）：分布不变，调用次数降两个数量级；
  语义与文档不变（94 个可打印字符 = 6.55 bit/字节）。
- **会话写入的 0644 窗口**：先 `writeFile` 再 `chmod(0600)` 之间文件是 umask 权限。现在
  `J.writeFile(tmp, data, 384)` 创建即 0600，临时名 12 位 CSPRNG hex（不再用 pid 后缀）。
  用例：`cli_sec_session`。
- 版本号：`JHP_VERSION` 0.10.2；`JHP_API_VERSION` 20261226u（新增 `jhp_write_file_mode()` 属 API
  增量）；`JHP_MODULE_ABI` 未变（20261223u），既有扩展不用重编。

### 不采纳 0.10.1 的部分（及原因）

- **`random_bytes()` 改返回 `Uint8Array`**：0.10.1 只给 `strlen()`/`bin2hex()` 加了
  `ArrayBuffer.isView` 分支，`base64_encode()`、`md5()`、`sha1()`、`hash()`、`hash_hmac()`、
  `crc32()`、`urlencode()` 等仍对 typed array 走 `String()`，拿到的是 `"160,68,17,37"` 这种逗号串
  ——静默算错，`base64_decode()` 也还原不回来。本版保持返回字符串（全库自洽），满熵需求用
  `randomHex(n)`。
- **`hex2bin()` 遇非 UTF-8 字节返回 U+FFFD**：不报错地损坏数据；本版保留基线的“返回 `false`”
  （与 `docs/COMPAT.md` 一致）。
- **`jhp_random_bytes()` 去掉 `getrandom()` 兜底与 `O_CLOEXEC`**、**`ext/mail/mail.c` 忽略返回值**、
  **`jhp.doc_root` 不再拦截越界脚本**、**`session_id()` 去掉格式校验**、**构建默认跟最新版
  QuickJS**：这些是 0.10.1 的退步，本版均保留基线更严的做法。

### 测试

`ctest` 44 → 47：新增 `cli_sec_password`、`cli_sec_http`、`cli_sec_session`；基线的
`cgi_doc_root`/`cgi_doc_root_allow`/`cgi_header_injection`/`cli_security` 全部保留。Linux Release 47/47。

### 破坏性变更（相对 0.10.0-fixed）

- `password_hash()` 对未知 `$algo` 由“静默按 PBKDF2 算”改为返回 `false`；
- `randomHex(0)` / `randomHex(负值)` 返回 `""`（原来返回 16 字节的随机 hex）；
- 新增 API：`jhp_write_file_mode()`；`J.writeFile()` 接受第 3 个参数 `mode`。

---

## 0.10.0 — 安全与健壮性补丁（0.10.0-fixed）

源码复查后修复的问题（原 Windows CI 基线 40/40，新增 4 个回归用例；Linux Release 与
ASan/LSan 44/44 均验证）：

- **修（安全）：`header()` 同名覆盖绕过了 CRLF 校验。** `jhp_sapi_header()` 的替换分支直接复制
  value，未经过 `header_text_ok()`，重复设置同名头即可注入 `Set-Cookie` 等响应头。现在入口统一
  校验 name/value，覆盖分支同样受保护。用例：`cgi_header_injection`。
- **修（安全）：`password_hash()` 使用单次 SHA-256 且忽略 `opts.cost`。** 改为 PBKDF2-HMAC-SHA256
  （新增 `J.pbkdf2HmacSha256`，与 Python `hashlib` 标准向量对拍一致）：128 位随机盐、默认 120000
  次迭代、`opts.cost` 生效、`password_verify()` 常数时间比较，并兼容 `$5$`/`$6$` crypt 哈希。
  旧 `$jhp$` 弱哈希格式不再接受，需要重新哈希。
- **修（安全）：`random_int()` 使用 `Math.random()`。** 改为基于 CSPRNG 的无偏拒绝采样（BigInt）。
- **修（安全）：`jhp_random_bytes()` 在熵源失败时静默回退到未播种的 `rand()`。** 改为返回成功标志，
  POSIX 依次尝试 `/dev/urandom` 与 `getrandom()`，Windows 使用 `BCryptGenRandom`；失败即报错，
  所有调用方（会话 ID、上传临时名、MIME boundary）均检查返回值。
- **修（安全）：会话文件最终权限为 0644。** `session_write_close()` 的 chmod 被请求结束时
  `shutdown()` 的临时文件 rename 覆盖，导致落盘为默认 umask 权限。现在统一走
  “随机名临时文件 + chmod 0600 + rename”，并对 `session_id()` 做格式校验；默认会话目录为
  `<tmp>/jhp-sessions`，且指定的 `session.save_path` 不存在时自动创建。
- **修：`random_bytes(n)` 静默截断到 256 字节且结果非二进制安全。** 现在分块取 CSPRNG，返回恰好
  `n` 个可打印 ASCII 字符（UTF-8 文本模型下的安全折中）；`hex2bin()` 遇非法 UTF-8 字节按文档
  返回 `false`。
- **修（安全）：HTTP 客户端 `extra_headers` 未过滤 CRLF，且 `method != "GET"` 指针比较属未定义行为。**
  现在请求行/头部拒绝 CRLF，并改用独立的 `method_owned` 标志。
- **修（安全）：上传临时文件先写后 chmod 存在权限窗口。** POSIX 改为 `open(..., 0600)` 直接创建。
- **补：`jhp.doc_root` 此前只是死配置。** 现在 Web SAPI（CGI/FPM）拒绝文档根外的脚本（403）。
- **工程：QuickJS 默认固定到已验证的 v0.19.0**（`--version latest` 可跟随上游），构建可复现；
  清理 CMakeLists 错位注释。

## 0.10.0 — 去掉 PHP 语法层（破坏性）

**方向变了**：JHP 不再是“PHP 语法的模板引擎”，而是“**JavaScript 语法 + PHP 功能**”。
块里的代码一个字节都不改写，PHP 只出现在函数层。

### 编译器

- `src/core/jhp_compile.c` 从 3269 行削到 802 行：删掉 27 个改写函数（`->`、`foreach`、
  `array()`、替代语法、`echo`、`include` 内联、`compact`/`extract` 魔法、双引号插值、
  `$a[] =` 追加、魔术常量），只剩“切标签 + 文本转 `__jhp.write()` + 行映射 + 顶层函数名收集”；
- 编译产物不再包 IIFE：模板单元在全局作用域执行，顶层 `var`/`function` 跨文件可见
  （`header.jhp` 用调用方 `$title` 这种写法继续可用）；
- 删掉编译期 include 内联，组合一律走运行期调用；
- `include` 相关的 `cstate` 字段（`seq`/`included`/`nincluded`/`inc_cap`/`depth`）一并删除。

### 运行时

- 新增当前文件栈：`jhp_run_file()` 进入时 push、退出时 pop；`include_file()` 的相对路径按
  **正在执行的文件**解析，再退 `include_path`、主脚本目录（嵌套多深都一样）；
- 新增 `J.currentFile()` / `J.currentDir()`，prelude 暴露 `current_file()` / `current_dir()`；
- 修复 `js_include` 在“未显式传 from”时把内部字符串当 JS cstring 释放导致的
  heap-use-after-free（ASan 定位，`-c` + 绝对路径路径必现）。

### 函数库

- 删除 `str_replace()` / `str_ireplace()`：JS 有 `replaceAll()` / 正则；
- 删除 `compact()` / `extract()` / `get_defined_vars()` / `func_get_args()` / `func_num_args()` /
  `func_get_arg()` 与它们依赖的编译期魔法（JS 没有可枚举符号表，改用对象字面量、解构、剩余参数）；
- `include` / `include_once` / `require` / `require_once` 不再导出，改为
  `include_file()` / `include_file_once()`（`include` 本来就是 JS 保留字）；
- `mb_convert_case()` 接受常量名字符串（`"MB_CASE_TITLE"`），不再静默降级成大写。

### 测试

- 44 个 `ctest`：`php-syntax.jhp` → `js-syntax.jhp`（JS 字面量/`for…of`/模板字符串/类）、
  新增 `php-only.jhp`（`->` 必须 lint 失败）、`include_scope`（跨文件全局）、
  `include_nested`（子目录里再相对包含）、`error_page_escape`（源码里的标记必须转义）；
- conformance 239 条全部重写为两种语言都合法的表达式（`preg_*` 改单引号避免 `\d` 语义差），
  删除 4 条依赖 `func_get_*` 的用例；
- `tools/js-native-map.txt` 增加 8 条映射（`str_replace`/`str_ireplace`/`compact`/`extract`/
  `get_defined_vars`/`func_get_*`），`php_coverage.py --strict` 回到 **428/428 = 100%**。

### 文档

- README 重写（“是什么/不是什么”按功能层口径重写，附 PHP → JHP 对照表）；
- `docs/MANUAL.md` 重写为 17 章手册（新增配置全表、函数库分类、错误与行号映射、嵌入与扩展、
  迁移清单与 FAQ）；
- 新增 `docs/FUNCTIONS.md`（410 个全局函数索引 + 54 条 JS 内建对照）；
- `docs/COMPAT.md` 重写为“能力对照 / 写法对照 / 同名异义”三段。

### 升级注意

0.10.0 **不兼容** 0.9.x 的模板：`echo $x;`、`$a->b`、`foreach`、`array()`、`include 'x';`、
`"$x"`、`__FILE__`、`str_replace()`、`compact()` 全部失效。迁移按 `docs/MANUAL.md` §16 的
清单走，或查 `docs/COMPAT.md` §2 的对照表。

## 0.9.26

第三轮全量复查（`src/core` 14 个 C 文件、5 个 SAPI、5 个扩展、`include/`、prelude 3903 行、
CMake、workflow、tools/tests），修掉 7 处实测缺陷，并把文档补齐：README 重写、
新增 `docs/MANUAL.md`（完整手册）、`docs/COMPAT.md` 去掉已经不成立的"未实现"条目。

- **修（编译器）：字面量 `include` 出现在表达式位置时生成非法或错误语义的 JS。**
  `include` 在语句位置是编译期内联（把被包含文件的语句摊进当前位置），但同一套内联也被
  用在了表达式里：`echo (include 'a.jhp');` 会把文件语句塞进括号，得到
  `SyntaxError: Unexpected token ';'`；`$v = include 'a.jhp';` 则把
  `__jhp.write(...)` 的返回值（字节数）当成 include 的值，`var_dump()` 之类的右值场景
  全部走偏。现在编译器先判断 include 是否独占一个语句（`at_stmt_boundary()`）：只有语句
  位置的**字面量**才内联，其余一律改写成运行期 `__jhp.include(path, from)` /
  `__jhp.includeOnce(path, from)`；表达式边界的表达式切片改用 `expr_bound()`，不再把外层
  的 `)` / `,` 吃进来。被包含文件照常输出，`include` 的值是解析后的路径（失败为 `0`）。
  用例：`cli_include_expr`（`tests/cases/inc_expr/`）。
- **修（错误页）：编译错误的 HTML 页面没有转义。** 编译期异常走的是另一条输出路径，
  仍然 `printf("\n<b>JHP Compile error</b>: %s\n")` 直接拼 `r->error`，而编译错误的文案
  里会引用模板中的文件名（`included file not found: "<img src=x onerror=...>.jhp"`），
  等于把模板作者写的字符串当标记渲染。现在按 `jhp.html_errors` 走
  `append_escaped()`，与运行期异常一致；纯文本模式输出 `Compile error: ...`，不再带 `<b>`。
  用例：`cli_compile_error_escape`。
- **修（环境变量）：`$_ENV` 永远为空，`filter_input(INPUT_ENV)` 恒返回 null。**
  `jhp_install_superglobals()` 用请求的环境表建 `$_ENV`，但它在上下文创建时执行，那时
  SAPI 还没交环境；prelude 的 boot 又只写 `$_SERVER`，`$_ENV` 就一直是空对象。同时
  CLI 只导入了 9 个白名单变量，`$_SERVER` 里也看不到进程环境。现在新增
  `jhp_request_import_environ()`（核心，POSIX `environ` / Windows `_environ`），
  `jhp` 与 `jhp-cgi -f` 都调用它，prelude 在 boot 时补空 `$_ENV`。
  `$_ENV['X']`、`filter_input(INPUT_ENV,'X')`、`getenv('X')` 三者一致。
  用例：`cli_env`。
- 文档：`README.md` 重写（准确的目录结构、ini 查找顺序含"可执行文件同目录"、五个 SAPI、
  扩展与嵌入入口、测试与平台矩阵）；新增 `docs/MANUAL.md`，按"模板语言 → 运行时与超全局
  → 配置全表 → SAPI 部署 → 标准库参考 → 扩展开发 → 安全与限制 → 调试 → 性能 → FAQ"
  组织；`docs/COMPAT.md` 删掉"gzcompress/fsockopen/get_headers/compact/func_get_args
  未实现"这段早已过时的描述。
- **补（标准库）：`str_replace()` 缺失。** 0.9.21 把它归到"用 `replaceAll()` 代替"那一类，
  但 PHP 的数组搜索/替换、按序替换、`&$count` 出参、"空针跳过"都不是 `replaceAll()` 能
  表达的，模板里一用就报 `ReferenceError`。现在按 PHP 语义实现（四个参数都接受数组，
  `$subject` 为数组时逐项替换），并从 `tools/js-native-map.txt` 移除该映射。
  `str_repeat`/`str_contains`/`str_starts_with`/`str_ends_with` 继续不提供（JS 内建语义
  完全一致，符合"不包一层"的既有取舍）。用例：`cli_strfns`。
- **修（安全）：`password_verify()` 用 `===` 比较摘要。** 字符串比较在第一个不同字节处
  返回，泄露"前多少字节匹配"。改用 `hash_equals()`（常数时间）。
- **补（语言）：`->` 与 `?->` 没被当成成员访问。** 编译器只把 `"$o->p"` 这类**字符串
  插值片段**里的 `->` 翻成 `.`，代码里的 `$o->prop`、`$o->method()` 原样进 JS，得到
  `SyntaxError: unexpected token: '>'`——PHP 模板最常见的一句写法直接不能用。
  现在在编译前做一遍字符串/注释/正则感知的归一化（`normalize_arrows()`）：`->`→`.`、
  `?->`→`?.`、`$this`→`this`，`i-->0` 仍是 `(i--) > 0`（前面是 `-` 时不改）。因为这步
  先于其它改写，`$o->items[] = $v`、`$o->rows["k"][] = $v` 这类 append 链也一并可用。
- **补（语言）：`$this` 不是 `this`。** 类方法里 `$this->v` 会去找全局 `$this`，得到
  `ReferenceError`。现在归一化步骤与插值片段都把 `$this` 别名成 `this`（`$thisfoo` 不受
  影响）。
- **修（编译器）：单段插值丢掉了"字符串性"。** `"$n"` 编译成 `(n)` 而不是 `("" + n)`，
  于是 `"$n" === "5"` 为假、`json_encode("$n")` 输出 `5` 而不是 `"5"`。字符串只要以插值
  开头就补一个 `"" +` 头，`"$n"` 现在确实是字符串。
- **修（扩展）：`apcu_store()` 会把数组/对象静默存成 `"[object Object]"`。** 槽位只支持
  bool/整数/浮点/字符串，原来的兜底走 `jhp_arg_string()`，把非标量 `String()` 化之后照样
  写进去并返回 `true`，读回来是那串字面量——数据静默丢失。现在非标量直接返回 `false`。
  用例：`cli_apcu`（键 63 字节、值 1008 字节上限一并断言）。
- 测试：32→38，新增 `cli_include_expr`、`cli_compile_error_escape`、`cli_env`、
  `cli_strfns`、`cli_objops`（`->`/`?->`/`$this`）、`cli_apcu`；Release 与 ASan（开 LSan）
  均 38/38。

## 0.9.25

补掉 0.9.24 复查里留给决策的五件事。五项都做了实测对照（同一个模板分别跑 0.9.24 和
本版本），并把每一条都落成了 `ctest` 用例。

- **修（行号）：`jhp.template.cache=0` 时错误行号退化成生成行号。** 段表原先只挂在编译
  缓存条目上，缓存关掉就没有反查表。现在每个编译单元的行映射同时存进
  `jhp_request`（`jhp_src_map` 链表），`jhp_map_line()` 先查请求、再回落到缓存；
  `remap_error_text()` 改为带请求调用。0.9.24 在缓存关闭时报
  `main.jhp:7`（生成行），本版本报 `thrower.jhp:3`，与开启缓存完全一致。
  用例：`cli_nocache_lines`（`tests/ini/nocache.ini`）。
- **修（内存）：`jhp.memory_limit` 只管 JS 堆，C 侧缓冲无上限。** 新增三个 ini 键，单位
  支持 `K`/`M`/`G`：
  - `jhp.post_max_size`（默认 `64M`）：笼统约束请求体（含 multipart 上传、`$_FILES`
    临时文件的内容）。CGI 原本把超过 64MB 的请求体**静默截断后照常执行**，Apache 把
    上限写死成 64MB，FPM 则**完全没有上限**（按需翻倍 realloc，一个连接能把进程撑爆）。
    现在三家统一读这个键：CGI/FPM 超限先读完再回 `413 Request Entity Too Large`，
    Apache 继续用 `HTTP_REQUEST_ENTITY_TOO_LARGE`。用例：`cgi_post_limit`
    （`tools/post_limit_smoke.py`）；FPM 侧用 4KB/8KB body 实测 200→413。
  - `jhp.http.max_response_size`（默认 `32M`）：`httpFetch()`/`file_get_contents()`
    的响应体超出即放弃并记一条 WARN，不再一路 realloc 到 malloc 失败。
  - `jhp.zlib.max_output_size`（默认 `64M`）：`gzuncompress()`/`gzinflate()`/
    `gzdecode()` 的解压输出上限——几百字节的 deflate 流可以合法地展开成几十 GB，
    输入侧的上限管不住它。用例：`cli_zlib_limit`。
- **修（include 解析）：动态 include 只按主脚本目录解析，字面量 include 却按“包含它的
  文件”解析。** 现在两者走同一个 `jhp_resolve_include()`：绝对路径 → 当前文件所在目录
  → `jhp.include_path` → 主脚本目录 → cwd。编译器在改写 `include <表达式>` 时把当前
  文件名作为第二个实参传给 `__jhp.include()`；`include_once` 的去重键也换成了**解析后的
  路径**（原来是原始字符串，`a/x.jhp` 与 `./x.jhp` 会被当成两个文件重复执行）。用例：
  `cli_include_dirs`。
- **修（时区）：`date()`/`strtotime()` 在部分写法上跟着宿主 TZ 走。** 带时区表的路径本来
  就是确定的，但 `strtotime()` 的最后一级回落到 `Date.parse()`，那读的是**机器**的时区：
  同一个模板在 Windows runner（UTC）和 +08 开发机上算出的时间戳不同。现在删掉这个兜底，
  改由自带的 `_parseWall()` 处理 `YYYY-MM-DD`、`YYYY/MM/DD`、`MM/DD/YYYY`、
  `DD.MM.YYYY`、`YYYYMMDD[HHMMSS]`、`5 Mar 2026`、`Mar 5, 2026`、裸 `HH:MM[:SS]`，
  一律按 `date.timezone` 解释；无法识别的字符串返回 `false`（PHP 同）。`date.timezone`
  为空时按 UTC（PHP 默认），`ini_set('date.timezone', ...)` 在请求内即时生效。
  用例：`cli_timezone`。
- 测试：25→32，新增 `cli_nocache_lines`、`cli_include_dirs`、`cli_zlib_limit`、
  `cli_timezone`、`cgi_post_limit`（外加 `tests/ini/nocache.ini`、
  `tests/cases/body.jhp`、`tools/post_limit_smoke.py`）。
- 公共头新增 `jhp_ini_get_size()`（`"64M"` 这类带单位的取值），SAPI 用它读上限。

## 0.9.24

全量复查：清掉 PHP 宿主残留，修掉一批实测出来的问题。

- **PHP 宿主彻底移除。** 0.9.22 那条“用 `php8ts.dll` 当扩展宿主”的路子不再保留：
  `include/jhp_phphost.h`、`src/compat/jhp_phphost.c`、`src/core/jhp_std_phphost.c`、
  `docs/PHP-HOST.md`、`tests/cases/phphost*.jhp`、`tools/phphost_smoke.py` 全部删除。
  构建、CLI 参数和 ini 键在更早的版本里就已经不再接它，树里只剩这堆没人编译的死代码
  和一份还在描述它的文档，正好一起清掉。标准库只由 JHP 自己实现，缺什么就在 JHP 里
  补——0.9.22 的 mysqli、0.9.23 的 mail 已经证明这条路走得通，不需要把 PHP 的 ABI
  拉进同一个进程。
- 修：`report_exception()` 把异常消息原样拼进错误页，`throw "<script>..."` 会变成活的
  标记；现在 `html_errors=1` 转义 `& < > " '` 并把换行写成 `<br />`，`html_errors=0`
  输出 PHP 那样的纯文本 `Fatal error:` 行（不再夹 `<b>`）。
- 修：请求结束时一律 `fclose()`，`popen()` 出来的流因此不走 `pclose()`——POSIX 上留下
  僵尸子进程，Windows 上是未定义行为；现在按句柄 `kind` 分开关闭。
- 修：`?__proto__[x]=1` 会顺着原型链写进 `Object.prototype`（原型污染）。
  `assignNested()` 和 `$_REQUEST` 合并改用 `dictSet()`，这类键按 PHP 语义当普通键存。
- 修：`sprintf('%i', 5)` 输出字面量 `%i`（转换正则漏了 `i`）。
- 修：`sha512()` 每次调用泄漏一份 JS 字符串；`checkdnsrr()` 在类型为 `A`/`AAAA`/`ANY`
  时泄漏一份，且 `JS_ToCString()` 失败时会 `strcmp(NULL, ...)` 崩掉。
- 修：`httpFetch()` 跟随重定向后把 `malloc()` 来的 URL 交给 `JS_FreeCString()`；只有
  QuickJS 用 libc 分配器时才侥幸不炸，现在按来源分别 `free()` / `JS_FreeCString()`。
- 修：`foreach` 改写用的临时变量序号是函数内 `static`，多线程 SAPI 下是数据竞争；
  改成编译状态里的计数器。
- 修：multipart 上传的临时文件按 umask 落成 0644，改成 0600（与 PHP 一致）；
  会话文件同理，`session_write_close()` 写完顺手 `chmod 0600`。
- 修：`proc_close()` 返回的是 `pclose()` 的原始 wait status，`exit 3` 变成 768（PHP 是
  3）；改成 `WEXITSTATUS()`/`128+WTERMSIG()` 解码，与 `exec()`/`system()` 一致。
- 修：`jhp_engine_version()` 用惰性填充的 `static char[64]`，多线程嵌入时是数据竞争；
  版本串是编译期常量，直接返回字面量。
- 修：`array_slice($a, 1, -1)` 返回空数组（负长度被当成 `slice(1, 0)`），`array_splice()`
  的负长度同理；`array_column()` 丢掉 `index_key` 参数，并且把值为 `0`/`""` 的行当成
  不存在过滤掉。
- 修：`throw "字符串"` 被报成 `undefined: undefined`——`take_prop_string()` 把不存在的
  `message`/`name` 属性转成了字符串 `"undefined"`，取不到属性时应当返回 NULL。

## 0.9.23

`ext/jhp_mail.dll` — `mail()` on top of a self-contained SMTP client.

- `mail($to, $subject, $message, $additional_headers, $additional_params)` and
  `mail_last_error()`.  No sendmail, no libcurl, no external MTA: the module speaks
  SMTP itself (greeting, EHLO/HELO fallback, AUTH PLAIN/LOGIN, MAIL/RCPT/DATA/QUIT)
  with the platform sockets library only (`ws2_32` on Windows).
- Message assembly matches PHP's byte for byte: `To:`, `Subject:`, the caller's
  headers in order, blank line, body; CRLF normalised, dot-stuffed on the wire,
  trailing newline added when the caller omitted it.  `Cc:`/`Bcc:` are lifted into
  the envelope and `Bcc:` is stripped from what goes out; `From:` (or `-f`, or
  `mail.from`) becomes the envelope sender.
- Header injection is refused instead of sent: a bare CR/LF in a recipient, subject
  or header value makes `mail()` return `false` with an explanation.
- Two transports: `smtp` (default, `mail.smtp_host` / `mail.smtp_port` / user / pass /
  `mail.smtp_auth` / `mail.helo` / `mail.timeout`, and PHP's `SMTP`, `smtp_port`,
  `auth_username`, `auth_password`, `sendmail_from` are honoured as aliases) and
  `file`, which writes `<mail.save_dir>/<ts>-<rand>.eml` so the tests and offline
  setups need no server.  `mail.auto_mime=1` adds `charset=UTF-8`/`8bit` for
  non-ASCII bodies (off by default, like PHP).
- No TLS: `mail.smtp_secure=ssl|tls|starttls` fails with an error that says JHP has
  no TLS stack, rather than silently sending credentials in the clear.
- Tests: `tests/cases/mail.jhp` runs through the file transport in ctest (`cli_mail`,
  writes a message and reads it back, plus three rejection cases).  `tools/smtp_sink.py`
  is a local SMTP receiver; `tools/mail_smoke.py` drives it (AUTH PLAIN *and* LOGIN, a
  deliberately wrong password, envelope and dot-stuffing checks) and diffs the payload
  against PHP's own `mail()` output captured through `sendmail_path` — currently
  10 lines identical.
- Windows CI expects `build/bin/ext/jhp_mail.dll`; both bundled ini files load it.

## 0.9.22

`ext/jhp_mysqli.dll` — 在 0.9.21 的树上新增的 MySQL/MariaDB 客户端，自己说线协议。

- 不链接 libmysqlclient / mysqlnd：`ext/mysqli/mysqli.c` 实现握手、认证交换和 text protocol
  结果集，除平台自带的 socket 库（Windows 上是 `ws2_32`）之外没有外部依赖。
- 认证自带 `mysql_native_password`（SHA-1 scramble）和 `caching_sha2_password` 的快路径
  （SHA-256 scramble）；SHA-1/SHA-256 在扩展内实现，因为运行时的 hash 不对外导出。
  `caching_sha2` 的全量认证需要 RSA 或 TLS，会返回明确错误并提示改用 native 密码账户；暂无 TLS。
- 函数面 30 个：`mysqli_connect`、`mysqli_query`/`mysqli_real_query`、四种取值
  （`assoc`/`row`/`array`/`object`）、`num_rows`、`num_fields`、`data_seek`、`free_result`、
  `error`/`errno`、`insert_id`、`affected_rows`、`real_escape_string`、`set_charset`、
  `select_db`、`ping`、`get_server_info`、`get_host_info`、`get_client_info`、
  `begin_transaction`/`commit`/`rollback`/`autocommit`、`close`、`connect_error`/`connect_errno`。
- 值一律是字符串、SQL `NULL` 是 `null`（对齐 PHP mysqli 不开 `MYSQLI_OPT_INT_AND_FLOAT_NATIVE`
  的行为）；`mysqli_free_result()` 返回空，和 PHP 声明的 `void` 一致。
- 还是不做预处理语句（`mysqli_stmt_*`，二进制协议）——用 `mysqli_real_escape_string` +
  `mysqli_query`，或上面的直接调用写法。
- `tests/mysqli_parity.php` 与 `tests/cases/mysqli_parity.jhp` 是打印同一份 27 行报告的双胞胎，
  `tools/mysqli_smoke.py` 跑完用例后逐字节 diff 两份输出（PATH 里有带 mysqli 的 php 时）。
- `tests/cases/mysqli.jhp`（ctest `cli_mysqli`）在没设 `JHP_MYSQL_TEST=1` 时只证明模块加载成功，
  所以离线测试套件仍然离线。
- Windows CI 现在要求 `build/bin/ext/jhp_mysqli.dll` 存在；两份 ini 都加载该扩展；
  `php_coverage.py` 统计的全局名从 518 变成 548（30 个 `mysqli_*`）。

## 0.9.21

再收一层：**「一个 JS 内建方法就够」的包装也不留了**（对 0.9.20 的 30 个纯别名再补 17 个）：

| 删除 | 模板里改写为 |
| --- | --- |
| `str_replace` | `s.replaceAll(a, b)`（数组形式用正则或逐个 replaceAll） |
| `str_repeat` | `s.repeat(n)` |
| `str_contains` `str_starts_with` `str_ends_with` | `s.includes(n)` / `startsWith` / `endsWith` |
| `array_push` `array_unshift` | `a.push(...)` / `a.unshift(...)`（返回新长度，与 PHP 相同） |
| `array_pop` `array_shift` | `a.pop()` / `a.shift()`（空数组给 `undefined`） |
| `is_array` `is_string` `is_bool` `is_int` `is_float` `is_null`（含 `is_integer`/`is_double`/`is_long`） | `Array.isArray` / `typeof` / `Number.isInteger` / `typeof v === 'number' && !Number.isInteger(v)` / `v == null` |
| `rawurlencode` `rawurldecode` | `encodeURIComponent` / `decodeURIComponent`（保留字符集与 PHP 相同） |

- `tools/js-native-map.txt` 从 30 条扩到 47 条；`php_coverage.py --strict` 仍 428/428，
  全局名 537 → **518**。
- 语料再摘 14 条（257 → **243**），`tests/cases/parity.jhp` 的 `is_array`/`is_string` 断言改用原生写法。
- 留下的都是有真实差异的：`strlen`（UTF-8 字节数）、`implode`/`explode`（对象与 limit 形式）、
  `trim`（charlist 参数）、`strpos`（找不到返回 `false`）、`in_array`（松散比较）、
  `count`（对象/null）、`intval`/`boolval`（`"0"` 的真相）、`strtolower`（只动 ASCII）等，逐条写在
  `docs/COMPAT.md`。

## 0.9.20

**去掉纯别名**：`abs` `ceil` `floor` `sqrt` `pow` `exp` `log10` `log2` `log1p` `expm1`
`sin` `cos` `tan` `asin` `acos` `atan` `atan2` `sinh` `cosh` `tanh` `asinh` `acosh` `atanh`
`fmod` `hypot` `pi` `lcg_value` `is_nan` `is_finite` `is_infinite` 共 30 个全局名删除——
它们和 JS 内建语义完全一致，模板里直接写 `Math.abs(x)`、`Number.isFinite(x)`。

- 新增 `tools/js-native-map.txt`：PHP 名 → JS 写法的对账单，`tools/php_coverage.py`
  把它算作「已覆盖」，`--strict` 仍是 428/428；全局名从 567 降到 537。
- 语义与 JS 不同或 JS 没有的仍然保留同名函数：`round`（HALF_UP/precision/模式）、
  `max`/`min`（吃数组）、`rand`/`mt_rand`、`intdiv`/`fdiv`、`deg2rad`/`rad2deg`、
  进制转换、`log(x, base)` 等。
- 符合性语料去掉 12 条只能靠别名跑的用例（269 → 257），`tests/cases/parity.jhp`
  对应断言改成 `Math.*`/`Number.*`。
- `docs/COMPAT.md` 的数学段改为「与 JS 同义的用内建、其余同名」两栏表。

## 0.9.19

编译器的几个边角修正，都是「照着 PHP 手册写出来、但 JHP 跑不对」的写法：

- `echo (expr), $b;`：括号包住的首参后面跟逗号时按语句形式处理，不再丢掉后面的参数
  （`echo(...)` 后面不跟逗号时仍是普通函数调用）。
- `{$a[$k]}` 插值：下标是变量时不再被当成裸字面量键（此前 `"$k"` 被引号化，取到 `undefined`）。
- `$a['k'][] = $v` / `$a[] = $v`：改成 `(a = a || []).push(v)`，未定义的槽位自动建数组，
  与 PHP 的自动建索引一致。
- `if (...):` 系列替代语法：上一行以 `//` 注释结尾时也能识别（以前会把 `:` 当语法错误）。
- `tests/cases/php-syntax.jhp` 补运算符断言：`?:`、`.` 与 `.=`、空下标追加、按键追加。

# 变更记录

## 0.9.18

补上 PHP 的语言层（模板真正天天用的部分），并让时区在 Windows 上可用

- **`foreach`（新增）**：`foreach ($a as $v)` 与 `foreach ($a as $k => $v)` 编译成
  `for...in` + 逐项取值；键按 PHP 语义还原成整数（`"01"` 仍是字符串）。两种写法都支持
  `{ }` 与 `: ... endforeach;`，后者可以跨 `<?js ... js?>` 分块——整个模板本来就编译成
  一个函数体，分块产生的花括号天然配平。`break`/`continue` 照常工作，嵌套循环各用
  独立的迭代变量。
- **数组字面量（新增）**：`['k' => 1]`、`array('k' => 1)`、混合键、计算键
  （`[$k => 1]`）、嵌套字面量都会编译成 JS 字面量；键恰为 `0..n-1` 时编译成数组，
  否则编译成对象。`$a[] = $v` 编译成 `$a.push($v)`。
- **替代语法（新增）**：`if (...) : ... elseif (...) : ... else: ... endif;`、
  `while (...): ... endwhile;`、`for (...): ... endfor;`、`switch (...): ... endswitch;`。
- **字符串插值（新增）**：双引号里的 `"$name"`、`"$a[k]"`、`"$a['k']"`、`"{$a['k']}"`、
  `"$o->p"` 编译成连接表达式；单引号不插值，`\$` 保持字面量。
- **`.` 与 `.=`（新增）**：PHP 的字符串连接编译成 `+`/`+=`。为避免误伤 JS 成员访问，
  只有两侧有空白、或右侧以 `$`/引号/`(`/数字开头时才改写，`$a.length`、`1.5`、`...`
  不受影响。
- **时区（重写）**：`date_default_timezone_set()` 以前只是记个字符串，`date()` 一直用
  宿主进程的本地时间——CI 的 Windows runner 是 UTC，于是 6 条日期用例在 Actions 上
  挂了。现在自带一张约 60 区的时区表（含美/欧/澳/新/以色列的夏令时规则），
  `date`/`gmdate`/`mktime`/`strtotime`/`getdate`/`idate` 全部按默认时区计算，默认取
  `date.timezone` ini 或 `UTC`，与机器 TZ 无关；表外标识符返回 `false`。
  `date()` 同时补齐 `S z W o Z I u v` 等格式符，并修掉 `F`（月份全名）早先误输出
  字面量 `F` 的重复 case。
- **正则字面量保护**：JS 的 `/['"]/` 里带引号，编译器不再把它当字符串开头。
- **新测试**：`tests/cases/php-syntax.jhp`（数组/foreach/替代语法/插值，55 条断言）、
  `tests/cases/time.jhp`（时区与夏令时，含美/欧/澳切换时刻），都登记进 ctest；
  符合性语料把时区钉在 `Asia/Shanghai`（本机镜像把 `Etc/UTC` 复制成了上海时区，
  直接问 PHP 要「UTC」会得到 +08:00），CI 与本地因此结论一致。
- **CMake**：非 Windows 只用系统 httpd 头，半拉子的 `third_party/apache` 残留不再
  劫持配置。

## 0.9.17

按 PHP 手册逐项对拍：新增 PHP 期望值驱动的符合性测试，并修掉它暴露出的 32 个不一致

- **符合性测试（新增）**：`tests/conformance/cases.txt` 271 条用例（24 类：字符串、
  数组、数学、日期、路径、变量、函数、正则、JSON、哈希与编码、URL、多字节、ctype、
  过滤器、输出控制等），每条表达式必须在 PHP 与 JHP 上都是合法代码。
  - `tools/gen_conformance.php` 用真 PHP 生成 `tests/conformance/expected.txt`（269 条
    期望值，PHP 8.1.2 记录，随仓库提交，CI 不需要 PHP）。
  - `tools/gen_conformance_cases.py` 把语料变成可运行的 `.jhp`（每条包 `try/catch`，
    一条失败不影响其它条）。
  - `tools/run_conformance.py` 跑 `jhp` 并逐条 diff（`2` 与 `2.0` 视为相等，异常统一收敛
    成 `__ERR__`），ctest 新增 `conformance` 测试，`--strict` 语义是“一条差异都不许有”。
  - 结果：**269/269 全绿**，ctest 21/21。
- **PHP 字符串转义语义（编译器）**：`"\\s"` 在 PHP 里是两个字节，在 JS 里是一个，
  于是 `preg_*` 全系失效。`src/core/jhp_compile.c` 新增 `convert_php_strings()`，编译前
  把每个 `'…'` / `"…"` 按 PHP 规则重写：未知转义保留反斜杠、`\e`→ESC、
  `\xHH`/八进制按**字节**处理（`"\xc3\xa9"` 合成一个 `é`，`strlen` 与 PHP 一致）、
  `\uHHHH` 保持字面量（PHP 只认 `\u{...}`）；`include "路径"` 的字面量同步反转义。
- **顶层函数可被名字回调**：模板整体包在 IIFE 里，`function f(){}` 原本不是全局属性，
  `function_exists('f')` / `call_user_func('f')` / `array_map('f', …)` 全部失效。现在编译器
  在程序开头插入 `__jhp_publish({...})`（利用 JS 提升，声明前也能查到），运行时用
  每请求的注册表保存，`shutdown` 清空，不污染全局、不影响后续请求。
- **补齐/修正的实现**：
  - `mbstring` 扩展新增 `mb_convert_case()`（TITLE 按词首字母）、`mb_internal_encoding()`、
    `mb_substr_count()`；常量 `MB_CASE_*`。
  - `json_encode()` 改为 PHP 兼容序列化：默认转义 `/` 与非 ASCII（`\uXXXX`），支持
    `JSON_UNESCAPED_UNICODE` / `JSON_UNESCAPED_SLASHES` / `JSON_HEX_TAG|AMP|APOS|QUOT` /
    `JSON_FORCE_OBJECT` / `JSON_PRETTY_PRINT`（4 空格，空数组 `[]`、空对象 `{}`）。
  - `count($v, COUNT_RECURSIVE)` 只累加数组元素；`array_map()` 支持多数组与字符串回调；
    `array_reduce()` 支持字符串回调，对象按值遍历；`array_reverse($a, true)` 保留键；
    `array_fill()` 起始为 0 时返回列表；`explode()` 的 `limit>0` 保留尾部整段。
  - `round()` 支持 `PHP_ROUND_HALF_DOWN/EVEN/ODD`；补 `CAL_GREGORIAN` 等日历常量。
  - `intval($s, 0)` 自动识别 `0x`/`0b`；`boolval("0")` 为 false；`gettype()` 返回
    `integer`/`double`/`string`/`array`/`object`/`boolean`/`NULL`；`is_callable('名')` 为 true。
  - `print_r()` 输出补回 `Array\n(...)` 头；`html_entity_decode()` 改为单遍解码
    （`&amp;quot;` 不会二次解码）；`ucfirst()`/`lcfirst()` 只折 ASCII（PHP 按字节处理）。
  - `preg_replace()` 支持 `$limit`（含 `$1` 反向引用展开）；`preg_split()` 支持
    `PREG_SPLIT_NO_EMPTY`/`DELIM_CAPTURE`；`preg_grep()` 保留输入键。
  - `hash()` 支持 `sha512`（`hash_algos()` 同步）；`base64_decode($s, true)` 严格模式返回
    false；`hex2bin()` 输出真正的 UTF-8 字节；`parse_url()` 解析 `user:pass@`。
  - `filter_var(..., FILTER_SANITIZE_FULL_SPECIAL_CHARS)`（522）；`constant()` 回落到
    内置常量（`constant("PHP_EOL")` 可用）。
- 回归：`tests/cases/parity.jhp`、`functions.jhp` 里 `\uXXXX` 写法改为 PHP 语义下等价的
  `\xHH`/字面字符；`compat.jhp` 的 `hash('sha512')` 断言从 false 改为真实摘要。

- **字符串重写不再误伤正则字面量**：JS 的 `/['"]/` 里带引号，原先会被当成字符串开头
  并把后面的源文本吞掉。现在 `convert_php_strings()` 与 `collect_top_functions()` 都用
  `regex_starts_here()` + `skip_regex()` 跳过正则字面量（按“`/` 前一个字符不能结束表达式”
  的通用判据识别，含字符类与转义），`/['"]/`、`/[{}]/` 这类写法恢复正常。
- **CMake 的 Apache 头文件探测**：非 Windows 平台只用系统 httpd 头（`/usr/include/apache2`
  等），不再被 `third_party/apache` 里那份 Windows 用的头文件残留劫持——以前遇到半拉子
  残留树会在 `apr_errno.h` 里报一堆 “expected declaration specifiers”；找不到系统头时
  只给一条警告并跳过模块，不再中断整个构建。
- **全量验证（本轮）**：`ctest` 21/21、符合性 269/269、覆盖率 428/428（555 个全局名）、
  ASAN+UBSAN（含 leak 检测）全绿、FastCGI 冒烟与 Apache 冒烟各 1 次通过、`examples/`
  四个模板输出正常；把源码包解压到干净目录重新 configure + build 也是零告警 21/21。

## 0.9.16

消掉 Windows 上唯一一条编译告警
- `src/core/jhp_std_net.c` 自己 `#define WIN32_LEAN_AND_MEAN`，而 CMake 已经给
  所有目标加了这个宏，MSVC 于是报 `warning C4005: 'WIN32_LEAN_AND_MEAN':
  macro redefinition`（0.9.15 的 Actions 日志里唯一的告警）。现在改成
  `#ifndef` 保护，MSVC 侧恢复零告警。
- 0.9.15 的 CI 其余全绿：QuickJS 0.19.0、ctest 20/20（含新增 `cli_functions`）、
  覆盖率 `--strict` 428/428、GUI/FastCGI/Apache 三项冒烟全过、
  `jhp-0.9.15-win64.zip` 771,275 字节内容齐全。

## 0.9.15

对齐 PHP 手册函数清单 100%（428/428），并补上哈希、压缩、网络、进程四块底层能力
- **crypt 系**：`crypt()` 现在与 PHP 逐字节一致，支持 `$1$`（md5-crypt）、
  `$5$`/`$6$`（sha256/sha512-crypt，含 `rounds=1000..999999999`、最长 16 字节 salt）。
  实现要点：md5-crypt 的 5×4+2 组编码收尾、sha-crypt 的 A 摘要**不重复**明文
  （glibc/PHP 的写法）、`crypt_to24` 位序 `(b0<<16)|(b1<<8)|b2`。120 组随机
  salt/口令与 `php -r 'crypt()'` 的输出 diff 完全为空。新增 `sha512()`。
- **zlib 系**：新增 `src/core/jhp_std_zlib.c`，自带 inflate（stored/fixed/dynamic
  三种块、canonical Huffman）、adler32、crc32 与 deflate（stored 块），因此
  `gzcompress`/`gzuncompress`/`gzencode`/`gzdecode`/`gzdeflate`/`gzinflate`/
  `zlib_encode`/`zlib_decode` 不再依赖 zlib。压缩结果以 **base64 文本**跨界
  （JHP 字符串是 UTF-8，没有字节串类型）；与 PHP 双向互操作、能解 Python
  `zlib.compress(level=1/9)`、gzip、多块与 300KB 长匹配流。
- **网络系**：新增 `src/core/jhp_std_net.c`：`gethostbyname`、`gethostbyaddr`、
  `checkdnsrr`（A/AAAA/ANY）、`fsockopen`/`pfsockopen`（TCP + 超时，
  POSIX `fdopen`、Windows `_open_osfhandle`+`_fdopen` 接进统一句柄表，可直接
  `fread`/`fwrite`/`stream_get_contents`/`fclose`）、`get_headers`，以及
  `file_get_contents("http://…")`。请求器支持 GET/HEAD/POST、chunked 解码、
  最多 5 次 3xx 跳转；**没有 TLS 后端，`https://` 返回 false**，文档已写明。
- **进程系**：新增 `src/core/jhp_std_proc.c`：`proc_open`/`proc_close` 走
  `popen`（要求 `2 => ['pipe','w']` 时合并 stderr），管道进入同一张句柄表，
  `$pipes[1]` 可以直接读；句柄表新增 `kind`，`fclose` 对 popen 流改用 `pclose`。
- **变量/函数/类**：`compact()` 由编译器把全字面量参数重写成对象字面量
  （模板顶层的 `var` 取得到），其余形态回落到全局命名空间；`extract()`、
  `get_defined_vars()` 同样以全局命名空间为准。`func_get_args()`/
  `func_num_args()`/`func_get_arg(n)` 由编译器展开成所在函数的 `arguments`，
  在顶层没有 `arguments` 时安全返回 `[]`/`0`/`false`。新增
  `interface_exists()` + `jhp_declare_interface()`（JS 无接口，按登记表判断）。
- **metaphone()**：纯 JS 实现，与 PHP `metaphone()` 在 2048 词表上 98.3% 逐词一致
  （差异集中在 `-ough/-ight/-hhea` 这类 PHP 自身的特例词）。
- 覆盖率从 405/428 走到 **428/428（100.0%）**，`tools/php_coverage.py` 复核
  通过；新增 `tests/cases/functions.jhp`（40 条断言，ctest 20/20）。
- Windows 侧新增 `ws2_32` 链接；`jhp_std_proc.c` 在 `_WIN32` 下走 `_popen`。

## 0.9.14

修 0.9.13 在 Windows 上跑覆盖率步骤时的崩溃
- `tools/php_coverage.py` 在 cp1252 控制台下 `print()` 中文类目名直接抛
  `UnicodeEncodeError: 'charmap' codec ...`，0.9.13 的 CI 因此在前 19 项测试
  全绿之后挂在新增的 “PHP function coverage” 步骤（退出码 1，后面一步都没跑）。
  现在脚本启动时把 stdout/stderr 重配成 UTF-8（`errors="replace"`），
  另在 workflow 里给这一步加 `PYTHONUTF8=1` / `PYTHONIOENCODING=utf-8`
  和 `continue-on-error: true`——覆盖率是信息项，不该挡住出包。
- 顺带确认：Windows 上用最新 QuickJS **0.19.0** 编译零告警，
  `jhp8apache2_4.dll`、ctest 19/19（含 `cli_parity`）全过。


## 0.9.13

照着 PHP 手册补齐功能面，覆盖率 94.6%（405/428），并给出可复跑的核对工具
- 新增 `tools/php_coverage.py` + `tools/php-functions.txt`：从 PHP 手册函数参考挑出
  428 个模板常用函数（按 23 个类目分组），与 prelude / 扩展实际注册的名字求差，
  `--missing` 列缺口、`--strict` 可作为 CI 门槛。结果写进新增的
  `docs/PHP-COVERAGE.md`（含矩阵、缺口原因、与 PHP 语义不同的三处）。
- 新增 C 侧 `src/core/jhp_std_sys.c`：`stat`/`lstat`/`fstat`/`access`/`touch`/`chmod`/
  `chown`/`disk_free_space`/`symlink`/`link`/`readlink`/`exec`/`loadavg`/`sapi`/
  `headers`，`stat` 结果同时给具名键与 0..12 数字下标（PHP 两种写法都能取），
  Windows 走 `_stat64`/`_access`/`_chmod`/`_utime`/`CreateSymbolicLinkA`。
- prelude 补 133 个全局：数学 26、字符串 12、数组 9、变量 3、类与对象 13、
  函数处理 2、PCRE 2、哈希 5、日期 3、文件系统与目录 30、程序执行 6、
  错误处理 5、杂项 6、ctype 8、filter 4；`file_put_contents` 支持 `FILE_APPEND`，
  `file()` 支持 `FILE_IGNORE_NEW_LINES|FILE_SKIP_EMPTY_LINES`，`trigger_error`
  会走用户 handler 并记进 `error_get_last()`。
- `jhp_mbstring` 扩展补 `mb_convert_encoding()` / `mb_check_encoding()`（UTF-8 的
  严格校验：拒绝超长编码、代理区、超范围码点）。
- 修 `bin2hex()`：原来按 UTF-16 码元取低字节，`bin2hex("中")` 得到 `2d`；
  现在按 UTF-8 字节给 `e4b8ad`，与 PHP 一致。顺带删掉 prelude 里重复定义的
  `bin2hex`/`hex2bin`。
- 新增测试 `tests/cases/parity.jhp`（约 140 条断言，覆盖上面每一项），
  ctest 19/19。
- `docs/COMPAT.md` 补三条新限制：字符串是 UTF-8 文本（无字节串类型）、
  `mb_convert_encoding` 是码点级、模板内 `class` 声明不挂全局。


## 0.9.12

打 tag 时真的能发出 Release
- `windows.yaml` 顶层加 `permissions: contents: write`：仓库默认给 `GITHUB_TOKEN`
  的权限是 `Contents: read`，打到 tag 时前 15 步全绿，最后一步
  `softprops/action-gh-release` 报 `Resource not accessible by integration` 挂掉。
- 新增 “Resolve release name” 步骤：从 `CMakeLists.txt` 取项目版本作为 Release
  标题，tag 与版本不一致时输出 `::warning::`（例如 tag 是 `v0.1.0` 而工程是
  0.9.12，包名和标题仍按真实版本走，不会挂一个对不上号的版本）。
- 删掉 “Fetch dependencies (QuickJS)” 上方那句已经过时的 “QuickJS is vendored”。
- `CMakeLists.txt`：缓存的 `JHP_QUICKJS_DIR` 若已被清掉（`~/.cache` 被回收、
  build 目录从别的机器拷来），以前会直接 `FATAL_ERROR` 说 “does not look like a
  QuickJS tree”；现在 `JHP_QUICKJS_FETCH=ON` 时打印一行 “QuickJS tree gone: … -
  fetching it again” 并重新取，只有显式 `OFF` 才报错。


## 0.9.11

QuickJS 的 MIT 声明随二进制走，另加第三方组件说明
- `tools/package_win.ps1` 从 CMake 缓存里取 `JHP_QUICKJS_DIR`，把该树的 `LICENSE`
  连同 `QJS_VERSION_*` 拼成 `LICENSE-QuickJS.txt` 放进发布包——QuickJS 是静态链进
  `jhp8ts.dll` 的，之前删掉 vendored 目录后这份声明就悄无声息地没了。整段包在
  try/catch 里：找不到只告警，不会让打包失败。
- 新增 `docs/THIRD-PARTY.md`：QuickJS（版本随构建、MIT、如何取、离线怎么给）、
  Apache httpd（仅 Windows 编译与冒烟用，不进包）。
- `windows.yaml` 的 “Fetch Apache httpd” 步骤加 `--skip-quickjs`，不再重复打印
  QuickJS 的缓存命中日志。


## 0.9.10

QuickJS 不再 vendored：每次构建从官方源取最新版
- 删除 `third_party/quickjs`（约 4.4 MB、55 个文件），仓库里只留自己的代码。
- 新增 `tools/fetch_quickjs.py`：从 quickjs-ng 官方发布取源码。版本号通过
  `releases/latest` 的 302 跳转解析（不碰 GitHub API，避免限流），失败时回退 `git ls-remote`，
  再失败才用内置的 `v0.18.0`；下载走 `codeload`/`archive` 两个地址各重试三次，
  解包后校验 `quickjs.c`/`quickjs.h`/`libregexp.c`/`libunicode.c`/`dtoa.c` 是否齐全，
  并打印 `quickjs.h` 里的 `QJS_VERSION_*`。
- CMake：配置阶段解析源码树并打印 `-- QuickJS 0.18.0 sources: …`；新增
  `JHP_QUICKJS_VERSION`（tag 或 `master`）、`JHP_QUICKJS_CACHE`、`JHP_QUICKJS_DIR`、
  `JHP_QUICKJS_FETCH`。缓存按版本命名，重复配置不重下；`master` 这类分支超过 24 小时自动刷新。
- `tools/fetch_deps.py` 改成薄代理：默认取最新 QuickJS 并打印 `JHP_QUICKJS_DIR=…`，
  `--quickjs TAG` 指定版本，`--skip-quickjs` 跳过；Apache 部分不变。
- `windows.yaml` 的第一个依赖步骤改成 “Fetch dependencies (QuickJS)”，
  构建用的版本直接出现在日志里，抓取失败也归因到这一步而不是 configure。
- 上游漂移已验证：`v0.18.0` 与 `master`（HEAD）各编一轮，均 0 warning、18/18 通过。


## 0.9.9

补上最后两个“只在 Windows 上存在”的验证，顺手清掉两条 MSVC 告警
- `windows.yaml` 新增 “GUI frontend smoke test (jhp-win)”：`jhp-win.exe` 是 GUI 子系统，
  控制台里看不到任何输出，所以让模板自己 `file_put_contents` 留一个文件，再断言内容；
  全程 20 秒超时并强杀，避免它的错误路径弹出消息框把任务挂住。
- 修 `src/sapi/cgi/jhp_cgi.c` 的 `warning C4273: '__p__environ': inconsistent dll linkage`：
  MSVC 下 `_environ` 已由 `<stdlib.h>` 按 CRT 的链接方式声明，自己再 `extern` 一遍反而冲突。
- 给 `third_party/quickjs` 加 `/wd4098`：QuickJS 上游把 `JS_FreeRuntime` 之类写成
  “void 函数返回值”，不属于本项目的代码，压掉以免淹没自己的告警。
- 0.9.8 的 Windows CI 已实测：`jhp8apache2_4.dll` 被 Apache Lounge 2.4.72 的 `httpd.exe`
  真的 `LoadModule` 进来，七项用例（查询串 / POST / 重复 Set-Cookie / chunked 上传 /
  404 / 16 并发 / 500 错误页）全部通过，包 `jhp-0.9.8-win64.zip` 705.2 KiB。

## 0.9.8

Apache 模块第一次被真正的 httpd 加载，顺带修掉三个只有加载后才会暴露的缺陷
- 新增 `tools/apache_smoke.py`：写一份临时 `httpd.conf`，把模块 `LoadModule` 进真
  httpd，然后依次验证查询串、POST 表单体、自定义头、重复 `Set-Cookie`、
  `http_response_code(404)` 带输出、以及 `500` 无输出时由 httpd 出错误页。
  已在本机 Apache/2.4.52（Linux，mpm_event）上六项全过。
- 修 `handler` 返回值：原先返回 `r->status`（200），而 core 把非 `OK` 的返回一律当错误，
  于是 `ap_die(200)` 把 httpd 的错误页追加在模板输出后面。改为写完就返回 `OK`，
  只在“什么都没输出且脚本要了错误码”时把状态交回给 core 出错误页。
- 修响应头悬垂指针：`header()` 的值属于请求期的 JS 堆，`apr_table_set` 只存指针，
  等 httpd 真正发头时那块内存已经释放，`Content-Type` 变成乱码并被 httpd 判为非法头。
  现在一律 `apr_pstrdup(r->pool, …)`。
- 修 `$_POST` 永远为空：`CONTENT_TYPE` 取自 `r->content_type`，而 2.4 里那是响应用的槽位，
  请求头在 `r->headers_in`。改读请求头，同时用请求头里的 `Content-Length`。
- 多值请求头（`Accept`、`X-Forwarded-For` 等）按 CGI 规则用 `", "` 合并，不再只留最后一个。
- `CMakeLists.txt`：非 Windows 且没有 `third_party/apache/include` 时，回退到系统
  httpd 开发包（`/usr/include/apache2` + `apr-1.0`），Linux 上也能直接构建该模块。
- `tools/fetch_deps.py --apache-full`：解出整棵 Apache 树（含 `bin/httpd.exe`），
  供 CI 做真加载；`windows.yaml` 增加 “Apache module smoke test”（不阻塞打包）。

## 0.9.7

只加验证，不改运行时代码
- 新增 `tools/fcgi_smoke.py`：自带的最小 FastCGI 客户端（BEGIN_REQUEST/PARAMS/STDIN，
  读到 END_REQUEST 为止），用来证明 `jhp-fpm` 真的应答了，而不只是进程起来了。
- `windows.yaml` 增加 “FastCGI smoke test (jhp-fpm)” 步骤：起 `jhp-fpm.exe -w 2`，
  请求 `examples/hello.jhp` 并断言响应体含 `Hello, JHP`，结束后杀掉进程。ctest 覆盖的是
  CLI 与嵌入 ABI，Windows 下 FPM 的线程 worker 此前没有任何测试。

## 0.9.6

- `jhp8apache2_4.dll` 在 Visual Studio 生成器下落到了 `bin/Release/`：MODULE 库在 MSVC
  下被 CMake 当作 LIBRARY 产物，只设通用的 `LIBRARY_OUTPUT_DIRECTORY` 时多配置生成器
  会自动追加配置子目录。补上 `*_RELEASE`/`*_DEBUG` 变体，现在与其它 dll 一样在 `bin/`。
  （0.9.5 的 CI 因此只在这一步失败：编译、18 个 ctest、其它产物全部正常。）

## 0.9.5

Windows（MSVC）首轮 CI 失败修复
- `jhp_getpid()` 在 `src/core/jhp_util.c` 里带 `JHP_API` 定义、在 `jhp_util.h` 里却没有，
  MSVC 直接报 C2375（重定义，链接属性不同）。现在声明也带 `JHP_API`：它确实要跨 DLL
  被 `jhp-fpm.exe` 调用。
- `jhp_request.c` 用了 `getcwd()`/`_chdir()` 却没引 `<direct.h>`：MinGW 只是隐式声明告警，
  MSVC 会当成未知函数。改成 `JHP_GETCWD` 宏 + `#include <direct.h>`，与 cli/embed 一致。
- `tools/fetch_deps.py --apache` 只认 `VS17` 的链接，而 Apache Lounge 已经改发
  `Win64-VS18.zip`，导致取不到头文件、`jhp8apache2_4.dll` 静默不编。现在按
  `httpd-2.4.<ver>-<date>-Win64-VS<nn>.zip` 匹配，取版本号最大的一个。
- 运行时 DLL 在 Windows 上强制 `PREFIX ""`：MinGW 原本会产出 `libjhp8ts.dll`，与
  `jhp.exe`/扩展依赖的 `jhp8ts.dll` 不一致。
- 扩展 DLL（`MODULE` 库）在 MinGW 下被 CMake 当成 `LIBRARY` 而非 `RUNTIME`，产物
  落到 `build/ext` 而不是 `bin/ext`；现在两种输出目录都设到 `bin/ext`。

- `jhp_apache.c` 里的 `r->document_root` 从来就不存在（Apache 2.4 没有这个成员），
  该模块此前无法编译；改用 `ap_document_root(r)`。同时给模块补上
  `LIBRARY_OUTPUT_DIRECTORY`，Linux 上不再落到构建根目录。
- `__declspec(thread)` 被错误地按 `_WIN32` 判断：MinGW 定义 `_WIN32` 却**不支持**
  `__declspec(thread)`，结果是每个 TLS 变量静默退化成进程级全局（`tls_rt`、
  `tls_overlay`、ext 参数环全部串台）。现在统一到 `include/jhp_export.h` 的
  `JHP_TLS`：MSVC 用 `__declspec(thread)`，GCC/MinGW 用 `__thread`。
- `ext/apcu/apcu.c` 里手写的 `extern const char *jhp_ini_get(...)` 与头文件里的
  `dllimport` 声明冲突（MinGW 警告、MSVC C4273），改用头文件声明。

验证
- 新增 MinGW-w64 交叉编译流程（`x86_64-w64-mingw32-gcc`），可在无 Windows 的机器上
  产出全套 PE 文件：`jhp.exe`/`jhp-cgi.exe`/`jhp-fpm.exe`/`jhpdbg.exe`/`jhp-win.exe`、
  `jhp8ts.dll`、`libjhp.dll`、`bin/ext/jhp_{apcu,mbstring,demo}.dll`。
- `jhp8ts.dll` 导出 60 个 `jhp_*` 符号，`libjhp.dll` 仍只导出 6 个。

## 0.9.4

缺陷修复
- 编译器在 `echo include`（`include`/`require` 后没有路径）时死循环：`rewrite_*` 返回 -1
  被当成“已改写”，扫描器原地打转。现在按 -1/0/1 三态处理，报 `empty include path`。
- `<?js ... js?>` / `<?= ... ?>` 闭合标签后紧跟的一个换行按 PHP 规则丢弃，响应不再多一个 `\n`。
- `header()` 拒绝含 CR/LF 的名称与值（响应头注入），名称里也不允许 `:`。
- `jhp_startup()` 改为原子一次性初始化（CAS + 发布），多线程同时建引擎不再竞争；
  `jhp_is_started()` 用 acquire 读，配合 release 发布。
- 启动后的 `ini_set()` 写入线程局部覆盖层：全局 ini 只读，多 worker 并发安全；
  `ini_get()` 先覆盖层后全局。启动前调用仍是进程级（供宿主设置 `extension_dir`）。
- 移除 `JHP_DUMP_SOURCE` 调试钩子（会把编译结果打到 stderr）。
- Windows：`<exe 目录>/jhp.ini` 查找改用 4096 字符缓冲并检查截断；`_chdir` 失败记日志。

嵌入/测试
- 新增 `embed_threads` ctest：4 线程 × 5 请求并发跑同一个引擎池，验证启动竞争、
  TLS 运行时隔离与 envelope；TSan 下无告警。
- 新增 `cli_empty_include` ctest 锁住死循环修复。
- 共 18 个 ctest；`-fsanitize=address,undefined` 下全绿，`-fsanitize=thread` 下嵌入用例全绿
  （`jhp_apcu` 的跨进程自旋锁在 TSan 里是已知误报，已用 4 线程 × 20000 次自增核对无丢失）。

## 0.9.3

嵌入（新）
- 新增 `libjhp.dll` / `libjhp.so`：把运行时包成 C ABI，供 FrankenJHP 等宿主 `dlopen` 后在进程内
  执行模板，无子进程、无 FastCGI。头文件 `include/libjhp.h`，导出
  `jhp_engine_new/exec/free/ready/version` 与 `jhp_result_free`。
- 契约与旧 V8 版一致：`request_json` 用 CGI 字段名 + base64 请求体，
  `result.body` 是 `{"status","headers","body"(base64)}` envelope。
- `options_json` 支持 `root`/`ini`/`appRoot`/`values`；`appRoot` 会自动把 `<appRoot>/ext`
  设为扩展目录，`values` 是 ini 覆盖（在启动后、首个 runtime 创建前生效）。
- 每线程一个引擎，`jhp_engine_free` 回收该线程的 QuickJS runtime；embed SAPI 走虚拟 cwd，
  多个 worker 不抢进程 cwd。
- 运行时额外导出 `jhp_buf_*`、`jhp_path_*`、`jhp_xstrdup`、`jhp_engine_runtime`
  等内部 ABI 供嵌入库链接（标记为内部，不保证跨版本稳定）。
- `ini_set()` 在 `jhp_startup()` 之前调用时先暂存、启动解析完 ini 后重放，
  宿主因此能在加载扩展前指定 `extension_dir`。
- 新增 `embed_hello` ctest：用 `tests/embed/embed_host.c` 链接 `libjhp`，验证 envelope、
  POST/表单/自定义头、`values` 覆盖和错误路径（共 16 个用例）。

打包/CI
- Windows 包新增 `libjhp.dll`、`lib\*.lib`、`include\*.h`。
- `windows.yaml` 增加嵌入产物检查；`libjhp.dll` 与 `jhp8ts.dll` 同目录，供
  `LOAD_WITH_ALTERED_SEARCH_PATH` 找到依赖。

## 0.9.2

编译/缓存
- 编译缓存记录每个被内联 include 的 mtime，任一依赖变化即失效（此前只比对根模板）。
- `if (c) echo ...;`、`else echo ...;`、`while (c) echo ...;` 等单语句写法与带花括号等价。
- 错误信息里没有行号映射时回退到原始行号（此前会打印 `:0`）。

标准库
- `hash()`/`hash_hmac()` 按算法分派 md5/sha1/sha256，未支持的算法返回 `false` 而不是悄悄用 sha256。
- 新增 `serialize`/`unserialize`、`addslashes`/`stripslashes`、`strtr`、`chunk_split`、`strpbrk`、
  `array_diff`/`array_intersect`/`array_merge_recursive`/`uasort`/`uksort`。
- 新增 `is_uploaded_file`/`move_uploaded_file`；上传临时文件在请求结束时自动清理。
- `mb_strtolower`/`mb_strtoupper` 支持 Latin-1 补充区（`é` ⇄ `É`）。

运行时/SAPI
- `jhp -c <目录>` 与 PHP 一样按目录查找 `jhp.ini`；未指定时依次看 `JHP_INI`、
  **可执行文件同目录**（zip 包里的 `jhp.ini`）、当前目录；`extension=` 只认 `[jhp]`/`[PHP]` 段。
- `jhp -i` 的 Thread Safety 改用 `jhp_is_thread_safe()`（此前链接到的是未定义该宏的前端）。
- `jhp-win.exe` 出错时弹出消息框，与 `php-win.exe` 一致；`LoadLibrary` 失败带错误码。
- 上下文创建失败时清理 TLS 指针，避免悬垂。

扩展
- `jhp_apcu`：删除/过期改为墓碑标记，线性探测不再因中间空槽漏掉后续键；共享段版本升到 3。

测试
- 新增 `cli_echo_if`、`cli_compat`、`cli_ini_dir` 三个 ctest；全部 15 个用例通过。
- 测试统一在 `build/bin` 下运行并生成 `jhp.ini`，真正加载 `ext` 下的扩展。

## 0.9.1

- Windows 共享运行时导出 QuickJS 符号，`ext\jhp_*.dll` 可链接。
- `php.exe + php7.dll` 式拆分：`jhp*.exe` + `jhp8ts.dll`，`jhp8apache2_4.dll`，`ext\jhp_apcu.dll` 等。
- `jhp-fpm` 支持 Windows 线程模型与 Unix fork 模型；Apache 模块补 `JHPIniPath`。
- 魔术常量、include 常量折叠、会话、cookie options、上传解析、`set_time_limit`。
