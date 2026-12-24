# JHP 与 PHP 的功能对照

「功能对位、名称不强求一致」，但为了迁移成本，JHP 尽量沿用 PHP 的函数名。
下表按 PHP 手册的章节组织，左列是 PHP，右列是 JHP 的实现位置与差异。

## 语言与执行模型

| PHP | JHP | 说明 |
| --- | --- | --- |
| `<?php ... ?>` | `<?js ... js?>` | 关闭符也接受 `?>` |
| `<?= $x ?>` | `<?= x ?>`、`<?js= x js?>` | 直接输出 |
| `include` / `require` | 同名，字面量路径编译期内联 | 编译期内联 ⇒ 共享作用域；动态路径走运行时 |
| `include_once` / `require_once` | 同名 | 以规范化后的绝对路径判重 |
| `exit` / `die` | 同名，`exit;` 也可 | 抛 `{__jhpExit:true}`，由运行时转成退出码 |
| 全局变量、`$GLOBALS` | 函数作用域内的 `var`/`let`；全局用 `globalThis` | 模板整体被包进 `(function(){ ... })()` |
| 常量 `PHP_VERSION` | `JHP_VERSION`、`JHP_BUILD` | |
| `phpinfo()` | `jhpinfo()` | |

**变量写法**：JHP 的模板体是真正的 JavaScript，所以 PHP 的 `$name` 要写成 `name`
（`$name` 也是合法标识符，但声明与使用必须一致）。字符串拼接用 `+`，不是 `.`；
需要 PHP 的「关联数组」字面量 `['k' => 1]` 时写成对象 `{k: 1}`。
`array(1, 2, 3)` 这种按位置传值的写法可用（返回普通数组），带键的请直接用对象字面量。

## 超全局变量

| PHP | JHP |
| --- | --- |
| `$_GET` `$_POST` `$_COOKIE` `$_REQUEST` `$_FILES` `$_SERVER` `$_SESSION` | 同名 |
| `$_ENV` | `$_SERVER` 里已含全部 CGI 环境变量，另可用 `getenv()` |
| `$argv` / `$argc` | 同名（CLI） |

`$_FILES.name/type/size/tmp_name/error` 字段与 PHP 一致，`error` 使用 PHP 的常量数值。

## 输出控制

`echo` `print` `printf` `sprintf` `vprintf` `number_format` `print_r` `var_dump` `var_export`
`ob_start` `ob_get_clean` `ob_get_contents` `ob_get_level` `ob_end_clean` `ob_end_flush`
`ob_flush` `flush` —— 全部同名实现（`src/js/jhp_prelude.js`）。

## 字符串

`strlen` `substr` `strpos` `stripos` `strrpos` `str_replace` `str_ireplace` `str_repeat`
`str_pad` `str_split` `strstr` `stristr` `strtolower` `strtoupper` `ucfirst` `lcfirst`
`ucwords` `trim` `ltrim` `rtrim` `explode` `implode`/`join` `nl2br` `htmlspecialchars`
`html_entity_decode` `strip_tags` `sprintf` `vsprintf` `substr_count` `wordwrap` `sprintf`
`str_contains` `str_starts_with` `str_ends_with` `sprintf` `chr` `ord` `strrev` `similar_text`
`soundex` `metaphone`(缺省未实现) `strcmp` `strcasecmp` `strncmp` `levenshtein` `quotemeta`
`str_word_count`

**正则**：`preg_match`/`preg_match_all` 的 `$matches` 在 JS 里没有引用传参，调用前要先声明
一个数组再传入：`var m = []; preg_match('/x(\d+)/', s, m);`。

**差异**：只支持 UTF-8 字节语义的 `strlen`；多字节计数请用 `mb_strlen`（`jhp_mbstring.dll`）。

**转义**：字符串字面量按 **PHP 规则**解释（0.9.17 起），`"/\s+/"` 就是 PHP 里的那个正则，
不需要写成 `"/\\s+/"`。编译器会把每个 `'…'`/`"…"` 重写成等价的 JS：
未知转义保留反斜杠（`"\s"` 两个字节）、`\e` 是 ESC、`\xHH` 与八进制转义按**字节**处理
（`"\xc3\xa9"` 合成一个 `é`，`strlen` 与 PHP 一致）、`\uHHHH` 保持字面量
（PHP 只认 `\u{...}`）。反引号模板串不参与改写。

## 数组

`array_keys` `array_values` `array_merge` `array_slice` `array_splice` `array_search`
`array_key_exists` `array_key_first` `array_key_last` `array_flip` `array_unique`
`array_filter` `array_map` `array_reduce` `array_walk` `array_push` `array_pop` `array_shift`
`array_unshift` `array_sum` `array_product` `array_reverse` `array_combine` `array_fill`
`array_pad` `array_chunk` `array_column` `array_splice` `array_product` `array_rand`
`in_array` `count` `sort` `rsort` `usort` `asort` `arsort` `ksort` `krsort`
`krsort` `asort` `arsort` `range` `shuffle` `array_rand` `max` `min`
`current` `reset` `end` `next` `prev` `key` `array_is_list` `array_key_first` `array_key_last`

**差异**：PHP 的「关联数组」在 JHP 里就是普通对象或数组；`sort()` 等原地函数接受数组对象。

## 数学与进制

`round` `floor` `ceil` `abs` `pow` `sqrt` `fmod` `pi` `is_nan` `is_finite`
`max` `min` `rand` `mt_rand` `mt_srand` `decbin` `bindec` `dechex` `hexdec` `decoct`
`octdec` `base_convert` —— 与 PHP 同名同义（JS 只在 `Math` 上提供，JHP 补成全局函数）。

## 类型与判断

`isset` `empty` `is_array` `is_string` `is_int`/`is_integer` `is_float`/`is_double` `is_bool`
`is_null` `is_object` `is_callable` `is_numeric` `is_scalar` `gettype` `settype`
`intval` `floatval` `strval` `boolval` —— 同名。

## JSON / 正则 / URL

| 类别 | 函数 |
| --- | --- |
| JSON | `json_encode` `json_decode` `json_last_error`（`JSON_PRETTY_PRINT` 等常量已提供） |
| 正则 | `preg_match` `preg_match_all` `preg_replace` `preg_replace_callback` `preg_split` `preg_quote` `preg_grep` |
| URL | `urlencode` `urldecode` `rawurlencode` `rawurldecode` `parse_url` `parse_str` `http_build_query` |

## 文件系统

`file_get_contents` `file_put_contents` `fopen` `fclose` `fread` `fwrite` `fgets` `feof`
`file_exists` `is_file` `is_dir` `mkdir` `rmdir` `unlink` `rename` `copy` `filesize`
`filemtime` `basename` `dirname` `pathinfo` `realpath` `scandir` `glob` `tempnam` `sys_get_temp_dir`
`readfile` `fpassthru` —— 同名，落在 `__jhp.readFile/writeFile` 等原生函数上。
`flock()` 存在但恒返回 `false`。

## 日期与时间

`time` `microtime` `date` `gmdate` `mktime` `gmmktime` `strtotime` `checkdate` `date_default_timezone_set`
`date_default_timezone_get` —— `date()` 支持 `Y y m n d j H G h g i s A a D l N w z t L U e T` 等格式符。

## HTTP 与输出头

`header` `setcookie` `http_response_code` `headers_sent` `getallheaders` `header_remove`
`setrawcookie` `http_build_query` —— 同名；`header()` 支持 `HTTP/1.1 404 Not Found` 这种状态行写法。

## Session

`session_start` `session_id` `session_name` `session_destroy` `session_regenerate_id`
`session_unset` `session_write_close` —— 文件型存储（`jhp.session.save_path`，缺省用临时目录），
内容为 JSON；`$_SESSION` 在请求结束时落盘。

## 哈希与编码

`md5` `md5_file` `sha1` `sha1_file` `hash`（md5/sha1/sha256）`hash_hmac` `hash_equals`
`crc32` `base64_encode` `base64_decode` `bin2hex` `hex2bin` `random_bytes` `random_int` `uniqid`
`password_hash` `password_verify` —— 纯 C 实现（`src/core/jhp_std_hash.c`），无 OpenSSL 依赖。

## 进程与环境

`getenv` `putenv` `getmypid` `php_uname`(→`jhp_uname`) `memory_get_usage` `memory_get_peak_usage`
`usleep` `sleep` `error_log` `trigger_error` `ini_get` `ini_set` `getmypid`
`function_exists` `extension_loaded` `get_loaded_extensions` `jhp_uname`

## SAPI 对应

| PHP | JHP |
| --- | --- |
| `php.exe` | `jhp.exe` / `jhp-win.exe` |
| `php-cgi.exe` | `jhp-cgi.exe` |
| `php-fpm` | `jhp-fpm.exe` |
| `phpdbg` | `jhpdbg.exe`（REPL） |
| `php7.dll` / `php8ts.dll` | `jhp8ts.dll`（`-DJHP_THREAD_SAFE=OFF` 时 `jhp8.dll`） |
| `php8apache2_4.dll` | `jhp8apache2_4.dll` |
| `ext\php_apcu.dll` | `ext\jhp_apcu.dll` |
| `ext\php_mbstring.dll` | `ext\jhp_mbstring.dll` |

## 魔术常量与 include

- `__FILE__` `__DIR__` `__LINE__` 在编译期替换成当前模板的路径/目录/行号，
  出现在 `echo`、表达式里都能用。
- `include` / `require` / `*_once` 后跟**字面量**，或由字面量与 `__DIR__`/`__FILE__`
  用 `+` 拼出的常量表达式（如 `require_once __DIR__ + '/lib.jhp'`），都在编译期内联，
  与被包含文件共享作用域（函数、变量可见），只编译一次并按 mtime 缓存。
- 其它运行期才能算出的路径（变量、函数返回值）编译成 `__jhp.include(expr)`：
  文件在独立的全局作用域里执行，看不到调用方的局部变量；`*_once` 的语义由
  `__jhp.includeOnce` 维护。文件不存在时 `include` 静默跳过，`require` 应改用字面量形式。

## 常量

`PHP_EOL` `PHP_INT_MAX` `PHP_INT_SIZE` `PHP_OS` `PHP_OS_FAMILY` `PHP_FLOAT_*` `PATH_SEPARATOR`
`DIRECTORY_SEPARATOR` `FILE_APPEND` `FILE_IGNORE_NEW_LINES` `FILE_SKIP_EMPTY_LINES`
`LOCK_*` `SORT_*` `COUNT_*` `ENT_*` `JSON_PRETTY_PRINT` `JSON_UNESCAPED_*` `M_*` `E_*`
`PREG_*` `STR_PAD_*` `ARRAY_FILTER_USE_*` `CASE_LOWER/UPPER`，以及 `define()` / `defined()` /
`constant()`。

`strlen()` 返回 **UTF-8 字节数**（和 PHP 一致，二进制安全）；`substr()` / `strpos()` 按
UTF-16 字符计数，处理中文请用 `mb_substr` / `mb_strlen`。

## 明确未实现

完整清单与"为什么"见 `docs/PHP-COVERAGE.md`（可跑 `python3 tools/php_coverage.py` 复核）。
到 0.9.13 为止还缺的是这几类：

- **需要引擎作用域**：`compact()` / `extract()` / `get_defined_vars()`、
  `func_get_args()` / `func_num_args()` / `func_get_arg()`。JS 不把局部变量列表交给函数，
  用 ES6 剩余参数 `function f(...args)` 代替。
- **需要外部库**：`gzcompress` 系（zlib）、`gethostbyname`/`fsockopen` 系（socket 层）、
  `get_headers`。JHP 除 QuickJS 外不引第三方库，这几类请写扩展或交给外部进程。
- **语义不适用**：`proc_open`/`proc_close`（只有一次性捕获输出的 `exec`/`shell_exec`）、
  `interface_exists`（JS 无 interface）、`crypt`（用 `password_hash`）、`metaphone`（用 `soundex`）。
- `flock()`：保留函数名但始终返回 `false`（文件锁未接进运行时）。
- 引用传递（`&$x`）：JS 没有引用，数组/对象天然共享。
- `ext\jhp_pdo`、`jhp_curl`、`jhp_gd`、`jhp_openssl` 尚未提供；HTTP 客户端请用宿主能力或在扩展里实现。
- 输出压缩、OPcache 之类的字节码缓存（模板编译缓存已覆盖大部分收益）。

## 0.9.13 补充（PHP 手册对位）

- **字符串是 UTF-8 文本，不是字节数组。** `strlen("中文")` = 6（与 PHP 的 UTF-8 字节数一致），
  `bin2hex()` 走 UTF-8 字节视图；`hex2bin()` 拼出的必须是合法 UTF-8，非法字节会被
  QuickJS 替换成 U+FFFD——运行时没有"非法字节串"这种值。
- **`mb_convert_encoding()` 是码点级转换。** 目标字符集表示不了的字符变成 `?`，
  结果仍是 UTF-8 文本；不存在把 Latin-1 原始字节交回脚本的路径。
- **模板里的 `function` 声明可以被名字查到（0.9.17 起）。** 模板体仍是 `(function(){ ... })()`，
  但编译器会在程序开头发布一份声明清单，`function_exists('f')`、`is_callable('f')`、
  `call_user_func('f')`、`array_map('f', …)` 因此照 PHP 一样工作（声明前查询也为 true，
  因为 JS 会提升声明）；注册表是每请求的，`shutdown` 清空，不会串到别的请求。
  仍然不挂到 `globalThis`，所以直接写 `globalThis.f` 会拿到 `undefined`。
- **`mb_check_encoding()` 只对 UTF-8/ASCII 有意义**：其它单字节字符集一律返回 `true`
  （任何字节序列都能当单字节字符集解释）。
- `chown()` 在 Windows 上恒为 `false`（无法用这种方式改属主）；`readlink()` 在 Windows
  走 `GetFinalPathNameByHandleA`，返回的是最终路径而不是链接目标原文。

## 0.9.4 补充

- 闭合标签后紧跟的一个换行（`\n` 或 `\r\n`）被丢弃，与 PHP 一样：`js?>` 之后的空行不属于输出。
- `header()` 的 name/value 含 CR/LF（或 name 含 `:`）时直接返回 false，避免响应头注入；
  PHP 8 的 `header()` 同样拒绝换行。
- `ini_set()` 在启动后写入**线程局部**覆盖层，`ini_get()` 先查覆盖层再查全局 ini；
  全局 ini 在启动后只读，因此多 worker 并发 `ini_set` 不会互相踩踏。
- `jhp_startup()` 是原子的一次性初始化：多个线程同时建引擎时只有一个线程解析 ini、
  加载扩展，其余线程等它完成（此前有竞争）。
- `include` 后面没有路径（如 `echo include`）现在是编译错误 `empty include path`；
  此前这种写法会让编译器原地打转。

## 0.9.17 补充（PHP 行为对拍）

- **`tests/conformance/`**：269 条「同一表达式，PHP 与 JHP 必须同一答案」用例，
  期望值由真 PHP 生成（`tools/gen_conformance.php`），`ctest` 里的 `conformance`
  测试逐条 diff；CI 另跑一次带明细的版本。差异不再是"看起来差不多"。
- **`json_encode()` 与 PHP 同形**：默认把 `/` 转成 `\/`、非 ASCII 转成 `\uXXXX`，
  `JSON_UNESCAPED_UNICODE` / `JSON_UNESCAPED_SLASHES` / `JSON_HEX_TAG|AMP|APOS|QUOT` /
  `JSON_FORCE_OBJECT` / `JSON_PRETTY_PRINT` 都生效。要"人类可读的中文 JSON"记得加
  `JSON_UNESCAPED_UNICODE`——PHP 默认也不加。
- **`print_r()` 带 `Array\n(` 头**，嵌套同理；`var_export()` / `var_dump()` 未变。
- **`gettype()`** 返回 `integer` / `double` / `string` / `array` / `object` / `boolean` / `NULL`
  （此前数字一律 `number`）。JS 值本身没有 int/float 之分，按是否为整数判断。
- **`round()`** 支持第三个参数 `PHP_ROUND_HALF_DOWN/EVEN/ODD`。
- **`preg_replace($limit)`**、**`preg_split($limit, $flags)`**、**`preg_grep()` 保留键**
  与 PHP 一致；`$1` 反向引用在 `$limit` 路径下也正确展开。
- **`mbstring` 扩展**新增 `mb_convert_case()`、`mb_internal_encoding()`、
  `mb_substr_count()` 和 `MB_CASE_*` 常量；内部编码恒为 UTF-8。
- **`hex2bin()` 返回真正的 UTF-8 文本**（字节序列按 UTF-8 解码），非法字节仍是 U+FFFD；
  **`base64_decode($s, true)`** 严格模式对非法输入返回 `false`。
- **`html_entity_decode()` 单遍解码**：`&amp;quot;` 得到 `&quot;`，不会再解成 `"`。

## 0.9.15 补充（补齐手册函数面）

- `crypt()` 支持 `$1$`/`$5$`/`$6$`（含 `rounds=`），输出与 PHP 8.1 逐字节一致；
  新增 `sha512()`。
- 压缩族 `gzcompress`/`gzuncompress`/`gzencode`/`gzdecode`/`gzdeflate`/`gzinflate`
  自带 inflate/deflate，不链接 zlib；载荷以 **base64 文本**跨界（JHP 字符串是 UTF-8，
  没有字节串），落盘后可直接 `gzuncompress(file_get_contents(...))` 读回来。
- 新增 socket 层：`fsockopen`/`pfsockopen` 的句柄接进统一文件句柄表，
  `fread`/`fwrite`/`stream_get_contents`/`fclose` 都能用；`gethostbyname`/
  `gethostbyaddr`/`checkdnsrr`（A/AAAA/ANY）；`get_headers()` 与
  `file_get_contents("http://…")` 走内置 http 客户端（GET/HEAD/POST、chunked、
  最多 5 次跳转）。**没有 TLS：`https://` 返回 `false`。**
- `proc_open()`/`proc_close()` 用 `popen` 实现，支持把 stderr 合进同一条管道
  （`2 => ['pipe','w']`）；不支持写 stdin 与 `proc_get_status()`。
- `compact('a','b')` 由编译器展开成对象字面量（局部变量也取得到），
  `extract()`/`get_defined_vars()` 以全局命名空间为准；
  `func_get_args()`/`func_num_args()`/`func_get_arg(n)` 由编译器展开成所在函数的
  `arguments`，模板顶层安全返回 `[]`/`0`/`false`。
- `interface_exists()` 配合 `jhp_declare_interface()`：JS 没有接口，按登记表判断。
- `metaphone()` 是 JS 实现，2048 词表上与 PHP 98.3% 一致（`-ough/-ight` 等特例除外）。

## 0.9.3 补充（嵌入 SAPI）

- `libjhp` 的 `sapi.name` 是 `embed`，与 `apache` 一样使用虚拟 cwd：脚本里的相对路径按
  root/脚本目录解析，不会 `chdir`，多 worker 并行安全。
- 嵌入层不实现 `getallheaders()` 之外的特殊行为，请求头按 CGI 规则映射成 `HTTP_*`，
  `Content-Type`/`Content-Length`/`Host` 走专用变量。
- `values` 里的 ini 覆盖在启动后写入，只影响之后创建的 runtime；`max_execution_time`
  之类的请求级键仍然按请求读取。
- 引擎与线程绑定：在同一线程内可以先 `jhp_engine_free` 再 `jhp_engine_new`，但不能跨线程传递。

## 0.9.2 补充

- `if (cond) echo ...;` / `else echo ...;` / `while (cond) echo ...;` 这类单语句写法
  现在和带花括号一样会被改写成 `echo(...)`；`print_r` / `printf` 仍按普通调用处理。
- `hash()` / `hash_hmac()` 支持 `md5` `sha1` `sha256` `sha512`（0.9.17 补上 sha512）；
  `sha384`/`sha224` 等未内置的算法返回 `false`（不再静默退化成 sha256），
  `hash_hmac()` 也不再忽略算法名。
- 新增 `serialize()` / `unserialize()`（PHP 文本格式，对象拍平成关联数组）、
  `addslashes()` / `stripslashes()`、`strtr()`、`chunk_split()`、`strpbrk()`、
  `array_diff()` / `array_intersect()` / `array_merge_recursive()` / `uasort()` / `uksort()`。
- 上传：`$_FILES[*].tmp_name` 指向 `sys_get_temp_dir()/jhp-upload-<随机>`，
  新增 `is_uploaded_file()` / `move_uploaded_file()`；请求结束仍未被移走的临时文件会被删除。
- `jhp_apcu`：删除/过期改用墓碑标记，线性探测不会因为中间出现空槽而漏掉后续键；
  `APCU_VERSION` 升到 3，旧共享段会被自动重建。
- Windows：`dirname("C:/a")` 返回 `C:/`；扩展加载失败会带上 `LoadLibrary` 错误码；
  `jhp-win.exe` 出错时弹消息框（和 `php-win.exe` 一致）。
