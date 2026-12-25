# JHP 手册

本手册对应 **JHP 0.10.1**。它讲三件事：怎么把 JHP 跑起来、模板里能写什么、以及 PHP 那一套
功能在 JHP 里叫什么名字。

0.10.0 是一条分界线：**JHP 不再翻译 PHP 语法**。块里的代码原样交给 QuickJS，所以模板里写的
是 JavaScript；PHP 只提供**功能层的对标**——JS 里没有的东西（会话、上传、`serialize`、
`gzcompress`、`preg_*`、`mysqli`、`mail`、带时区表的 `date()`……）按 PHP 的语义实现，函数名也
照 PHP 取，方便直接翻 PHP 手册。JS 里已经有的写法不再包一层。

目录

1. [设计原则](#1-设计原则)
2. [安装与构建](#2-安装与构建)
3. [运行方式（五种 SAPI）](#3-运行方式五种-sapi)
4. [模板语法](#4-模板语法)
5. [配置](#5-配置)
6. [语言层：写的是 JavaScript](#6-语言层写的是-javascript)
7. [请求与响应](#7-请求与响应)
8. [函数库](#8-函数库)
9. [会话](#9-会话)
10. [APCu 共享缓存](#10-apcu-共享缓存)
11. [内置扩展：mysqli / mbstring / mail / demo](#11-内置扩展)
12. [错误处理与行号映射](#12-错误处理与行号映射)
13. [编译缓存与性能](#13-编译缓存与性能)
14. [嵌入宿主（libjhp）](#14-嵌入宿主libjhp)
15. [写扩展（jhp_module ABI）](#15-写扩展jhp_module-abi)
16. [从 PHP 迁移：清单与 FAQ](#16-从-php-迁移清单与-faq)
17. [附录：全局函数索引](#17-附录全局函数索引)

---

## 1. 设计原则

四条，决定了后面所有细节：

**（一）标签是 JHP 的，代码是 JavaScript 的。**
`<?js … js?>` 是 JHP 自己的标签；两侧之间的内容一个字节都不改写。编译器只做四件事：切标签、
把文本变成 `__jhp.write("…")`、记录行号映射、收集顶层函数名（供 `function_exists()` 用）。

**（二）PHP 只出现在函数层。**
判断标准是“JavaScript 有没有等价写法”：

| 情况 | 处理 | 例子 |
|---|---|---|
| JS 有等价写法 | **不提供**，用 JS 写 | `str_replace` → `replaceAll`；`array_push` → `push`；`is_array` → `Array.isArray`；`abs` → `Math.abs` |
| JS 有写法但语义不同 | 提供 PHP 版本，并说明差异 | `strlen()` 数字节；`serialize()` 输出真 PHP 文本格式；`date()` 用自己的时区表 |
| JS 完全没有 | 按 PHP 语义实现 | 会话、上传、`gzcompress`、`preg_*`、`mysqli`、`mail`、`number_format`、`password_hash` |

**（三）不追求兼容现成的 PHP 模板。**
搬一个 PHP 模板过来要改写法（见 §16 的清单），改完就完全是 JS 了。反过来，正是这条让模板
能直接用 JS 的一切：箭头函数、解构、`class`、模板字符串、`Promise`、`Map`/`Set`、正则字面量。

**（四）一个请求一套全局。**
模板单元在全局作用域执行，`var`/`function` 落在全局对象上，所以被包含的文件能看见调用方的
顶层变量（`header.jhp` 用 `$title` 这种最经典的写法），也所以 `function_exists()` 能看到它们。

---

## 2. 安装与构建

### 2.1 依赖

- C11 编译器（MSVC 2019+ / GCC 9+ / Clang 12+）；
- CMake 3.16+；
- Python 3（只在取依赖与跑工具时用）；
- QuickJS **源码**：`tools/fetch_deps.py` 从官方源取到 `third_party/quickjs`，不 vendored 进仓库。

zlib、MD5/SHA-1/SHA-256/SHA-512、HTTP 客户端、SMTP 客户端、FastCGI、multipart 解析全部自带，
**不链接任何第三方库**，也不需要 PHP。

### 2.2 Linux / macOS

```bash
python3 tools/fetch_deps.py
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build            # 40/40
```

产物在 `build/bin`：`jhp`、`jhp-cgi`、`jhp-fpm`、`libjhp8ts.so`、`ext/*.so`、`jhp.ini`。

### 2.3 Windows（MSVC x64，主目标）

```powershell
python tools\fetch_deps.py
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
tools\package_win.ps1 -Build build\bin\Release    # dist\jhp-0.10.1-win64.zip
```

发布包是“PHP 式拆分”：薄前端 + 共享运行时。

```
jhp.exe  jhp-cgi.exe  jhp-fpm.exe  jhp-win.exe  jhpdbg.exe
jhp8ts.dll                      ← 真正的运行时（线程安全版）
jhp8apache2_4.dll               ← Apache 模块（-DJHP_BUILD_APACHE=ON 时）
libjhp.dll                      ← 嵌入用
ext\jhp_apcu.dll jhp_mail.dll jhp_mbstring.dll jhp_mysqli.dll jhp_demo.dll
jhp.ini  jhp.ini-production  jhp.ini-development  LICENSE  LICENSE-QuickJS.txt
```

`-DJHP_THREAD_SAFE=OFF` 时运行时改名为 `jhp8`（nts）。**不要**在 nts 运行时上跑 Apache 模块或
Windows 的 FPM worker 线程——多线程共享一个非线程安全的 QuickJS 会崩。

### 2.4 构建选项

| 选项 | 默认 | 作用 |
|---|---|---|
| `CMAKE_BUILD_TYPE` | — | `Release` 建议开；`RelWithDebInfo` 适合排错 |
| `JHP_BUILD_APACHE` | `ON`（Windows）/ `OFF`（其它） | 是否编 Apache 模块；Linux 需要 httpd 头文件 |
| `JHP_THREAD_SAFE` | `ON` | 生成 `jhp8ts`；关掉则是 `jhp8` |
| `JHP_BUILD_EXTENSIONS` | `ON` | 编 `ext/` 下五个内置扩展 |

---

## 3. 运行方式（五种 SAPI）

### 3.1 CLI

```bash
jhp script.jhp                    # 直接跑
jhp -r 'echo(strtoupper("hi"), "\n");'
jhp -l script.jhp                 # 只查语法：No syntax errors detected …
jhp -i                            # 版本 + 生效的 ini
jhp -m                            # 已加载的扩展
jhp -c /etc/jhp                  # 指定 ini 目录
jhp -d memory_limit=256M a.jhp    # 临时改一项（可重复）
```

`jhp-win.exe` 是 GUI 子系统版本（无控制台，错误用对话框）；`jhpdbg.exe` 是诊断 shell，
支持 `:info`、`:modules`、`:ini`、`:help`。

### 3.2 CGI

```bash
SCRIPT_FILENAME=/srv/site/a.jhp REQUEST_METHOD=GET ./jhp-cgi
./jhp-cgi -f a.jhp                # 单发调试：不需要环境变量
```

`CONTENT_LENGTH` 超过 `post_max_size` 时直接回 `413`，不读 body。

### 3.3 FastCGI（`jhp-fpm`）

```bash
./jhp-fpm -l 127.0.0.1:9000 -w 4        # TCP，4 个 worker
./jhp-fpm -l unix:/run/jhp.sock -w 4    # UNIX socket
./jhp-fpm -c /etc/jhp -d display_errors=0
```

- POSIX 用 `fork()`，Windows 用线程；
- 支持 keep-alive（一个连接多请求）；
- `fpm.max_children`（ini）是 `-w` 的默认值。

nginx 配置见 README。

### 3.4 Apache 模块

```apache
LoadModule jhp8_module "C:/jhp/jhp8apache2_4.dll"
AddType application/x-httpd-jhp .jhp
<FilesMatch "\.jhp$">
    SetHandler application/x-httpd-jhp
</FilesMatch>
JHPIniPath "C:/jhp/jhp.ini"
```

线程化 MPM（`winnt`、`event`）下每个请求的“当前目录”是虚拟的：`jhp_request_resolve()` 会把
相对路径按脚本目录拼接，不 `chdir()`（进程级 cwd 会被并发请求互相踩）。

### 3.5 嵌入

见 §14。

---

## 4. 模板语法

### 4.1 标签

| 标签 | 语义 |
|---|---|
| `<?js … js?>` | 代码块，纯 JavaScript，可跨行 |
| `<?js … ?>` | 同上；关闭标签 `?>` 与 `js?>` 等价，混着用也行 |
| `<?= expr ?>` | 输出 `String(expr)` |
| `<?js= expr js?>` | 同上，`js` 前缀写法（`<?js= expr ?>` 也认） |

`?>` 这种短关闭是为一段 HTML 里频繁开关块准备的：

```
<?js for (const $r of $rows) { ?>
  <li><?= htmlspecialchars($r.name) ?></li>
<?js } ?>
```

注意事项：

1. **裸 `<? … ?>` 不认**，连同标签原样输出（PHP 也不认，只是它默认 `short_open_tag=Off`）。
2. 文本里的 `<?` 后面如果不是 `js` 或 `=`，也原样输出，不会吞掉后面的内容。
3. 关标签后紧跟的**一个换行**属于标签，不进输出（`\r\n` 算一个）。
4. **EOF 视为关闭**：`<?js` 没写 `js?>` 也能跑，和 PHP 一样。
5. 相邻两个块的代码会自动加分隔符：末尾是 `;`、`}`、`{`、`)`、`]`、`,` 时不加；
   末尾是 `//` 行注释时改加换行，避免注释吞掉后面的语句。
6. 找不到文件、读不了文件是**编译期**错误；语法错误是执行前 QuickJS 报的，页面会指出模板
   文件与行号（见 §12）。
7. `<?= … ?>` 里的表达式按 `String()` 转字符串，与 `echo()` 的标量规则一致；`null`/`undefined`
   输出空串。

### 4.2 例子

```
<?js
var $title = "订单 #" + id;
var $rows = [
    { id: 3, name: "铅笔" },
    { id: 1, name: "本子" },
];
?>
<h1><?= htmlspecialchars($title) ?></h1>
<ul>
<?js for (const $r of $rows) { ?>
  <li><?= $r.id ?> — <?= htmlspecialchars($r.name) ?></li>
<?js } ?>
</ul>
<p>生成于 <?= date("Y-m-d H:i:s") ?></p>
```

### 4.3 组合：`include_file()`

```js
include_file('layout/header.jhp');        // 相对当前文件
include_file('/srv/site/abs.jhp');        // 绝对路径
include_file_once('lib/db.jhp');          // 同一个解析路径只包含一次
```

- 返回**解析后的路径**（字符串），失败返回 `false`，不抛异常；
- `include_file_once()` 用解析后的路径去重，`a/inc.jhp` 与 `./a/inc.jhp` 算同一个；
- 相对路径的解析顺序：**当前正在执行的文件所在目录** → `jhp.include_path`（`;` 分隔，
  POSIX 也认 `:`）→ 主脚本目录 → cwd；
- “当前文件”由运行时的文件栈维护，嵌套多深都按各自所在目录算；
- 被包含文件是**独立编译单元**，有自己的行号映射；它的顶层 `var`/`function` 落在全局，
  所以调用方看得见；
- 深度上限 24 层（`JHP_MAX_INCLUDE_DEPTH`），超过抛 `include nesting too deep`。

不要写 `include 'a.jhp';`——那是语法错误，不是“不支持”。

---

## 5. 配置

### 5.1 ini 查找顺序

1. `jhp -c <path>`（可给文件或目录）、`jhp-cgi --ini`、`jhp-fpm -c`；
2. 环境变量 `JHP_INI`；
3. **可执行文件所在目录**的 `jhp.ini`（优先级高于 cwd，这点和 PHP 不同）；
4. 当前工作目录的 `jhp.ini`。

`-d key=value` 与 `ini_set()` 写的是线程局部覆盖层，不影响别的请求；`ini_get()` 读到的就是
覆盖后的值。键名可省 `jhp.` 前缀；`php.` / `PHP.` 前缀也认（方便照抄 PHP 配置）。

### 5.2 全部键（27 个）

| 键 | 默认 | 说明 |
|---|---|---|
| `extension_dir` | `ext` | 扩展 DLL/so 目录，相对 cwd，退到 ini 目录 |
| `include_path` | `.` | `include_file()` 的第二级搜索路径 |
| `doc_root` | `""` | 文档根：CGI/CLI 下写入 `$_SERVER.DOCUMENT_ROOT`，相对脚本路径在 cwd 找不到时的兜底基准；空则只用 cwd |
| `error_log` | `""` | 错误日志文件；空则写 stderr / SAPI 日志 |
| `log_errors` | `1` | 是否记日志 |
| `debug` | `0` | 打开后 `jhpdbg` 与扩展诊断输出更多信息 |
| `display_errors` | `1` | 是否把错误写进响应体 |
| `html_errors` | `0` | 错误页是否按 HTML 转义并包 `<br />` |
| `max_execution_time` | `30` | 秒；`0` 不限；超时在 JS 中断点抛出 |
| `memory_limit` | `128M` | **只管 JS 堆**（QuickJS runtime 的 malloc 上限） |
| `post_max_size` | `64M` | 请求体上限（含上传），超出回 413 |
| `http.max_response_size` | `32M` | HTTP 客户端读响应体的上限 |
| `zlib.max_output_size` | `64M` | 解压输出上限（防压缩炸弹） |
| `default_charset` | `UTF-8` | `Content-Type` 里的 charset |
| `output_buffering` | `0` | 非 0 时启动即 `ob_start()` |
| `expose_jhp` | `1` | 是否允许 `phpinfo()` 式信息（`jhpinfo()`） |
| `session.name` | `JHPSESSID` | 会话 cookie 名 |
| `session.save_path` | `""` | 会话文件目录；空则用系统临时目录（`/tmp`、`%TEMP%`），文件名为 `jhp-sess-<id>` |
| `session.gc_maxlifetime` | `1440` | 秒 |
| `session.cookie_lifetime` | `0` | 秒；0 = 会话 cookie |
| `session.auto_start` | `0` | `1` 时每个请求自动 `session_start()` |
| `date.timezone` | `""` | 空 = UTC。`date()`/`strtotime()` **只认它**，不读宿主 `TZ` |
| `error_reporting` | `E_ALL` | 位掩码或名字，如 `E_ALL & ~E_NOTICE` |
| `default_mimetype` | `text/html` | 未设 `Content-Type` 时的类型 |
| `cgi.fix_pathinfo` | `1` | `PATH_INFO` 拆分 |
| `template.cache` | `1` | 编译缓存开关 |
| `compile.check_mtime` | `1` | 用 mtime 判断缓存是否过期 |

扩展键（不写就用扩展自己的默认）：

| 键 | 默认 | 说明 |
|---|---|---|
| `fpm.listen` | — | `-l` 的默认值 |
| `fpm.max_children` | `4` | `-w` 的默认值 |
| `apcu.shm_size` | `2M` | APCu 共享段大小 |
| `mysqli.default_host` / `_user` / `_pw` / `_port` | — | `mysqli_connect()` 的默认参数 |
| `mail.transport` | `mail` | `mail` / `smtp` / `file` |
| `mail.smtp_host` / `_port` / `_user` / `_pass` / `_auth` / `_secure` | — | SMTP 参数；`_secure` 只认 `""`（不支持 TLS） |
| `mail.helo` / `mail.from` / `mail.from_name` / `mail.timeout` | — | SMTP 会话参数 |
| `mail.auto_mime` | `1` | HTML 正文自动转 multipart |
| `mail.save_dir` | `""` | `transport=file` 时的落盘目录 |

### 5.3 两份示例

`jhp.ini-production`：`display_errors=0`、`log_errors=1`、`apcu.shm_size=32M`、
`session.save_path=/var/lib/jhp/sessions`（目录要先建好并只给服务账号可写）。
`jhp.ini-development`：`display_errors=1`、`html_errors=1`、`apcu.shm_size=4M`、`debug=1`。

---

## 6. 语言层：写的是 JavaScript

### 6.1 直接可用

`var`/`let`/`const`、箭头函数、解构、默认参数、剩余参数、展开、`class`（`extends`、`get`、
`static`、私有字段看 QuickJS 版本）、模板字符串、`Map`/`Set`/`WeakMap`、`Promise`/`async`、
`JSON`、`Math`、`RegExp`、`Symbol`、`Proxy`、`BigInt`、`Intl`（QuickJS 的裁剪版）。

`$` 开头的标识符（`$title`、`$_GET`、`$this_is_a_name`）就是**普通变量名**，`$this` 不是关键字；
`var $x = 1` 与 `var x = 1` 是两个变量。

### 6.2 已删除：PHP 语法糖

这些是**语法错误**，因为没有它们 JavaScript 也能表达同样的意思：

| 删掉的 | 原因 | 改写 |
|---|---|---|
| `->`、`?->`、`$this` | JS 只有一个成员操作符 | `.`、`?.`、`this` |
| `foreach ($a as $k => $v)` | JS 有 `for…of` | `for (const [$k,$v] of Object.entries($a))` |
| `array(...)`、`['k' => 1]` | JS 有 `[]`、`{}` | `[...]`、`{ k: 1 }` |
| 替代语法 `if(): endif;`、`foreach(): endforeach;` 等 | JS 只有花括号 | `if (...) { }` |
| `$a[] = $v` | JS 有 `push` | `$a.push($v)` |
| 无括号 `echo $x;` | `echo` 是函数 | `echo($x)` |
| 双引号插值 `"$x"`、`"{$a['k']}"` | JS 有模板字符串 | `` `hi ${$x}` ``、`"hi " + $x` |
| `include`/`require` 语句 | 组合是函数调用 | `include_file()`、`include_file_once()` |
| `.__FILE__` / `__DIR__` / `__LINE__` | 运行期才知道 | `current_file()`、`current_dir()`、无（用错误页的行号） |
| `compact()`/`extract()`/`get_defined_vars()`/`func_get_args()` 族 | 依赖 PHP 的符号表 | 对象字面量、解构、剩余参数 |
| `str_replace()`/`str_ireplace()` | JS 原生 | `replaceAll()`、`replace(/x/gi, …)` |

**注意两个静默差异**（不报错，但语义变了）：

- `exit;`（不带括号）在 JS 里是一个合法的**表达式语句**，什么都不做。永远写 `exit()` 或
  `exit(3)`。
- `"$x"` 不再是插值，就是字面量 `$x` 两个字符。要插值用模板字符串。

### 6.3 字符串、数字、相等

- 字符串是 **UTF-8 文本**，不是字节数组。没有“非法字节串”这种值：`hex2bin()` 的结果必须能按
  UTF-8 解码，否则返回 `false`；`mb_convert_encoding($s, 'ISO-8859-1', 'UTF-8')` 会把不可表示
  的字符换成 `?`。
- 数字只有一种（IEEE-754 double + BigInt）。`intdiv()`、`is_int()`、`PHP_INT_MAX` 这些按
  “整数值”判断，和 PHP 的 64 位整数语义对齐。
- 比较用 `===`（严格）与 `==`（JS 的宽松相等，**不是** PHP 的宽松相等）：`"1" == 1` 在 JS 里
  为真，`"abc" == 0` 为假（PHP 8 也为假，PHP 7 为真）。`in_array($x, $a, true)` 走 `===`。

### 6.4 错误与异常

抛任何值都能被捕获：`throw new Error("x")`、`throw "x"`、`throw {code: 1}`。未捕获时由运行时
生成错误页（§12）。`exit()`/`exit(3)` 用异常展开，穿过 `include_file()` 一路回到 SAPI，
`register_shutdown_function()` 注册的回调仍会执行。

---

## 7. 请求与响应

### 7.1 超全局

| 变量 | 内容 |
|---|---|
| `$_SERVER` | CGI 环境 + 派生项：`REQUEST_METHOD`、`REQUEST_URI`、`SCRIPT_FILENAME`、`SCRIPT_NAME`、`PATH_INFO`、`QUERY_STRING`、`SERVER_NAME`、`SERVER_PORT`、`REMOTE_ADDR`、`HTTP_*`、`REQUEST_TIME`、`HTTPS`… |
| `$_GET` | `QUERY_STRING` 解析结果（`a[]=1&a[]=2` 成数组，`a[b]=1` 成嵌套对象） |
| `$_POST` | 只对 `POST`/`PUT` 且 `Content-Type` 是 urlencoded 或 multipart 时填充 |
| `$_FILES` | multipart 上传：`{name, type, tmp_name, error, size}`，`error` 用 PHP 的 `UPLOAD_ERR_*` 值 |
| `$_COOKIE` | 已 URL 解码 |
| `$_SESSION` | 见 §9 |
| `$_ENV` | 进程环境（`environ`/`_environ`），与 `getenv()`、`filter_input(INPUT_ENV)` 同源 |
| `$_REQUEST` | GET + POST + COOKIE（后者不覆盖前者） |

超全局是**普通对象**，可以直接 `$_GET.q`、`Object.keys($_GET)`。键名做了原型污染防护
（`__proto__`、`constructor` 这类键不会改到 `Object.prototype`）。

### 7.2 输出与响应头

```js
echo("text");                    // 多参拼接；null/undefined 输出空；对象输出 "Array"
printf("%s=%d\n", "n", 7);
header("X-Trace: abc");          // 同名头是“替换”，不是追加
header("Set-Cookie: a=1");       // 唯一会追加的头
header("HTTP/1.1 404 Not Found"); // 等价 http_response_code(404)
http_response_code(404);
setcookie("k", "v", 0, "/");     // 值自动 urlencode
setrawcookie("k", "v");
header_remove("X-Trace");        // 删一个；无参删全部
headers_sent();                  // 是否已发出
flush();                         // 立刻写 SAPI
```

- 头一旦随第一段 body 发出，再改会被忽略（和 PHP 一样）；
- `Location:` 会自动把状态码设成 302（除非之前显式设过）；
- 默认 `Content-Type: text/html; charset=<default_charset>`，可以用
  `header("Content-Type: application/json")` 覆盖；`http_response_code()` 与 `header()`
  共用一个状态。

### 7.3 读取请求体

```js
var $raw = file_get_contents("php://input");   // 原始 body（也可用 $jhp.rawBody()）
var $json = JSON.parse($raw);
```

`php://input` 可重复读（body 已在内存里）。`post_max_size`（默认 `64M`）是硬上限，
CGI / FastCGI / Apache 三种 SAPI 都会在执行模板之前卡住超限请求（CGI 先看
`Content-Length`，FastCGI/Apache 边读边计数），超了回 `413`，模板不会跑；`memory_limit` 管不到这里——它只管 JS 堆。

### 7.4 输出缓冲

`ob_start()` / `ob_get_clean()` / `ob_get_contents()` / `ob_end_flush()` / `ob_end_clean()` /
`ob_get_level()` / `ob_flush()` / `flush`。缓冲是栈式的，`ob_start(callback)` 的回调在
`ob_end_flush()` 时处理整段。

---

## 8. 函数库

`src/js/jhp_prelude.js` 在请求开始时求值一次，把 410 个函数装到全局，另有 54 条“用 JS 内建
写法”的对照（`tools/js-native-map.txt`）。`tools/php_coverage.py --strict` 对 PHP 手册条目
做对账，当前 **428/428 = 100%**（要么有实现，要么在映射表里指明 JS 写法）。

### 8.1 分类与数量

| 分类 | 条目 | 代表 | 备注 |
|---|---|---|---|
| 字符串 | 67/67 | strlen  substr  sprintf  str_pad  trim  explode  implode  htmlspecialchars | `str_replace` 走 `replaceAll` |
| 数组 | 63/63 | count  array_map  array_filter  array_slice  sort  usort  array_column | `compact`/`extract` 走对象字面量 |
| 数学 | 52/52 | round  number_format  intdiv  base_convert  mt_rand  random_int | 一半是 `Math.*` 映射 |
| 日期时间 | 14/14 | date  strtotime  mktime  getdate  date_default_timezone_set | 自带时区表 |
| 文件系统 | 60/60 | file_get_contents  file_put_contents  fopen 家族  scandir  mkdir  unlink |  |
| 目录 | 5/5 | opendir  readdir  closedir  getcwd  chdir |  |
| 程序执行 | 8/8 | exec  shell_exec  system  proc_open  proc_close |  |
| 错误处理 | 7/7 | error_log  trigger_error  set_error_handler |  |
| 多字节字符串 | 9/9 | mb_strlen  mb_substr  mb_strwidth  mb_convert_case | 纯 JS + C 实现 |
| 输出控制 | 8/8 | ob_start  ob_get_clean  ob_end_flush  flush |  |
| 变量处理 | 29/29 | is_*  intval  gettype  serialize  var_dump  isset  settype | `get_defined_vars` 走对象 |
| 类与对象 | 12/12 | get_class  method_exists  property_exists  class_exists |  |
| 函数处理 | 6/6 | call_user_func  call_user_func_array  function_exists | `func_get_args` 家族走剩余参数 |
| 正则 | 8/8 | preg_match  preg_match_all  preg_replace  preg_split  preg_grep |  |
| JSON | 4/4 | json_encode  json_decode  json_last_error |  |
| 哈希 | 13/13 | md5  sha1  hash  hash_hmac  password_hash  password_verify  crc32 |  |
| URL | 9/9 | urlencode  parse_url  parse_str  http_build_query | `rawurlencode` 走 `encodeURIComponent` |
| HTTP | 7/7 | header  setcookie  http_response_code  headers_sent |  |
| Session | 7/7 | session_start  session_id  session_destroy |  |
| 杂项 | 19/19 | uniqid  sleep  usleep  hrtime  memory_get_usage  extension_loaded |  |
| 字符类型检测 | 8/8 | ctype_digit  ctype_alpha |  |
| 过滤器 | 4/4 | filter_var  filter_input  filter_has_var  filter_list |  |
| 压缩 | 4/4 | gzcompress  gzuncompress  gzencode  gzdecode |  |
| 网络 | 5/5 | gethostbyname  checkdnsrr  fsockopen  get_headers |  |

`条目` 是 `tools/php-functions.txt` 的分组计数（共 428），其中一部分是
`tools/js-native-map.txt` 里指明的 JS 写法，剩下的是真实现；`JHP` 实际导出的全局函数名是 410 个。

### 8.2 语义要点（容易踩的）

- **`strlen()` 数 UTF-8 字节**，`"中文"` 是 6。要数字符用 `mb_strlen()`。
- **`serialize()` 输出真 PHP 文本格式**（`a:1:{s:1:"a";i:1;}`），`unserialize()` 认这种格式，
  也认 `O:` 的对象（还原成普通对象）。JSON 更简单，但需要和 PHP 互通时用它。
- **`json_encode()` 默认转义 `/` 与非 ASCII**（`\/`、`\u4e2d`），与 PHP 一致；要可读加
  `JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES`。
- **`sprintf()`** 支持 `%s %d %u %f %.Nf %x %X %o %c %b %%`，`%1$s` 位置参数不支持。
- **`str_pad()`** 的 `$pad_type` 只认字符串常量 `"STR_PAD_LEFT"` / `"STR_PAD_RIGHT"` /
  `"STR_PAD_BOTH"`（也认数字 0/1/2）。
- **`preg_*`** 用 PCRE 风格的分隔符 `/…/`、`#…#`、`~…~`，支持 `i m s x u` 标志；出参用对象
  （`$m.value`、`$m[0]`）或数组，没有引用。
- **`date()`** 支持 `Y m d H i s U D l N w z W F M j n g G A a t L o S e T`；`B`（Swatch 节拍）
  不支持；时区只认 `date.timezone`。
- **`number_format()`** 的四舍五入用“四舍六入五成双”？不——按 PHP 的 `round()` 语义（远离零）。
- **`round()`** 支持 `PHP_ROUND_HALF_UP` 等四个模式（数字常量）。
- **没有 `str_replace`**。它是 JS 原生能力的别名，按要求删掉：用 `replaceAll()` /
  `replace(/…/g, …)`。
- **`exec()`/`proc_open()`** 在 Windows 与 POSIX 都可用；`proc_open()` 的 `$descriptors` 用
  `{0:["pipe","r"], 1:["pipe","w"]}` 形状，返回资源对象，出参传普通对象。
- **`flock()` 恒返回 `false`**（不暴露建议锁），需要锁请用 APCu 原子操作或文件锁语义自己实现。

### 8.3 明确不提供的别名

`is_array`→`Array.isArray`、`str_repeat`→`repeat`、`str_contains`→`includes`、
`str_starts_with`→`startsWith`、`str_ends_with`→`endsWith`、`array_push`→`push`、
`array_pop`→`pop`、`abs`/`ceil`/`floor`/`sqrt`/`pow`/`sin`/`cos`/`pi` → `Math.*`、
`rawurlencode`→`encodeURIComponent`。完整 54 条见 `tools/js-native-map.txt`。

---

## 9. 会话

```js
session_start();
$_SESSION.user = "kim";
$_SESSION["cart"] = [1, 2];
session_regenerate_id(true);
session_destroy();
```

- 存储是文件：`session.save_path`，为空时直接用系统临时目录（`/tmp`、`%TEMP%`），
  文件名 `jhp-sess-<id>`；
- 权限 0600 **从创建那一刻就是**：写入先落地 `jhp-sess-<id>.<12 位随机 hex>.tmp`，
  该文件用 `0600` 打开（`J.writeFile(..., 0600)` / `open(..., 0600)`），再 `rename()` 覆盖正式文件，
  rename 不改 mode，所以正式文件也是 0600，没有“先 0644 再 chmod”的窗口；
- 临时名带 12 位 CSPRNG hex，同一 worker 池里多个线程同时写同一会话也不会撞名；
- 并发读不会读到半个文件（要么旧文件，要么新文件）；
- cookie 名 `session.name`（默认 `JHPSESSID`），`session.cookie_lifetime=0` 是会话 cookie；
- `session.auto_start=1` 时每个请求自动开；
- 请求结束（或 `exit()`）时自动写回并释放；
- `session_save_path()` 不提供，改 ini：`ini_set('session.save_path', '/var/lib/jhp/sessions')`。

---

## 10. APCu 共享缓存

```js
apcu_store("hits", 0);
apcu_inc("hits");
var $h = apcu_fetch("hits");
```

- 共享内存段（`apcu.shm_size`，默认 2M），**跨请求、跨进程/线程**，锁保护；
- 只存**标量**（`string`/`number`/`bool`/`null`）；数组/对象 `apcu_store()` 返回 `false`
  （不会静默存成 `"[object Object]"`）；
- 值的字节数上限 1008，键名上限 63 字节；
- 函数：`apcu_store` `apcu_add` `apcu_fetch` `apcu_delete` `apcu_exists` `apcu_inc` `apcu_dec`
  `apcu_clear_cache` `apcu_cache_info` `apcu_sma_info` `apcu_enabled`。

---

## 11. 内置扩展

扩展是独立 DLL/so，靠 `jhp_module` ABI 挂上来；ini 里 `extension = jhp_apcu` 之类加载。
没加载时对应函数是 `undefined`，`extension_loaded('apcu')` 为 `false`。

### 11.1 mysqli（30 个函数）

`mysqli_connect` `mysqli_connect_error` `mysqli_connect_errno` `mysqli_close` `mysqli_query`
`mysqli_real_query` `mysqli_error` `mysqli_errno` `mysqli_insert_id` `mysqli_affected_rows`
`mysqli_get_server_info` `mysqli_get_host_info` `mysqli_get_client_info`
`mysqli_real_escape_string` `mysqli_escape_string` `mysqli_set_charset` `mysqli_select_db`
`mysqli_ping` `mysqli_begin_transaction` `mysqli_commit` `mysqli_rollback` `mysqli_autocommit`
`mysqli_num_rows` `mysqli_num_fields` `mysqli_data_seek` `mysqli_free_result`
`mysqli_fetch_assoc` `mysqli_fetch_row` `mysqli_fetch_array` `mysqli_fetch_object`

没有预处理语句（`mysqli_prepare`/`mysqli_stmt_*`）与 `mysqli_fetch_field`。需要参数化查询时
用 `mysqli_real_escape_string()` + 白名单，或者把数据库访问放到宿主侧。

默认连接参数来自 `mysqli.default_host` / `_user` / `_pw` / `_port`。

### 11.2 mbstring（12 个函数）

`mb_strlen` `mb_substr` `mb_strpos` `mb_str_split` `mb_strtolower` `mb_strtoupper`
`mb_convert_case` `mb_convert_encoding` `mb_check_encoding` `mb_internal_encoding`
`mb_strwidth` `mb_substr_count`

编码支持：`UTF-8`、`ASCII`、`ISO-8859-1`（`latin1`）、`Windows-1252`（`cp1252`）。
`mb_convert_case` 的 `MB_CASE_TITLE` 对 CJK 不做特殊处理。

### 11.3 mail（2 个函数）

`mail($to, $subject, $message, $headers)`、`mail_last_error()`。

三种传输：`mail.transport=mail`（本地 MTA）、`smtp`（自带 SMTP 客户端，支持 AUTH PLAIN/LOGIN，
**不支持 TLS**——`mail.smtp_secure=ssl/tls` 会直接报错）、`file`（写 `.eml` 到 `mail.save_dir`，
测试用）。`mail.auto_mime=1` 时 HTML 正文自动转 multipart/alternative。

### 11.4 demo（4 个函数）

`jhp_demo_greet` `jhp_demo_sum` `jhp_demo_ini` `jhp_demo_version`——写扩展时的最小样板。

---

## 12. 错误处理与行号映射

### 12.1 错误页

未捕获的异常/语法错误由运行时生成页面：

```
Fatal error: ReferenceError: x is not defined in /srv/site/a.jhp
    at <anonymous> (/srv/site/a.jhp:12:7)
    at <eval> (/srv/site/a.jhp:14:1)
```

- `display_errors=0` 时不进响应体，只写日志（`log_errors` / `error_log`）；
- `html_errors=1` 时整段 HTML 转义并包 `<br />`，`<script>` 之类不会变成活的标记；
- 每一帧的 `文件:行:列` 都经过**行映射**：生成代码的行号换算回模板行号；
- 映射存在**请求上**（每个编译单元一份），所以 `template.cache=0` 时行号依然正确；
- 被包含文件的帧显示它自己的文件名与行号。

### 12.2 主动报错

```js
error_log("something happened");        // 进日志，不进响应
trigger_error("deprecated", E_USER_WARNING);
throw new Error("fatal");
throw { code: 404, msg: "not found" };  // 抛非 Error 也行
```

`set_error_handler(cb)` 注册的回调会在 `trigger_error()` 时收到
`(errno, message, file, line)`。

### 12.3 超时与内存

- `max_execution_time` 到点后 QuickJS 的中断处理器抛 `Execution time exceeded`，
  这是**可捕获**的（`try { … } catch (e) {}` 能把请求收尾干净）；
- `memory_limit` 到点后 QuickJS 的分配器返回 NULL，抛 `out of memory`，同样可捕获；
- 这两项只管 JS 堆，而且只算 QuickJS 自己的分配。C 侧缓冲区各有各的上限：
  请求体与上传 `post_max_size`（默认 `64M`，超了 `413`）、HTTP 客户端响应体
  `http.max_response_size`（默认 `32M`）、解压输出 `zlib.max_output_size`（默认 `64M`，
  压缩炸弹的出口在这里被截断并报错）。

---

## 13. 编译缓存与性能

- 一个模板文件 = 一个编译单元。缓存键是**绝对路径**，值里带 `mtime` 与行映射；
- `template.cache=1`（默认）时命中缓存直接拿生成代码，不再读盘；
- `compile.check_mtime=1` 时 mtime 变了就重编；关掉后只在进程重启时重编（生产可关，
  但要记得 `jhp_compile_cache_flush()` 或重启）；
- 缓存是**进程内**的 LRU，上限 192 个单元，锁保护（Apache/FPM 多线程共享）；
- `template.cache=0` 时每次都重新编译，行号映射仍然正确（映射挂在请求上）。

单请求开销大致是：读盘 → 切标签 → 交给 QuickJS。切标签是 O(n) 的单遍扫描，
`jhp_compile.c` 现在只有 800 行左右。

---

## 14. 嵌入宿主（libjhp）

```c
#include "libjhp.h"

jhp_engine *e = jhp_engine_new("{\"root\":\"/srv/site\",\"ini\":\"/etc/jhp.ini\"}",
                               err, sizeof err);
jhp_result r;
const char *req = "{\"method\":\"GET\",\"uri\":\"/a.jhp\",\"scriptFilename\":\"/srv/site/a.jhp\","
                  "\"headers\":{},\"body\":\"\"}";
if (jhp_engine_exec(e, req, &r) == 0) {
    /* r.status, r.headers("Name: value\r\n"), r.body = {"status":..,"headers":..,"body":<base64>} */
}
jhp_result_free(&r);
jhp_engine_free(e);
```

契约（详细注释在 `include/libjhp.h`）：

- **一个 worker 线程一个引擎**，引擎只能在同一线程用（每个引擎一套 QuickJS runtime）。
  FrankenJHP 用 `runtime.LockOSThread()` 把 goroutine 钉在线程上就是这个原因；
- 跨边界字符串一律 UTF-8；请求 body 用 base64；响应 body 是 JSON envelope
  `{"status":200,"headers":"Name: value\r\n","body":"<base64>"}`，所以二进制输出不会坏；
- 进程内运行，不起子进程、不走 FastCGI；
- 引擎之间只共享编译缓存与 APCu 段（都加锁）；
- 库**不要**在运行时卸载（QuickJS 与扩展注册了比映射更长寿的状态）。

`jhp_engine_new()` 的 `options_json`：`root`（= `DOCUMENT_ROOT`，相对脚本的基准）、
`ini`（进程内只加载一次，首个引擎生效）、`values`（ini 覆盖，运行时创建前生效）、
`appRoot`（宿主放 `ext/` 的目录）、`bundle`（接受但忽略）。

---

## 15. 写扩展（jhp_module ABI）

```c
#include "jhp_ext.h"

static JSValue greet(jhp_args *a)
{
    const char *who = jhp_arg_string(a, 0, "world");
    return jhp_ret_string(a, who);
}

static const jhp_function_entry fns[] = {
    { "jhp_demo_greet", greet, 1 },
    { NULL, NULL, 0 }
};

static jhp_module mod = {
    JHP_MODULE_ABI,          /* 必须等于宿主的 20261223u */
    "jhp_demo", "1.0.0",
    NULL,                    /* module_startup */
    NULL,                    /* request_startup */
    NULL,                    /* request_shutdown */
    NULL,                    /* module_shutdown */
    fns, {0}
};

JHP_EXT_ENTRY(mod)
```

要点：

- 导出符号名必须是 `jhp_module_entry`（`JHP_EXT_ENTRY` 宏处理）；
- `JHP_MODULE_ABI` 不匹配会在加载时被拒绝，不会带着坏指针跑；
- 返回值用 `jhp_ret_string` / `jhp_ret_int` / `jhp_ret_bool` / `jhp_ret_null`；
- 参数用 `jhp_arg_string` / `jhp_arg_int` / `jhp_arg_bool` / `jhp_arg_object`；
  `argc` 只是“期望参数个数”的提示，实际个数从 `a` 里取；
- `request_startup` 里可以读 ini（`jhp_ini_get`）、注册函数；
- 扩展是可选加载的：ini 写 `extension = jhp_demo`，加载失败只记日志，不阻止启动。

---

## 16. 从 PHP 迁移：清单与 FAQ

### 16.1 迁移清单

1. `<?php` → `<?js`，`?>` → `js?>`，`<?= … ?>` 不变；
2. `echo $x;` → `echo($x);`（全局搜 `echo `）；
3. `$o->p` → `$o.p`；`$o?->p` → `$o?.p`；`$this->` → `this.`；
4. `foreach ($a as $v)` → `for (const $v of $a)`；带键的用 `Object.entries`；
5. `array(...)` → `[...]`；`['k' => 1]` → `{ k: 1 }`（注意：PHP 数组同时是列表和映射，
   JS 要选一个）；
6. `if (...): … endif;` → `if (...) { … }`（`endfor`/`endwhile`/`endswitch`/`endforeach` 同理）；
7. `"$x"` / `"{$a['k']}"` → 模板字符串或 `+` 拼接；
8. `include 'a.jhp';` → `include_file('a.jhp')`；`require_once` → `include_file_once()`；
9. `$a[] = $v` → `$a.push($v)`；
10. `str_replace(...)` → `replaceAll` / 正则；`compact`/`extract`/`func_get_args` → JS 写法；
11. `__FILE__`/`__DIR__` → `current_file()` / `current_dir()`；`__LINE__` 用错误页的行号；
12. `count($a)` 对**对象**要小心：`count()` 数的是自有可枚举属性，对数组是长度（与 PHP 一致）。

### 16.2 FAQ

**Q：能不能直接跑一个现成的 PHP 模板？**
不能。0.10.0 起编译器不翻译 PHP 语法，跑之前得按上面的清单改写法。改完之后是纯 JS，
维护成本反而更低。

**Q：为什么删掉 `str_replace`？**
它在 JS 里就是 `replaceAll`，再包一层等于给同一个能力起两个名字，模板会越写越像 PHP。
判断标准是“JS 有没有等价写法”，有就删。

**Q：`echo $x` 为什么报错？**
`echo` 是函数，`echo $x` 在 JS 里是“标识符 标识符”，语法错误。写 `echo($x)`。

**Q：`include_file()` 找不到文件为什么不抛错？**
PHP 的 `include` 也是警告 + `false`。要强制就用 `include_file_once()` 再判返回值：
`if (include_file_once('x.jhp') === false) throw new Error('missing x.jhp');`

**Q：模板之间怎么传变量？**
顶层 `var` 在全局对象上，被包含的文件直接看得见。要传“参数”就别用全局，把值塞进一个对象：
`include_file('card.jhp')` 之前设 `$card = {...}`，被包含文件读 `$card`。

**Q：`let`/`const` 为什么不跨文件？**
它们是脚本作用域的，不挂全局对象。跨文件共享请用 `var` 或显式写 `globalThis.$x = …`。

**Q：并发安全吗？**
Apache/FPM 每个 worker 一个线程、一套 QuickJS；共享的只有编译缓存与 APCu，都加锁。
Windows 的 FPM 与 Apache 必须用 `jhp8ts`（线程安全版）。

**Q：能做 SSE / 流式输出吗？**
可以：`ob_end_flush(); flush();` 之后每次 `echo()` 都立刻写出（SAPI 支持的话）。

---

## 17. 安全默认值

0.10.1 起，几处“看起来能用、实际不能当锁”的实现换成了真正的做法。它们都在默认配置下生效，不需要额外开关。

### 17.1 口令：`password_hash()` 是 PBKDF2，不是一次 SHA-256

```js
var h = password_hash(pw);                       // 默认 cost 17（2^17 = 131072 轮）
var h = password_hash(pw, PASSWORD_DEFAULT);     // 同上
var h = password_hash(pw, PASSWORD_JHP, { cost: 12 });
var ok = password_verify(pw, h);                 // true / false
```

- 算法：PBKDF2-HMAC-SHA256，循环在 C 里（`J.pbkdf2Sha256`），不占 JS 时间片；
- 存储格式：`$jhp2$<cost>$<32 位 hex 盐>$<64 位 hex 派生键>`，盐每次随机 16 字节；
- `cost` 是 2 的指数，clamp 在 4..22，默认 `17`（约 120ms 一次，按机器实测调，宁可慢一点也别为了让测试快而降到 4）；
- `password_verify()` 用**存储里的 cost** 重算，再用 `hash_equals()` 恒定时间比较，
  所以旧哈希不会因为改了默认 cost 而失效；
- `password_needs_rehash(h, algo, {cost: n})` 比较 cost；`$jhp$` 旧格式与无法解析的串一律返回 `true`；
- `password_get_info()` 返回 `{ algo: 1, algoName: 'jhp-pbkdf2-sha256', options: { cost } }`；
- `algo` 只认 `1`/`2`（即 `PASSWORD_DEFAULT`/`PASSWORD_JHP`）或字符串 `'jhp-pbkdf2-sha256'`，
  其它（`PASSWORD_BCRYPT`、`argon2id`、`"bcrypt"`）**返回 `false`**，不会悄悄降级成别的算法。

JHP 没有 bcrypt/Argon2 的实现，这是有意的取舍：PBKDF2-HMAC-SHA256 用同一套哈希原语就能做对，
而自己写一个 bcrypt 更容易写错。

### 17.2 随机：`random_int()`/`random_bytes()` 只用操作系统的 CSPRNG

- 取随机数走 `/dev/urandom`（Linux/macOS）或 `BCryptGenRandom`（Windows），
  **失败就抛错，不回退 `rand()`/`Math.random()`**——回退过的随机数等于没有随机；
- `random_int(min, max)` 用拒绝采样消除取模偏差；闭区间，参数非法抛 `Error`；
  宽度上限 2^53（JS 数字能精确表示整数的边界），超了抛 `Error` 而不是死循环；
- `random_bytes(n)` 返回 **`Uint8Array`**，不是字符串。原因：JHP 的字符串是 UTF-8 文本，
  0x80–0xFF 会被编码成多字节或替换成 U+FFFD，`strlen()` 就不再是 n。要文本请自己转：

```js
var b = random_bytes(16);        // Uint8Array(16)
bin2hex(b)                       // 32 个 hex 字符
strlen(b)                        // 16（typed array 按字节数算）
btoa(String.fromCharCode(...b))  // 需要 base64 时
```

`n` 没有 256 字节上限（实现上限 1 MiB），`n <= 0` 抛 `Error`。

### 17.3 响应头：一行就是一行

`header()` 的 `name` 必须是 token，`value` 里不许有 CR/LF/其它控制字符。
违反时 `header()` 返回 `false` 并 `trigger_error(..., E_WARNING)`，
C 层的 SAPI 再兜一遍（同名头覆盖的分支也校验，不只是新增分支）。
所以 `header("X: a\r\nSet-Cookie: evil=1")` 不会多出一个响应头。

### 17.4 HTTP 客户端：头可以给对象，给字符串就要自己保证格式

```js
// 推荐：对象形式，名字/值由运行时校验并拼装，非法直接 TypeError
var r = __jhp.httpFetch("http://api/x", "GET", { "Accept": "application/json" }, "", 3000);

// 也可以给已经拼好的头块，但会逐行校验：非头行、空行、obs-fold（以空格续行）、裸 LF 一律拒绝
var r = __jhp.httpFetch("http://api/x", "GET", "Accept: application/json\r\n", "", 3000);
```

- 头块不合法 → 返回 `false`，一个字节都不发；
- `method` 里带空格/CR/LF（例如 `"GET / HTTP/1.1"`）同样拒绝，否则能改写请求行；
- `Host:` 在非 80 端口会自动带 `:port`。

### 17.5 会话文件

见 §9：0600 从创建起生效，临时名带 12 位 CSPRNG hex，rename 落位。

### 17.6 构建可复现

`tools/fetch_quickjs.py` 默认只下载钉住的版本并校验 SHA-256
（`PINNED_SHA256` 或 `-DJHP_QUICKJS_SHA256=...`）；没有钉住时只警告不失败，
这就是“想跟上游 latest 就用 `-DJHP_QUICKJS_VERSION=latest`，想要可复现就用默认”。

---

## 18. 附录：全局函数索引

见 `docs/FUNCTIONS.md`（按字母序的 410 个全局函数与 54 条 JS 内建对照），或用
`jhp -r 'Object.keys(globalThis).filter(k => typeof globalThis[k] === "function").sort().join("\n")'`
现场列出。
