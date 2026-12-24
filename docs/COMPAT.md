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

**变量写法**：`$name`、`$arr['k']`、`$arr[] = $v`（追加）、`$a . $b` 拼接、`.=` 追加赋值
都按 PHP 的意思工作，模板里不需要改写。

`$` 名字就是合法的 JS 标识符，`$x` 与 `x` 是两个不同的变量（`$x = 1` 不会创建 `x`）——
从 PHP 迁过来的代码整体带 `$`，所以无需翻译；新写的 JS 风格代码则不带 `$`。

**语法对位（0.9.18 起）**

| PHP 语法 | JHP | 说明 |
| --- | --- | --- |
| `['k' => 1, 'j' => 2]` / `array('k' => 1)` | 编译成对象字面量 | 纯 `0..n-1` 键编译成数组字面量 |
| `foreach ($a as $v)` / `foreach ($a as $k => $v)` | 编译成 `for...in` + 逐项取值 | 按值遍历；对象元素仍是引用 |
| `foreach (...): ... endforeach;` | 同上 | 可跨 `<?js ... js?>` 分块，`endforeach;` 编译成 `}` |
| `if (...): ... elseif (...): ... else: ... endif;` | `if (...) { } else if (...) { } else { }` | 同样可跨块 |
| `while (...): ... endwhile;`、`for (...): ... endfor;`、`switch (...): ... endswitch;` | 对应 `{ }` | `case`/`default` 与 JS 一致 |
| `"$name"`、`"{$a['k']}"`、`"$a[k]"`、`"$o->p"` | 编译成 `字符串 + 变量` 连接 | 单引号不插值；`\$` 保持字面量；单个插值也是字符串（`"$n"` 是 `"5"`） |
| `$a . $b`、`$a .= $b` | `+`、`+=` | 无空格且右侧是标识符的 `.` 视为 JS 成员访问（`$a.length`） |
| `$a[] = $v` | `($a = $a \|\| []).push($v)`，未定义时自动建数组 | 与 PHP 的自动建索引一致 |
| `echo (expr), $b;` | `echo((expr), $b)` | `echo(...)` 后不跟逗号时仍是普通函数调用 |

**仍是 JS 的地方**：`->` 与 `?->` 会被翻译成 `.` / `?.`（`$this` 也别名成 `this`），
但 `Foo::bar` 这种静态访问要写成 `Foo.bar`；`&&`/`||` 与 `and`/`or` 都可用；`===` 与 `==`
的差别与 JS 相同。

**未初始化变量**：PHP 读未赋值的变量只发 `E_WARNING`/`E_NOTICE` 并当 `null`，
JS 里读未声明的标识符是 `ReferenceError`。所以模板里请先写 `$sum = 0;` 再累加；
「安全导航」用 `($x ?? 0)` 也要求 `$x` 已声明。数组元素（`$a['missing']`）照旧返回 `undefined`，
与 PHP 的 `null` 观感一致。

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

`strlen` `substr` `strpos` `stripos` `strrpos` `str_ireplace`
`str_pad` `str_split` `strstr` `stristr` `strtolower` `strtoupper` `ucfirst` `lcfirst`
`ucwords` `trim` `ltrim` `rtrim` `explode` `implode`/`join` `nl2br` `htmlspecialchars`
`html_entity_decode` `strip_tags` `sprintf` `vsprintf` `substr_count` `wordwrap` `sprintf`
`sprintf` `chr` `ord` `strrev` `similar_text`
`soundex` `metaphone`(缺省未实现) `strcmp` `strcasecmp` `strncmp` `levenshtein` `quotemeta`
`str_word_count`

**正则**：`preg_match`/`preg_match_all` 的 `$matches` 在 JS 里没有引用传参，调用前要先声明
一个数组再传入：`var m = []; preg_match('/x(\d+)/', s, m);`。

**差异**：只支持 UTF-8 字节语义的 `strlen`；多字节计数请用 `mb_strlen`（`jhp_mbstring.dll`）。

**改用 JS 写法**（这些名字 JHP 不提供，语义与内建完全一致）：
`str_repeat`→`s.repeat(n)`、`str_contains`/`str_starts_with`/`str_ends_with`→
`includes`/`startsWith`/`endsWith`。

`str_replace()` 例外，0.9.26 起提供：它的数组搜索/替换、按序替换、`&$count` 出参与
"空针跳过"都不是 `String.prototype.replaceAll()` 能表达的。

**转义**：字符串字面量按 **PHP 规则**解释（0.9.17 起），`"/\s+/"` 就是 PHP 里的那个正则，
不需要写成 `"/\\s+/"`。编译器会把每个 `'…'`/`"…"` 重写成等价的 JS：
未知转义保留反斜杠（`"\s"` 两个字节）、`\e` 是 ESC、`\xHH` 与八进制转义按**字节**处理
（`"\xc3\xa9"` 合成一个 `é`，`strlen` 与 PHP 一致）、`\uHHHH` 保持字面量
（PHP 只认 `\u{...}`）。反引号模板串不参与改写。

## 数组

`array_keys` `array_values` `array_merge` `array_slice` `array_splice` `array_search`
`array_key_exists` `array_key_first` `array_key_last` `array_flip` `array_unique`
`array_filter` `array_map` `array_reduce` `array_walk`
`array_sum` `array_product` `array_reverse` `array_combine` `array_fill`
`array_pad` `array_chunk` `array_column` `array_splice` `array_product` `array_rand`
`in_array` `count` `sort` `rsort` `usort` `asort` `arsort` `ksort` `krsort`
`krsort` `asort` `arsort` `range` `shuffle` `array_rand` `max` `min`
`current` `reset` `end` `next` `prev` `key` `array_is_list` `array_key_first` `array_key_last`

**差异**：PHP 的「关联数组」在 JHP 里就是普通对象或数组；`sort()` 等原地函数接受数组对象。

**改用 JS 写法**：`array_push`/`array_unshift`→`push`/`unshift`（返回新长度，与 PHP 相同）、
`array_pop`/`array_shift`→`pop`/`shift`（空数组给 `undefined`，PHP 给 `null`）。

## 数学与进制

**与 JS 完全同义的不提供别名**，直接写 JS 内建（清单：`tools/js-native-map.txt`）：

| PHP | 改成 |
| --- | --- |
| `abs` `ceil` `floor` `sqrt` `pow` `exp` `log10` `log2` `log1p` `expm1` | `Math.abs` … `Math.expm1` |
| `sin` `cos` `tan` `asin` `acos` `atan` `atan2` `sinh` `cosh` `tanh` `asinh` `acosh` `atanh` | `Math.sin` … `Math.atanh` |
| `fmod` | `a % b` |
| `hypot` | `Math.hypot(a, b)` |
| `pi()` | `Math.PI` |
| `lcg_value()` | `Math.random()` |
| `is_nan` `is_finite` `is_infinite` | `Number.isNaN` / `Number.isFinite` / `!Number.isFinite` |

**仍然提供同名函数**（语义与 JS 不同，或 JS 没有）：`round`（HALF_UP + precision + 四种
取整模式，`Math.round` 对负数是往 +∞ 舍）、`max`/`min`（接受数组）、`rand`/`mt_rand`
（区间）、`mt_srand`/`mt_getrandmax`、`intdiv`/`fdiv`（除零语义）、`deg2rad`/`rad2deg`、
`decbin` `bindec` `dechex` `hexdec` `decoct` `octdec` `base_convert`（进制转换）、`log(x, base)`。

## 类型与判断

`isset` `empty` `is_object` `is_callable` `is_numeric` `is_scalar` `is_iterable`
`gettype` `settype` `intval` `floatval` `strval` `boolval` —— 同名。

**改用 JS 写法**：`is_array`→`Array.isArray(v)`、`is_string`→`typeof v === 'string'`、
`is_bool`→`typeof v === 'boolean'`、`is_int`/`is_integer`→`Number.isInteger(v)`、
`is_float`/`is_double`→`typeof v === 'number' && !Number.isInteger(v)`、`is_null`→`v == null`
（同时覆盖 `undefined`）。

## JSON / 正则 / URL

| 类别 | 函数 |
| --- | --- |
| JSON | `json_encode` `json_decode` `json_last_error`（`JSON_PRETTY_PRINT` 等常量已提供） |
| 正则 | `preg_match` `preg_match_all` `preg_replace` `preg_replace_callback` `preg_split` `preg_quote` `preg_grep` |
| URL | `urlencode` `urldecode` `parse_url` `parse_str` `http_build_query`（`rawurlencode`/`rawurldecode` 用 `encodeURIComponent`/`decodeURIComponent`，字符集与 PHP 相同） |

## 文件系统

`file_get_contents` `file_put_contents` `fopen` `fclose` `fread` `fwrite` `fgets` `feof`
`file_exists` `is_file` `is_dir` `mkdir` `rmdir` `unlink` `rename` `copy` `filesize`
`filemtime` `basename` `dirname` `pathinfo` `realpath` `scandir` `glob` `tempnam` `sys_get_temp_dir`
`readfile` `fpassthru` —— 同名，落在 `__jhp.readFile/writeFile` 等原生函数上。
`flock()` 存在但恒返回 `false`。

## 日期与时间

`time` `microtime` `date` `gmdate` `mktime` `gmmktime` `strtotime` `checkdate` `date_default_timezone_set`
`date_default_timezone_get` —— `date()` 支持 `Y y m n d j H G h g i s A a D l N w j S z W o
t L U e T I O P Z c r u v` 等格式符。

**时区**：`date_default_timezone_set()` 真的生效，`date()`/`mktime()`/`strtotime()`/
`getdate()` 都按默认时区解释墙钟时间。Windows 上没有 tzdata，所以 JHP 自带一张
时区表（约 60 个常用区，含 UTC/Etc、欧洲各国、中国/日韩/东南亚、澳新、南北美主要
城市），对美国/欧盟/澳/新/以色列按现行规则计算夏令时，其余按标准时间偏移。表外的
标识符会被拒绝（返回 `false`，与 PHP 对未知标识符的行为一致），历史时区变迁
（如 1991 年以前中国的夏令时、2007 年以前美国的起止日期）不还原。默认时区取
`date.timezone` ini，未设置时为 `UTC`，与进程所在机器的 TZ 无关；`strtotime()` 不调用
`Date.parse()`（那会读机器的 TZ），字符串解析由自带的解析器完成：`YYYY-MM-DD`、
`YYYY/MM/DD`、`MM/DD/YYYY`、`DD.MM.YYYY`、`YYYYMMDD[HHMMSS]`、`5 Mar 2026`、
`Mar 5, 2026`、裸 `HH:MM[:SS]`、`+1 day` 这类相对后缀；认不出的字符串返回 `false`。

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
| `ext\php_mysqli.dll`（+ mysqlnd） | `ext\jhp_mysqli.dll`（自带协议实现，见下） |
| `mail()`（核心；Unix 走 sendmail，Windows 走 SMTP） | `ext\jhp_mail.dll` 的 `mail()`（SMTP 或写 .eml） |

## 魔术常量与 include

- `__FILE__` `__DIR__` `__LINE__` 在编译期替换成当前模板的路径/目录/行号，
  出现在 `echo`、表达式里都能用。
- `include` / `require` / `*_once` 后跟**字面量**，或由字面量与 `__DIR__`/`__FILE__`
  用 `+` 拼出的常量表达式（如 `require_once __DIR__ + '/lib.jhp'`），都在编译期内联，
  与被包含文件共享作用域（函数、变量可见），只编译一次并按 mtime 缓存。
- 其它运行期才能算出的路径（变量、函数返回值）编译成 `__jhp.include(expr, from)`：
  文件在独立的全局作用域里执行，看不到调用方的局部变量；`*_once` 的语义由
  `__jhp.includeOnce` 维护，判重键是**解析后的路径**。文件不存在时 `include` 返回 0
  （`require` 抛错）。
- 两种形式的查找顺序一致：绝对路径 → 发起 include 的文件所在目录 → `jhp.include_path`
  （`;` 分隔）→ 主脚本目录 → cwd。0.9.24 及以前，动态路径只按主脚本目录解析，
  所以被包含文件里的 `include $x` 相对路径会走错。

## 常量

`PHP_EOL` `PHP_INT_MAX` `PHP_INT_SIZE` `PHP_OS` `PHP_OS_FAMILY` `PHP_FLOAT_*` `PATH_SEPARATOR`
`DIRECTORY_SEPARATOR` `FILE_APPEND` `FILE_IGNORE_NEW_LINES` `FILE_SKIP_EMPTY_LINES`
`LOCK_*` `SORT_*` `COUNT_*` `ENT_*` `JSON_PRETTY_PRINT` `JSON_UNESCAPED_*` `M_*` `E_*`
`PREG_*` `STR_PAD_*` `ARRAY_FILTER_USE_*` `CASE_LOWER/UPPER`，以及 `define()` / `defined()` /
`constant()`。

`strlen()` 返回 **UTF-8 字节数**（和 PHP 一致，二进制安全）；`substr()` / `strpos()` 按
UTF-16 字符计数，处理中文请用 `mb_substr` / `mb_strlen`。

## 扩展：jhp_mysqli

PHP 的 mysqli 是 libmysqlclient/mysqlnd 的一层壳；JHP 不链接任何 MySQL 库，`ext/mysqli/mysqli.c`
自己实现握手、认证和 text protocol 结果集，所以行为和能力边界要说清：

| 能用的 | 说明 |
| --- | --- |
| 连接与查询 | `mysqli_connect`（含 ini 默认值 `mysqli.default_host` / `default_user` / `default_pw` / `default_port`）、`mysqli_query`、`mysqli_real_query`、`mysqli_select_db`、`mysqli_ping`、`mysqli_set_charset`、`mysqli_close` |
| 取值 | `mysqli_fetch_assoc` / `_row` / `_array`（`MYSQLI_ASSOC`=1、`MYSQLI_NUM`=2、`MYSQLI_BOTH`=3）/ `_object`、`mysqli_num_rows`、`mysqli_num_fields`、`mysqli_data_seek`、`mysqli_free_result` |
| 状态 | `mysqli_error` / `mysqli_errno` / `mysqli_insert_id` / `mysqli_affected_rows` / `mysqli_get_server_info` / `mysqli_get_host_info` / `mysqli_get_client_info` / `mysqli_connect_error` / `mysqli_connect_errno` |
| 事务 | `mysqli_begin_transaction` / `mysqli_commit` / `mysqli_rollback` / `mysqli_autocommit` |
| 转义 | `mysqli_real_escape_string`（同义名 `mysqli_escape_string`） |

- 值是**字符串**，SQL `NULL` 是 `null`：和 PHP mysqli 不开 `MYSQLI_OPT_INT_AND_FLOAT_NATIVE`
  时一致（`id` 是 `"1"` 而不是 `1`）。句柄是普通对象 `{__type:'mysqli'|'mysqli_result', id}`，
  最多 16 个连接、64 个结果集同时存在。
- 认证：`mysql_native_password` 与 `caching_sha2_password` 的快路径都支持；
  `caching_sha2` 的**全量认证**需要 RSA 公钥或 TLS，JHP 没有 TLS，所以这一步直接报错并提示
  改用 `mysql_native_password` 账户。MariaDB 与 MySQL 5.7 默认就能连。
- 错误模型等于 `mysqli_report(MYSQLI_REPORT_OFF)`：失败返回 `false`，错误落在
  `mysqli_errno()` / `mysqli_error()`（连接阶段是 `mysqli_connect_errno()` / `mysqli_connect_error()`），
  不抛异常，也没有 `mysqli_report()` 开关。
- 请求结束时未关闭的连接/结果集会像 PHP 的资源一样被清掉，socket 不会泄漏到下一个请求。
- **未实现**：预处理语句与二进制协议（`mysqli_stmt_*`、`mysqli_prepare`）、
  `mysqli_multi_query` 的多结果集遍历（多余结果会被丢弃以保证连接可继续用）、
  `mysqli_store_result` / `use_result` 的分离、异步查询、`MYSQLI_OPT_*` 选项、SSL。
- 对拍：`tests/mysqli_parity.php`（PHP）与 `tests/cases/mysqli_parity.jhp`（JHP）打印同一份
  27 行报告，`python3 tools/mysqli_smoke.py` 逐字节比较，当前完全一致。

## 扩展：jhp_mail

PHP 的 `mail()` 是核心函数：Unix 上把信交给 `sendmail`，Windows 上用一个极简 SMTP 客户端。
JHP 没有 sendmail，也没有第三方 MTA 库，所以 `ext/jhp_mail` 自己实现 SMTP 客户端，
`mail()` 的签名与 PHP 相同：

```js
mail("Bob <bob@example.test>", "主题", "正文",
     "From: JHP <jhp@example.test>\nCc: carol@example.test\nBcc: dave@example.test");
mail_last_error();   // 上一次失败的原因，成功时是空串
```

| ini 键 | 说明 |
| --- | --- |
| `mail.transport` | `smtp`（默认）或 `file`（把信写成 `<mail.save_dir>/<时间戳>-<随机>.eml`） |
| `mail.smtp_host` / `mail.smtp_port` | 默认 `127.0.0.1:25`；也认 PHP 的 `SMTP` / `smtp_port` |
| `mail.smtp_user` / `mail.smtp_pass` | 需要认证时填；也认 `auth_username` / `auth_password`、`smtp_username` / `smtp_password` |
| `mail.smtp_auth` | `auto`（默认，服务器支持哪个用哪个）/ `plain` / `login` / `none` |
| `mail.helo` | EHLO 名字，默认 `localhost` |
| `mail.from` / `mail.from_name` | 信封发件人与 `From:` 头；也认 `sendmail_from` |
| `mail.timeout` | 秒，默认 10 |
| `mail.auto_mime` | 1 = 正文非 ASCII 且调用方没给 `Content-Type` 时补 `MIME-Version` / `charset=UTF-8` / `8bit`（默认 0，和 PHP 一样不补） |
| `mail.save_dir` | `transport=file` 的落地目录 |

- 收件人来自 `$to` 与附加头里的 `Cc:` / `Bcc:`；`Bcc:` 会从发出的头里删掉，只留在 RCPT 里。
  `From:` 头存在就用它做信封发件人，否则依次看 `$additional_params` 的 `-f addr`、`mail.from`。
- 与 PHP 一致的地方：`To:` / `Subject:` / 附加头 / 空行 / 正文的排列顺序，点填充前的
  CRLF 归一，`$message` 末尾没有换行也会补一个；`-f` 之外的 `$additional_params` 只对 sendmail 有意义，
  这里忽略。
- 安全：收件人、主题、任意头值里出现裸 CR/LF 一律拒绝（`mail()` 返回 `false`，`mail_last_error()`
  说明是头注入），地址里也不能有空格、尖括号、逗号。
- **未实现**：TLS（`mail.smtp_secure=ssl|tls|starttls` 会直接报错，因为 JHP 没有 TLS 栈）、
  8BITMIME 以外的 SMTP 扩展协商、`DSN`、附件与 MIME 编码（自己拼头，或把正文换成 base64 后
  指定 `Content-Transfer-Encoding`）。
- 对拍：`tests/mail_parity.php` 让 PHP 走 `sendmail_path` 捕获它真正写出的字节，
  `tests/cases/mail_parity.jhp` 用文件传输写出同一封信，`tools/mail_smoke.py` 逐行比较；
  `tools/smtp_sink.py` 是一个本地 SMTP 接收器，用来验证握手、AUTH、信封和点填充。

## 明确未实现

完整清单与"为什么"见 `docs/PHP-COVERAGE.md`（可跑 `python3 tools/php_coverage.py` 复核）。
按 0.9.26 的实测复核，现在剩下的只有这几类：

- **引擎作用域的半实现**：`compact()` / `extract()` / `get_defined_vars()` /
  `func_get_args()` 系能工作，但靠编译器改写（`__jhp_compact`、剩余参数），只在模板
  顶层与普通函数里可靠；`eval`、箭头函数、`with` 之类的动态作用域拿不到。要绝对可靠的
  写法是显式传数组，或 `function f(...args)`。
- **没有对应语义**：`umask()`（进程级 setter 对多 worker 无意义）、`pcntl_*`（JHP 不用
  子进程）、`dl()`（扩展由 ini 的 `extension=` 加载）、`set_include_path` 类的运行时改写
  （`include_path` 只在启动时读一次）。
- **引用传递（`&$x`）**：JS 没有引用，数组/对象天然共享；`exec()` 的出参要传对象，
  见 `docs/MANUAL.md` 的"标准库参考 / 进程"。
- `flock()`：保留函数名但始终返回 `false`（文件锁没有接进运行时）。需要互斥时用
  APCu 的原子 `apcu_add()`/`apcu_inc()`，或把临界区交给宿主的单 worker 队列。
- **扩展缺口**：`ext\jhp_pdo`、`jhp_curl`、`jhp_gd`、`jhp_openssl` 未提供；HTTP 客户端用
  内置 `file_get_contents('http://…')` / `httpFetch()`，TLS 由宿主（Caddy/nginx/Apache）
  终结。
- 输出压缩（`zlib.output_compression`）、OPcache 之类的字节码缓存（模板编译缓存已覆盖
  大部分收益）。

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

- **`tests/conformance/`**：243 条「同一表达式，PHP 与 JHP 必须同一答案」用例，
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
