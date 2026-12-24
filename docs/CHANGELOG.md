## 0.9.25

`ext/jhp_mysqli.dll` — a MySQL/MariaDB client that speaks the wire protocol itself.

- No libmysqlclient, no mysqlnd: `mysqli.c` implements the handshake, the auth
  exchange and the text-protocol result set, so the module builds with nothing but
  the platform sockets library (`ws2_32` on Windows).
- `mysql_native_password` (SHA-1 scramble) and the fast path of
  `caching_sha2_password` (SHA-256 scramble) are implemented in the extension, with
  SHA-1/SHA-256 written out locally because the engine's hash helpers are internal.
  Full `caching_sha2` authentication needs RSA or TLS, so it fails with an error that
  says what to do (create the account with `mysql_native_password`); no TLS yet.
- Surface: `mysqli_connect`, `mysqli_query`/`mysqli_real_query`, the four fetch
  flavours (`assoc`/`row`/`array`/`object`), `num_rows`, `num_fields`, `data_seek`,
  `free_result`, `error`/`errno`, `insert_id`, `affected_rows`,
  `real_escape_string`, `set_charset`, `select_db`, `ping`, `get_server_info`,
  `get_host_info`, `get_client_info`, `begin_transaction`/`commit`/`rollback`/
  `autocommit`, `close`, `connect_error`/`connect_errno`.
- Values come back as strings and SQL `NULL` as `null`, which is what PHP's mysqli
  does without `MYSQLI_OPT_INT_AND_FLOAT_NATIVE`; `mysqli_free_result()` returns
  nothing, like the `void` PHP declares.
- No prepared statements yet (`mysqli_stmt_*`, the binary protocol) — use
  `mysqli_real_escape_string` + `mysqli_query`, or the OO-free style above.
- `tests/mysqli_parity.php` and `tests/cases/mysqli_parity.jhp` are twins that print the
  same 27-line report; `tools/mysqli_smoke.py` runs the JHP case, then diffs the two
  reports byte for byte when a `php` with mysqli is on PATH.
- `tests/cases/mysqli.jhp` (ctest `cli_mysqli`) only proves the module loads unless
  `JHP_MYSQL_TEST=1` is set, so the offline suite stays offline.
- Windows CI expects `build/bin/ext/jhp_mysqli.dll`; both bundled ini files load it.

## 0.9.24

Extension functions are callable as plain JavaScript functions.

- `bzcompress('hello')` — no envelope, no base64.  Loading an extension installs one
  global per exported function (existing globals are never shadowed), and the call goes
  straight into the handler with arguments converted natively.
- Binary is preserved: non-UTF-8 PHP strings become `Uint8Array`, and
  `Uint8Array`/`TypedArray`/`ArrayBuffer` arguments are passed as raw bytes.  JS strings
  cannot carry arbitrary bytes (QuickJS rewrites invalid sequences as U+FFFD), so this
  is what makes `bzdecompress(bzcompress(s)) === s` exact.
- Arrays, maps, ints, floats, bools and null convert both ways; resources surface as
  `{type:'resource', id}`; PHP objects still raise a clear "object model not implemented"
  error rather than returning a half-populated value.
- `tools/phpext_smoke.py` now exercises the plain-call syntax and still compares the
  compressed bytes with the reference PHP CLI (byte-identical).
- Resource handles round-trip as `{type:'resource', id}`.  Functions that go through
  PHP's stream layer (`bzopen`) still return `false`, because `php_stream_*` is not
  implemented — the scalar functions are unaffected.
- `jhp_phpext_call_zvals()` moves argument ownership into the call frame, so by-ref
  replacement by an extension can no longer double-free.

## 0.9.23

Direct loading of binary PHP extensions — no PHP runtime involved.

- New Zend ABI layer (`include/jhp_zend_abi.h`, `src/compat/jhp_zend_core.c`,
  `src/compat/jhp_zend_api.c`): allocator, `zend_string`, zval conversions, HashTable,
  arrays, output capture, exceptions, ini entries, resources, the complete
  `zend_parse_parameters` format language and module registration, all exported with
  `__vectorcall` so MSVC decorates them the way extension binaries expect.
- `src/compat/jhp_phpext.c` loads `.so`/`.dll` binaries, validates the module entry,
  and drives calls with a version-adaptive `zend_function_entry` reader (5 fields up to
  8.3, 7 from 8.4 — the old assumption crashed on a garbage `fname`).
- `tools/zend_abi_gen.py` generates the export stub file from a measured import union
  (938 PHP symbols in 8.6.1) and skips libc/third-party names on purpose.
- JS surface: `php_ext_load`, `php_ext_info`, `php_ext_unload`, `php_ext_call`,
  `php_ext_call_bytes`; ini keys `jhp.php_ext.dir` / `jhp.php_ext.ext`; CLI flags
  `--php-ext-dir=` / `--php-ext-load=`.  `php_ext_call` prefers the direct path and only
  falls back to the `php8ts.dll` host when no loaded extension provides the function.
- Verified: `bz2` built from php-src 8.3.14 loads in-process and compresses
  byte-identically to the real CLI (`tools/phpext_smoke.py`); ctest 25/25,
  conformance 243/243, coverage 428/428.
- Known limit: extensions needing objects/streams (`openssl`, `mbstring`) still fail to
  load on unimplemented `executor_globals`/`php_stream_*`.  See `docs/PHP-EXT-DIRECT.md`.

## 0.9.22

**可选：直接用 PHP 官方编译的扩展 DLL。** 官方包 `ext\` 下的 `php_openssl.dll`、`php_zip.dll`
这类文件不是独立库——它们导入 `php8ts.dll` 的一整套 Zend API（`php_openssl.dll` 一个就 152 个符号）。
0.9.22 不去重造那套 ABI，而是把**官方 `php8ts.dll` 当扩展宿主**：PHP 自己启动、自己按
`extension=` 加载自己的扩展、自己执行函数，JHP 只提供一块输出缓冲区。

- 启动序列照 `sapi/embed/php_embed.c`：`php_tsrm_startup()` → `zend_signal_startup()` →
  `sapi_startup(&mod)` → `mod.ini_entries = ...`（**必须在 sapi_startup 之后**，它会把这项清零）→
  `php_module_startup()`；每次调用 `php_request_startup()` → `zend_eval_string()` →
  `php_request_shutdown()`。`sapi_module_struct` 按 `main/SAPI.h` 的字段顺序手抄（8.3→8.6 未变）。
- `send_headers` 必须提供：`sapi_send_headers()` 只检查它是否为 NULL，缺了就退到
  `SAPI_HEADER_DO_SEND` 分支再调 `send_header()`（空指针），PHP 输出第一步就崩。
- 新增 `src/compat/jhp_phphost.c`、`include/jhp_phphost.h`、`src/core/jhp_std_phphost.c`，
  以及四个 JS 函数：`php_host_info()` / `php_host_start()` / `php_ext_call()` / `php_eval()`。
- 跨边界走 JSON 信封 + `ub_write` 捕获输出，**完全不需要 zval ABI**。PHP 字符串是字节串而 JSON 是文本，
  所以值按 `{t:'s'|'n'|'b'|'z'|'a'|'o'}` 打标签，字符串一律 base64；JS 侧默认还原成文本，
  二进制场景用 `php_ext_call_bytes()`（返回 base64），参数写 `array('b64' => $s)` 交回原始字节。
- 配置：`jhp.php_host.dir`（含 `php8ts.dll` 的目录，扩展目录取它下面的 `ext\`）、
  `jhp.php_host.ext`（`openssl,zip` 或 `php_openssl.dll` 都认），或命令行
  `--php-host=DIR --php-ext=LIST`；没配时宿主完全不启动，行为与 0.9.21 一致。
- 同名不覆盖：`strlen()` 还是 JHP 的，PHP 的走 `php_ext_call('strlen', ...)`；
  `phpversion('openssl')` 在宿主启用后向 PHP 问版本。
- 测试：`tests/cases/phphost.jhp`（ctest `cli_phphost`，无宿主时的行为，任何机器都跑）、
  `tests/cases/phphost-live.jhp`（真宿主 openssl 加解密往返 + 字节级确定性）、
  `tools/phphost_smoke.py`（起宿主跑 live 用例，并与 `php.exe` 的输出逐字节对比）。
- CI：`windows.yaml` 加一步下载官方 `php-8.6.1-Win32-vs18-x64.zip` 并跑上面的冒烟；
  下载不到时降级为警告，不挡发布。
- `php_eval()` 把片段包进 `try { ... } catch (Throwable)`，未捕获异常以文本返回；编译不过时抛
  `php_eval(): PHP code failed to compile`（原来只是一段空字符串）；警告照旧进返回值。
- 单次调用输出上限 64 MiB，超出后截断并记错误，不让一段 PHP 把 JS 字符串撑爆。
- Windows 加载前 `SetDllDirectoryA(PHP 目录)` + `LoadLibraryExA(..., LOAD_WITH_ALTERED_SEARCH_PATH)`：
  否则 `php_openssl.dll` 找不到 PHP 根目录下的 `libcrypto-3-x64.dll`（LoadLibrary 只搜 exe 目录和 PATH）。
- 本地验证：用 `--enable-embed=shared` 现编的 PHP 8.3.14（`libphp.so` + `bz2.so` + `openssl.so`）
  跑通 8.3.14 启动、`php_ext_call('bzdecompress', {b64})` 往返、`openssl_encrypt` 字节级一致。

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
