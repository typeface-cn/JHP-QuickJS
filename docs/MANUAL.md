# JHP 手册

本手册对应 **JHP 0.9.26**。它讲的是"怎么把 JHP 用起来"，以及与 PHP 的差异如何处理；
逐条的 PHP 对位情况在 [`COMPAT.md`](COMPAT.md)，变更历史在 [`CHANGELOG.md`](CHANGELOG.md)。

三种读法：

- **写模板的人**：读「模板语言」「运行时与超全局」两章，加上「标准库参考」当字典。
- **部署运维的人**：读「配置」「SAPI 部署」「安全与资源限制」。
- **写扩展或做嵌入的人**：读「扩展开发」「嵌入宿主」与 `include/` 下的三个头文件。

---

## 架构

### 一条 `.jhp` 文件是怎么变成响应的

```
.jhp 源码
  │  文本/代码切分：<?js … js?>、<?= … ?>、<? … ?>
  ▼
PHP 语法改写（C，src/core/jhp_compile.c）
  │  foreach → for、array() → [...]、switch、替代语法、
  │  echo/print、include 内联、字符串插值、魔术常量、=> 键……
  ▼
JavaScript 源码（一段 (function(){ … })() 的函数体）
  │  QuickJS 编译成字节码
  ▼
执行（src/core/jhp_request.c + prelude）
  │  prelude 提供 400 多个 PHP 风格函数、超全局、会话
  ▼
输出缓冲 → SAPI 写出（CLI stdout / CGI / FastCGI / Apache / 宿主回调）
```

编译器**不做完整语法分析**：它是"词法感知的文本改写"——认识字符串、注释、括号配平，
据此决定 `echo`、`foreach`、`include` 这类构造该怎么落地，其余文本原样交给 JS。这样做的
直接好处是 `.jhp` 里可以无缝写现代 JavaScript（箭头函数、`class`、模板字面量、`async`），
代价是少数 PHP 语法糖需要改写规则覆盖，覆盖不到的地方会在 [`COMPAT.md`](COMPAT.md) 里写明。

### 请求生命周期

```
jhp_request_begin()          建请求对象、QuickJS runtime + context，装 prelude
  ├ SAPI 灌入环境（$_SERVER 的来源）、请求体、头
jhp_request_boot()           跑 prelude 的 __jhp_boot()：解析 $_GET/$_POST/$_FILES，
  │                          拼 $_REQUEST，按需 session_start()
jhp_compile_template()       取缓存或编译；行映射登记到请求上
eval_source()                执行，异常经 remap 回模板文件名:行号
jhp_request_end()            刷缓冲、写会话、释放 runtime、清理上传临时文件
```

一个请求一个 QuickJS runtime，请求结束全部丢弃——模板之间不会通过全局变量串味。

### 线程模型

- 运行时默认线程安全（`jhp8ts`，QuickJS 开了 `CONFIG_ATOMICS`/独立的 runtime per thread）。
- 一个线程同一时刻只应跑一个请求；`libjhp` 的嵌入契约就是"一个 worker 线程一个引擎"。
- 进程内共享的只有两样：**模板编译缓存**（全局，带锁）与 **APCu 共享内存段**（带锁）。
- `jhp.ini` 在 `jhp_startup()` 时解析一次，全局只读；`ini_set()` 写的是**线程局部**覆盖层，
  所以多 worker 同时 `ini_set` 不会互相覆盖。

---

## 模板语言

### 标签

| 写法 | 含义 |
|---|---|
| `<?js … js?>` | 代码块。推荐写法，闭合标签明确 |
| `<? … ?>` | **不认**（`<?php` 也不认）：只有 `<?js`、`<?=`、`<?js=` 三种开标签，其余 `<?` 原样输出 |
| `<?= expr ?>` | 输出 `String(expr)`，等价 `<?js echo expr; js?>` |
| `<?js= expr js?>` | 同上，闭合标签与代码块一致 |

规则：

- 闭合标签后**紧跟的一个换行**（`\n` 或 `\r\n`）被丢弃，与 PHP 相同。
- 文件末尾未闭合的代码块按"到 EOF 结束"处理，不报错。
- 文本段原样输出，不做任何转义；`?>` 之后的 `<?` 才是开标签，中间内容都是文本。

### 输出

```php
<?js
echo "a", "b", 1 + 2;     // 多参数，依次输出，无分隔符
print "x";                // print 只有一个操作数
?>
```

`echo`/`print` 在语句位置才被当作输出语句；`echo(...)` 之后如果接的是表达式（如
`$x = echo 1`，PHP 也不允许）不会特殊处理。

输出缓冲（`ob_*`）默认关闭（`output_buffering=0`）：`ob_start()` 之后的输出进内存，
`ob_get_clean()` 取走，`ob_end_flush()` 写给 SAPI。

### 变量

`$name` 就是**名字里带 `$` 的 JavaScript 标识符**——编译器不改名，`$m` 与 `m` 是两个
不同的变量（这是最容易踩的一条）：

```php
<?js
$user = ["name" => "Ada", "roles" => ["admin"]];
$n = count($user["roles"]);
$user["name"] = strtoupper($user["name"]);
?>
```

- 模板体是 `(function(){ … })()`，所以模板顶层变量**不是** `globalThis` 上的属性。
- 没有 `$GLOBALS`；需要跨函数共享就用对象、`$_SESSION` 或 `globalThis`。
- 变量名大小写敏感，`$Foo` 与 `$foo` 是两个变量。
- 别混用 JS 的 `m` 和 PHP 的 `$m`：`var m = 1; echo $m;` 取到的是另一个变量（报 `$m is
  not defined`）。整个模板统一用 `$` 前缀，或统一用不带 `$` 的 JS 名字。
- 未定义变量读出来是 `undefined`（不是 PHP 的 notice + null），`isset()` 会返回 false。
- 没有 `@` 抑制符（用 `try { … } catch (e) {}` 或先 `isset()`）。

### 数组

- `[1, 2, 3]`、`array(1, 2, 3)` 是 JS 数组（列表）。
- `["k" => 1]`、`array("k" => 1)` 是普通对象（关联数组）。
- 数字键：`[0 => "a", 1 => "b"]` 仍是列表；`[5 => "x"]` 是对象。
- `foreach` 对列表给数字键，对对象给字符串键；`count()`、`array_keys()`、`sort()` 等
  对两者都工作。
- `[]` 追加（`$a[] = 1`）、`$a["k"]`、`$a[$k]` 都按 JS 语义走；越界读是 `undefined`。

### 字符串

- 单引号：不插值，只认 `\'` 与 `\\`。
- 双引号：插值。支持 `"$name"`、`"$a[0]"`、`"$a['k']"`、`"{$a['k']}"`、`"$obj->prop"`；
  `$a[$k]` 这种在双引号里也是表达式（PHP 同样）。
- 没有 heredoc / nowdoc（`<<<EOT`）。
- 字符串是 UTF-8 文本，不是字节数组；`strlen()` 返回字节数（与 PHP 的 UTF-8 行为一致），
  但不存在"非法字节串"。

### 控制结构

```php
<?js
if ($a): ?> A <?js elseif ($b): ?> B <?js else: ?> C <?js endif; ?>

<?js foreach ($rows as $k => $row): ?>
  <li><?= $k ?>: <?= $row["name"] ?></li>
<?js endforeach; ?>

<?js for ($i = 0; $i < 3; $i++): ?> . <?js endfor; ?>
<?js while ($n-- > 0): ?> ! <?js endwhile; ?>
<?js switch ($x): case 1: ?> one <?js break; default: ?> other <?js endswitch; ?>
```

- 花括号写法与替代语法（`:` / `endif;`）都支持，可以跨多个代码块。
- `foreach` 的两种形式（`as $v`、`as $k => $v`）都支持；对对象遍历自有键。
- `break`/`continue` 在 `switch`、`foreach` 里按最内层循环生效。
- 没有 `and`/`or`/`xor` 小写关键字，用 `&&`/`||`/`!`。
- `?:`、`??`、`<=>`、`**`、`%` 都支持（JS 运算符，语义一致）。

### 函数与类

```php
<?js
function price($n, $unit = 2) { return $n * $unit; }   // 默认参数值
$f = ($x) => $x * 2;                                   // 箭头函数，随便写
class Cart { constructor() { this.items = []; } add($i) { this.items[] = $i; } }
$c = new Cart();
?>
```

- 模板里声明的 `function` 可以被 `function_exists()`、`is_callable()`、`call_user_func()`、
  `array_map('f', …)` 按名字找到（每请求一份声明表），但**不挂在 `globalThis` 上**。
- `func_get_args()` / `func_num_args()` / `func_get_arg()` 通过改写 `arguments` 实现，
  在普通函数和模板顶层可用；箭头函数里没有 `arguments`，用剩余参数 `(...args)`。
- `compact()` / `extract()` / `get_defined_vars()` 靠编译器改写，只在模板顶层与普通函数里
  可靠。

### include / require

四种写法：`include`、`include_once`、`require`、`require_once`，既可写字符串字面量，也可写
表达式：

```php
<?js
include 'header.jhp';                 // 语句位置的字面量：编译期直接内联
include __DIR__ . '/parts/list.jhp';  // 计算路径：运行期装入
$tpl = include $name;                 // 表达式位置：运行期装入，值是解析后的路径
?>
```

**查找顺序**（字面量与计算路径完全一致，由 `jhp_resolve_include()` 实现）：

1. 绝对路径（`/x/y.jhp`、`C:\x\y.jhp`）直接使用；
2. 发起这条 `include` 的**文件所在目录**（不是主脚本目录）；
3. `include_path` 里的每一段（`;` 分隔，POSIX 也接受 `:`），相对段按主脚本目录解析；
4. 主脚本目录；
5. 当前工作目录。

**返回值**：成功返回解析后的路径字符串（真值），文件不存在返回 `0`。`require` 找不到文件
是错误（编译期字面量直接报编译错误，运行期抛异常）；`include` 对字面量同样是编译期错误，
对计算路径是运行期返回 `0` 并记一条 WARN。

**`_once` 的去重键**是**解析后的路径**，所以 `a/x.jhp`、`./x.jhp`、`__DIR__ . '/x.jhp'`
指向同一文件时只会执行一次。

**内联与装入的区别**：语句位置的**字面量** include 在编译期被摊平（文件里的代码直接进当前
作用域，`__FILE__` 变成被包含文件），这带来两个可观察差异：被包含文件里的 `return` 会从
当前函数返回；同一文件被内联两次（非 `_once`）一定是两份代码。计算路径的 include 走运行期
装入，装入的代码有自己的作用域，拿不到调用方的局部变量，但超全局和函数声明是共享的。

### 魔术常量

| 常量 | 值 |
|---|---|
| `__FILE__` | 当前文件的绝对路径（被内联的文件报自己的路径） |
| `__DIR__` | 当前文件所在目录 |
| `__LINE__` | 该常量所在的**模板源文件**行号 |

`__FUNCTION__`、`__CLASS__`、`__METHOD__`、`__NAMESPACE__` 没有（JS 里用 `arguments.callee`、
`this.constructor.name` 或直接写名字）。

### 与 JavaScript 的边界

- 代码块里的内容最终都是 JS，所以 ES2020 的东西都能用（`let`/`const`、解构、可选链、
  `async`/`await`、`class`、`Symbol`、`Map`/`Set`）；`await` 需要宿主/引擎支持顶层 await 的
  写法时用 `(async () => { … })()`。
- PHP 的 `->` 在代码里会被改写成 `.`，字符串里也改（`"$o->p"` 插值）。
- `instanceof`、`new`、`static`（类内）与 PHP 不同名但能对应上，见 [`COMPAT.md`](COMPAT.md)。
- 不要依赖 `this`：模板体是普通函数调用，`this` 在严格模式下是 `undefined`。

---

## 运行时与超全局

| 变量 | 内容 |
|---|---|
| `$_SERVER` | SAPI 提供的环境（CGI/FPM 是 FastCGI 参数，CLI 是进程环境 + 派生项）。保证有 `REQUEST_METHOD`、`SCRIPT_FILENAME`、`SCRIPT_NAME`、`PHP_SELF`、`SERVER_PORT`、`REMOTE_ADDR`、`REQUEST_TIME`、`REQUEST_URI` |
| `$_GET` | `QUERY_STRING` 解析结果，支持 `a[b][]=1` 形式的嵌套 |
| `$_POST` | 仅 `POST`/`PUT` 且 `Content-Type` 是 `application/x-www-form-urlencoded` 或 `multipart/form-data` 时填充 |
| `$_FILES` | 上传文件，见下 |
| `$_COOKIE` | `HTTP_COOKIE` 解析，值做 URL 解码 |
| `$_REQUEST` | `$_GET` → `$_POST` → `$_COOKIE` 依次覆盖（后写的赢） |
| `$_SESSION` | `session_start()` 之后是会话数组，写回发生在 `session_write_close()` 或请求结束 |
| `$_ENV` | 进程环境（CLI 与 CGI 都填），`filter_input(INPUT_ENV, …)` 读它 |
| `$argv` / `$argc` | CLI 参数；`$argv[0]` 是脚本名 |
| `$GLOBALS` | **没有**（见上） |

`$_FILES` 的每一项：

```js
{ name: "a.png", type: "image/png", tmp_name: "/tmp/jhp-upload-3f2a…",
  size: 12345, error: 0 }        // error 非 0 表示临时文件没落盘
```

上传临时文件写在 `sys_get_temp_dir()` 下、权限 0600，请求结束时删除；要保留就
`move_uploaded_file()`（它会校验来源是不是本次请求的上传）。请求体总大小受
`post_max_size` 约束，超限的请求在 SAPI 层就被拒（413），模板根本不会跑。

---

## 配置

### 加载顺序

1. `jhp -c <path>`、`jhp-cgi --ini <path>`、`jhp-fpm -c <path>` 给的路径（目录也可以，
   会在其中找 `jhp.ini`）；
2. 环境变量 `JHP_INI`；
3. **可执行文件所在目录**的 `jhp.ini`；
4. 当前工作目录的 `jhp.ini`。

没有找到任何 ini 也能跑，全部用内置默认值。`jhp -i` 打印生效值。

### 写法

- `key = value`，`;` 或 `#` 开头是注释，`[jhp]` 段名可有可无。
- 键名可带 `jhp.` 前缀，也可省略：`memory_limit` 与 `jhp.memory_limit` 是同一个键
  （扩展的键是 `mail.*`、`mysqli.*`、`apcu.*`，不带 `jhp.`）。
- 布尔：`1/0`、`On/Off`、`true/false`、`yes/no` 都认。
- 尺寸：裸数字是字节，可带 `K`/`M`/`G` 后缀（`64M`）。
- 值里的引号会被去掉（`error_log = "logs/x.log"` 与不写引号等价）。

### 核心键

| 键 | 默认 | 说明 |
|---|---|---|
| `extension_dir` | `ext` | 扩展目录。相对路径先按 cwd 找，找不到再按 ini 所在目录 |
| `extension` | — | 加载扩展，可重复，按出现顺序初始化；写 `jhp_apcu` 即可（会自动补平台后缀） |
| `include_path` | `.` | `include` 搜索路径，`;` 分隔 |
| `doc_root` | 空 | 文档根；空表示"脚本所在目录" |
| `error_reporting` | `E_ALL` | 位掩码或常量表达式（`E_ALL & ~E_NOTICE`） |
| `display_errors` | `1` | 是否把错误写进响应 |
| `html_errors` | `0` | 错误页是否按 HTML 转义并加 `<br />` |
| `log_errors` | `0` | 是否写 `error_log` |
| `error_log` | 空 | 日志文件路径；空表示写 stderr |
| `debug` | `0` | 打开后 WARN 级别的内部日志也会落盘 |
| `max_execution_time` | `30` | 秒，`0` 不限；超时抛 `interrupted`，响应 504 |
| `memory_limit` | `128M` | **只约束 JS 堆**（QuickJS runtime 的 malloc 上限） |
| `post_max_size` | `64M` | 请求体上限，含 multipart 上传；超限 413 |
| `http.max_response_size` | `32M` | HTTP 客户端响应体上限 |
| `zlib.max_output_size` | `64M` | 解压输出上限（防压缩炸弹） |
| `default_charset` | `UTF-8` | `Content-Type` 里的 charset |
| `default_mimetype` | `text/html` | 没设 `Content-Type` 时的默认值 |
| `output_buffering` | `0` | 非 0 表示自动 `ob_start()`，值是缓冲块大小 |
| `expose_jhp` | `1` | 是否发送 `X-Powered-By: JHP/<ver>` 之类标识 |
| `template.cache` | `1` | 模板编译缓存开关（关掉不影响错误行号） |
| `compile.check_mtime` | `1` | 缓存按 mtime 失效；关掉需重启才生效 |
| `session.name` | `JHPSESSID` | 会话 cookie 名 |
| `session.save_path` | 空 | 会话文件目录；空表示系统临时目录 |
| `session.gc_maxlifetime` | `1440` | 秒 |
| `session.cookie_lifetime` | `0` | 秒，0 表示浏览器会话 |
| `session.auto_start` | `0` | 1 表示 boot 时自动 `session_start()` |
| `date.timezone` | 空（=UTC） | `date()`/`strtotime()` 只认它，不读宿主 TZ |
| `cgi.fix_pathinfo` | `1` | CGI 下是否按 PATH_INFO 拆分脚本名 |

### SAPI 与扩展键

| 键 | 默认 | 说明 |
|---|---|---|
| `fpm.listen` | `127.0.0.1:9000` | `jhp-fpm` 监听地址，支持 `unix:/path` |
| `fpm.max_children` | `2` | worker 数（POSIX fork / Windows 线程） |
| `apcu.shm_size` | `2M` | APCu 共享段大小（`jhp.ini-production` 模板里给的是 `32M`） |
| `mail.transport` | `smtp` | `smtp` 或 `file`（写 `.eml`，用于测试） |
| `mail.smtp_host` / `mail.smtp_port` | `127.0.0.1` / `25` | SMTP 服务器 |
| `mail.smtp_user` / `mail.smtp_pass` / `mail.smtp_auth` | 空 / 空 / `auto` | AUTH PLAIN/LOGIN |
| `mail.smtp_secure` | 空 | `ssl`/`tls` 会直接报错：JHP 没有 TLS 栈 |
| `mail.helo` | `localhost` | EHLO 名 |
| `mail.from` / `mail.from_name` | 空 | 默认发件人 |
| `mail.timeout` | `10` | 秒 |
| `mail.auto_mime` | `0` | 1 表示自动加 `MIME-Version`/`Content-Type` |
| `mail.save_dir` | `logs/mail` | `file` 传输的落盘目录 |
| `mysqli.default_host` / `_user` / `_pw` / `_port` | 空 / 空 / 空 / `3306` | `mysqli_connect()` 的默认值 |

### 运行时改配置

```php
<?js
ini_set('date.timezone', 'Asia/Shanghai');   // 请求内生效
$v = ini_get('memory_limit');                 // "128M"
?>
```

`ini_set()` 写线程局部覆盖层，只影响当前 worker 的后续读取；`memory_limit`、`extension_dir`
这类在启动阶段读取的键改了也没有实际效果（文档里标了"启动时"的都属于这类）。

---

## SAPI 部署

### CLI

```
jhp [options] [-f] <file> [--] [args...]
jhp [options] -r <code> [--] [args...]
jhp [options] -l <file>
jhp -m | -i | -v | -h
```

| 选项 | 作用 |
|---|---|
| `-f <file>` | 执行脚本；也可以直接 `jhp file.jhp` |
| `-r <code>` | 在 JHP 上下文里执行一段 JS（已经是 `<?js` 内部） |
| `-l <file>` | 只做语法检查，成功输出 `No syntax errors detected in …` |
| `-c <path>` | 指定 ini 路径/目录 |
| `-d key=value` | 覆盖一个 ini 项，可重复；键名可省 `jhp.` |
| `-m` | 列出已加载扩展 |
| `-i` | 打印版本、线程安全、扩展数、关键 ini 值 |
| `-v` / `-h` | 版本 / 帮助 |

退出码：`0` 成功；`255` 运行错误或状态码 ≥ 400；`254` 语法检查失败；`1` 用法错误。
`exit(3)` 会把 3 原样返回。

同源代码还编出两个变体：`jhp-win.exe`（GUI 子系统，无控制台，致命错误弹消息框，等同
`php-win.exe`）和 `jhpdbg.exe`（诊断 shell：`:help`、`:info`、`:modules`、`:quit`，其余输入
按 JS 求值）。

### CGI

```bash
# 由 Web 服务器调用
JHP_INI=/etc/jhp.ini jhp-cgi
# 手动单发（从当前环境读 SCRIPT_FILENAME）
jhp-cgi -f /srv/site/index.jhp
```

- 从环境变量取 `SCRIPT_FILENAME`（或 `-f`）；`cgi.fix_pathinfo=1` 时按 `PATH_INFO` 拆分。
- 请求体从 stdin 读，上限 `post_max_size`；超限先把 body 读完，再输出
  `Status: 413 Request Entity Too Large` 和一行说明。
- 响应头逐行输出，末尾空行；脚本没设 `Content-Type` 时补 `default_mimetype`。
- 状态文案表覆盖 2xx/3xx/4xx/5xx 的常见码，不会出现 `Status: 413 OK` 这种。

Apache 侧最简：

```apache
ScriptAlias /jhp/ "/opt/jhp/jhp-cgi"
Action application/x-jhp /jhp/jhp-cgi
AddHandler application/x-jhp .jhp
```

### FastCGI（jhp-fpm）

```bash
jhp-fpm                                  # 127.0.0.1:9000，2 个 worker
jhp-fpm -l unix:/run/jhp.sock            # Unix socket
jhp-fpm -l 0.0.0.0:9000 -w 8 -c /etc/jhp.ini
```

| 项 | 说明 |
|---|---|
| `-l <addr>` | `host:port` 或 `unix:/path`；默认取 `jhp.fpm.listen` |
| `-w <n>` | worker 数；默认取 `jhp.fpm.max_children` |
| `-c <path>` | ini 路径（也可用 `-y`） |

协议支持：`BEGIN_REQUEST`、`PARAMS`、`STDIN`、`ABORT_REQUEST`、`GET_VALUES`（不回包，
直接忽略）；响应走 `STDOUT` + `END_REQUEST`，支持 keep-alive（同一连接多请求）。
POSIX 用 `fork()` 起 worker，Windows 用线程（每个 worker 一个独立引擎）。

nginx 需要显式传 `SCRIPT_FILENAME`（FastCGI 不传这个参数，JHP 无脚本可跑）；
`fastcgi.conf` 里的其余参数照常带。

### Apache 模块

```apache
LoadModule jhp8_module "C:/jhp/jhp8apache2_4.dll"   # Linux: /opt/jhp/jhp8apache2_4.so
JHPIniPath "C:/jhp/jhp.ini"                        # 可选
AddType application/x-httpd-jhp .jhp
<FilesMatch "\.jhp$">
    SetHandler application/x-httpd-jhp
</FilesMatch>
```

模块把请求的环境映射成 `$_SERVER`（`HTTP_*`、`SERVER_*`、`REMOTE_ADDR`），状态码与头直接
作用于 `request_rec`；`.htaccess` 无法改 JHP 的 ini（进程级配置）。

### 嵌入宿主

`libjhp.h` 是给 C/C++ 宿主用的（FrankenJHP、Caddy 插件、测试程序）：

```c
#include "libjhp.h"

char err[512];
jhp_engine *e = jhp_engine_new(
    "{\"root\":\"/srv/site\",\"ini\":\"/etc/jhp.ini\","
    "\"values\":{\"display_errors\":\"0\"}}", err, sizeof err);
if (!e) { fprintf(stderr, "jhp: %s\n", err); return 1; }

jhp_result r;
const char *req = "{\"method\":\"GET\",\"uri\":\"/index.jhp\","
                  "\"scriptFilename\":\"/srv/site/index.jhp\","
                  "\"headers\":{\"Host\":\"example.test\"}}";
if (jhp_engine_exec(e, req, &r) == 0)
    printf("%d\n%.*s\n", r.status, (int)r.headers_len, r.headers);
jhp_result_free(&r);
jhp_engine_free(e);
```

| 接口 | 说明 |
|---|---|
| `jhp_engine_new(options_json, err, n)` | 每线程一个。`options_json` 支持 `root`、`ini`、`values`（ini 覆盖）、`appRoot`（`ext/` 位置）、`bundle`（接受但忽略） |
| `jhp_engine_exec(e, request_json, &out)` | 跑一个请求。`request_json` 字段：`method`、`uri`、`query`、`scriptFilename`、`scriptName`、`pathInfo`、`headers`（对象）、`body`（**base64**）、`protocol`、`serverName`、`serverPort`、`remoteAddr`、`https`、`serverSoftware` |
| `jhp_result_free(&out)` | 释放 `headers`/`body`/`error` |
| `jhp_engine_free(e)` | 销毁引擎与该线程的 runtime |
| `jhp_engine_version()` / `jhp_engine_ready(e)` | 版本串 / 是否启动成功 |

`out.body` 是 JSON envelope：`{"status":200,"headers":"Name: value\r\n","body":"<base64>"}`，
二进制输出也能过边界。**不要 `dlclose`/`FreeLibrary` 这个库**：QuickJS 与扩展注册的状态
活得比 unmap 长。

---

## 标准库参考

`prelude` 提供 400 多个 PHP 风格函数，全部是纯 JS 实现（少数走 `__jhp` 的 C 原语）。
下面按手册章节分类列出；标注 ⚠ 的是与 PHP 有语义差异、值得单独看一眼的。

### 输出与缓冲

`echo` `print` `ob_start` `ob_get_contents` `ob_get_level` `ob_get_clean` `ob_end_clean`
`ob_end_flush` `ob_flush` `flush` `printf` `vsprintf` `print_r` `var_dump` `var_export`
`phpinfo`

### 类型与判断

`is_object` `is_function` `is_callable` `is_numeric` `is_scalar` `is_iterable` `is_countable`
`isset` `empty` `gettype` `get_debug_type` `intval` `floatval` `strval` `boolval`
`settype` `serialize` `unserialize`

⚠ **`is_array()` 没有**，用 `Array.isArray($v)`（`is_int`/`is_string`/`is_bool`/`is_float`/
`is_null` 同理，见 `tools/js-native-map.txt`）。

⚠ `gettype()` 按 JS 值判断：整数是 `integer`、非整数是 `double`，没有 PHP 的 `resource`。
⚠ `serialize()` 产出**真正的 PHP 文本格式**（`a:1:{s:1:"a";i:1;}`），`unserialize()` 吃同样的
文本，可以和 PHP 互转；只是对象会拍平成关联数组（没有 PHP 的类名与属性可见性）。

### 字符串

`strlen` `substr` `strpos` `stripos` `strrpos` `strripos` `strstr` `stristr` `strrchr`
`str_replace` `str_ireplace` `str_pad` `strtolower` `strtoupper` `ucfirst` `lcfirst` `ucwords`
`trim` `ltrim` `rtrim` `explode` `implode` `join` `strrev` `str_split` `substr_count` `substr_compare`
`substr_replace` `nl2br` `htmlspecialchars` `htmlentities` `html_entity_decode` `strip_tags`
`addslashes` `stripslashes` `addcslashes` `stripcslashes` `quotemeta` `strtr` `chunk_split`
`strpbrk` `strspn` `strcspn` `wordwrap` `sprintf` `number_format` `bin2hex` `hex2bin` `chr`
`ord` `strcmp` `strcasecmp` `strncmp` `strncasecmp` `strnatcmp` `strnatcasecmp` `levenshtein`
`similar_text` `soundex` `metaphone` `count_chars` `str_word_count` `str_getcsv` `md5_file`
`sha1_file`

⚠ `htmlspecialchars()` 默认 `ENT_QUOTES | ENT_SUBSTITUTE | ENT_HTML401`，与 PHP 8 一致。
⚠ `bin2hex()`/`hex2bin()` 走 UTF-8 字节视图；`hex2bin()` 的输入必须能解码成合法 UTF-8。
⚠ `str_pad()` 的第四个参数只认 `STR_PAD_LEFT/RIGHT/BOTH`。
⚠ `sprintf()` 支持 `%s %d %u %f %x %X %o %c %% %b` 与宽度/精度；`%i` 按 `%d` 处理。

### 数组

`count` `array_keys` `array_values` `array_merge` `array_merge_recursive` `array_map`
`array_filter` `array_reduce` `array_slice` `array_splice` `array_pad` `array_product`
`array_rand` `in_array` `array_search` `array_sum` `array_unique` `array_flip` `array_combine`
`array_fill` `array_fill_keys` `range` `array_key_exists` `array_key_first` `array_key_last`
`array_reverse` `array_chunk` `array_column` `array_count_values` `array_diff` `array_diff_key`
`array_diff_assoc` `array_intersect` `array_intersect_key` `array_intersect_assoc`
`array_replace` `array_replace_recursive` `array_walk` `array_walk_recursive` `array_multisort`
`array_is_list` `sort` `rsort` `usort` `uasort` `uksort` `asort` `arsort` `ksort` `krsort`
`shuffle` `reset` `current` `key` `next` `prev` `end`

⚠ 关联数组是 JS 对象，键顺序是插入顺序（与 PHP 8 相同）；数字键在对象里会变成字符串键。
⚠ `sort()` 系列修改原数组并返回 `true`（PHP 也是），`array_multisort()` 只支持"按列排序"
的常见用法。

### JSON / 正则 / URL

`json_encode` `json_decode` `json_last_error` `json_last_error_msg` `preg_match`
`preg_match_all` `preg_replace` `preg_replace_callback` `preg_split` `preg_grep` `preg_quote`
`preg_last_error` `urlencode` `urldecode` `http_build_query` `parse_url` `parse_str`

⚠ `preg_*` 的 pattern 交给 JS `RegExp`：支持 `g i m s u y` 修饰符、`\A`→`^`、`\z`→`$`，
`x`（扩展模式）被忽略；PCRE 专有的 `(?P<name>…)`、条件组、占有量词不支持。
⚠ `json_encode()` 默认转义 `/` 与非 ASCII（同 PHP）；要中文可读加 `JSON_UNESCAPED_UNICODE`。
⚠ `parse_url()` 返回关联数组，缺的键不出现（不是 null）。

### 文件与目录

`file_get_contents` `file_put_contents` `file_exists` `is_file` `is_dir` `is_readable`
`is_writable` `is_executable` `filesize` `filemtime` `filectime` `fileatime` `fileperms`
`filetype` `file` `readfile` `fopen` `fread` `fwrite` `fclose` `fseek` `ftell` `feof`
`fflush` `fgets` `fputs` `fgetc` `fpassthru` `rewind` `tmpfile` `tempnam` `sys_get_temp_dir`
`unlink` `rename` `copy` `mkdir` `rmdir` `scandir` `opendir` `readdir` `rewinddir` `closedir`
`dir` `realpath` `getcwd` `chdir` `basename` `dirname` `pathinfo` `glob` `fnmatch` `stat`
`lstat` `fstat` `touch` `chmod` `chown` `disk_free_space` `symlink` `link` `readlink`
`clearstatcache` `parse_ini_file` `move_uploaded_file` `is_uploaded_file` `fgetcsv` `fputcsv`

⚠ `file_get_contents('http://…')` / `https://` 走内置 HTTP 客户端（见下）；`ftp://` 不支持。
⚠ `fopen()` 的模式支持 `r r+ w w+ a a+ b t`；不支持 `x`/`c`（用 `file_exists()` 自己判）。
⚠ `glob()` 只展开最后一段（`dir/*.jhp` 可以，`**` 不行）。

### 日期与时间

`time` `microtime` `hrtime` `mktime` `gmmktime` `date` `gmdate` `idate` `getdate` `strtotime`
`checkdate` `cal_days_in_month` `date_default_timezone_set` `date_default_timezone_get` `sleep`
`usleep`

⚠ 一切都按 `date.timezone` 解释（空=UTC），**不读宿主 TZ**。`date.timezone` 支持
`Asia/Shanghai` 这类 IANA 名与 `+08:00` 这类偏移，内置时区表（含 DST 规则）。
⚠ `strtotime()` 接受 `YYYY-MM-DD`、`YYYY/MM/DD`、`MM/DD/YYYY`、`DD.MM.YYYY`、
`YYYYMMDD[HHMMSS]`、`5 Mar 2026`、`Mar 5, 2026`、裸 `HH:MM[:SS]`，以及 `+1 day`/`-2 weeks`
这类相对后缀；认不出的返回 `false`。
⚠ `date()` 的格式字符覆盖 PHP 常用集：`Y y m n d j H G h g i s u v U D l N w z W t L o
a A c r e T Z O P I S`；`B`（Swatch 时间）没有。

### HTTP、Cookie 与头

`header` `header_remove` `headers_sent` `headers_list` `http_response_code` `setcookie`
`setrawcookie` `getallheaders`

⚠ `header()` 的 name/value 含 CR/LF 时返回 `false`（防响应头注入），PHP 8 同样拒绝。
⚠ 同名响应头是**替换**（后一次覆盖前一次），只有 `Set-Cookie` 追加——这一点与 PHP
的 `header($l, false)` 习惯相反：除 `Set-Cookie` 外发不出多个同名头。
⚠ `header()` 的第二个参数 `replace` 目前被忽略，行为固定为上面那样。
⚠ 裸 `Location:` 自动把状态码改成 302。

### 会话

`session_start` `session_id` `session_status` `session_write_close` `session_destroy`
`session_unset` `session_regenerate_id` `session_name`

⚠ 没有 `session_save_path()`；目录用 `ini_set('session.save_path', …)` 改。

文件会话：`<save_path>/jhp-sess-<id>`，内容是 JSON，写文件后 `chmod 0600`；写入走
"临时文件 + rename"，多 worker 并发不会读到半个文件。Cookie 里的 id 必须是
`[A-Za-z0-9]{16,64}`，否则视为新会话（防路径穿越）。

### 密码学与哈希

`md5` `md5_file` `sha1` `sha1_file` `sha512` `crc32` `hash` `hash_hmac` `hash_file`
`hash_algos` `hash_pbkdf2` `hash_equals` `base64_encode` `base64_decode` `random_bytes`
`random_int` `uniqid` `password_hash` `password_verify` `password_get_info`
`password_needs_rehash` `crypt`

⚠ **`password_hash()` 不是 KDF**：它的输出是 `$jhp$<cost>$<salt>$sha256(pw+salt)`，只做了
一次 SHA-256。它比明文强，但**不能**当 bcrypt/argon2 用。要抗爆破请用
`hash_pbkdf2('sha256', $pw, $salt, 100000)` 并自己存参数。
⚠ `crypt()` 的 `$1$`/`$5$`/`$6$` 与 PHP 逐字节一致，可以验证老的 `/etc/shadow` 记录。
⚠ `random_int()` 基于 `Math.random()`，**不是**密码学安全；要安全随机用 `random_bytes()`。

### 压缩

`gzcompress` `gzuncompress` `gzencode` `gzdecode` `gzdeflate` `gzinflate` `zlib_encode`
`zlib_decode`

⚠ 自带 inflate/deflate，不链接 zlib。二进制载荷以 **base64 文本**跨界（JHP 字符串是 UTF-8），
需要原始字节时自己 `base64_decode()`。解压输出受 `zlib.max_output_size` 限制。

### 网络

`gethostbyname` `gethostbyaddr` `checkdnsrr` `fsockopen` `pfsockopen` `stream_get_contents`
`get_headers` `file_get_contents`（`http(s)://`）`httpFetch`（内部接口）

⚠ `fsockopen()` 支持 `tcp://`、`udp://`、`unix://`，超时以秒计；`ssl://` 不支持（无 TLS 栈）。
⚠ HTTP 客户端的响应体上限 `http.max_response_size`（默认 32M），重定向最多 5 跳。

### 进程与执行

`exec` `shell_exec` `system` `passthru` `escapeshellarg` `escapeshellcmd` `proc_open`
`proc_close` `getmypid` `sys_getloadavg`

⚠ `exec($cmd, $output, $status)` 的后两个参数要传**对象**：`exec($cmd, $o = {}, $s = {})`，
之后读 `$o.value` / `$s.value`；`proc_open()` 返回的句柄结构与 PHP 不同，详见
[`COMPAT.md`](COMPAT.md)。
⚠ 输出没有上限：`shell_exec("yes")` 会一路吃内存，自己加 `head`。

### 错误与信息

`error_log` `trigger_error` `error_reporting` `set_error_handler` `restore_error_handler`
`error_get_last` `error_clear_last` `php_sapi_name` `phpversion` `version_compare`
`extension_loaded` `get_loaded_extensions` `php_uname` `gethostname` `memory_get_usage`
`memory_get_peak_usage` `set_time_limit` `ignore_user_abort` `connection_aborted`
`connection_status` `register_shutdown_function` `function_exists` `get_defined_vars`
`compact` `extract` `define` `defined` `constant` `interface_exists`

### 数学

JHP 只保留"JS 内建表达不了"的那部分：

`round` `max` `min` `log` `deg2rad` `rad2deg` `intdiv` `fdiv` `mt_rand` `mt_srand`
`mt_getrandmax` `rand` `decbin` `bindec` `dechex` `hexdec` `decoct` `octdec` `base_convert`

⚠ `abs`/`ceil`/`floor`/`sqrt`/`pow`/`exp`/三角/`fmod`/`pi` 等 30 个不起别名（与 JS 内建语义
完全一致），直接写 `Math.abs($x)`、`Math.PI`、`$a ** $b`。映射表在 `tools/js-native-map.txt`。

### 类与对象

`class_exists` `method_exists` `property_exists` `get_class` `get_parent_class`
`get_object_vars` `get_class_methods` `is_a` `is_subclass_of` `spl_object_hash`
`spl_autoload_register` `spl_autoload_unregister` `spl_autoload_call` `call_user_func`
`call_user_func_array`

⚠ `get_class()` 对普通对象返回 `"Object"` 或构造器名，取决于是否有 `constructor.name`。
⚠ 自动加载只在 JS 侧生效（模板里 `class` 声明是普通 JS 类），不要指望 `use`/`namespace`。

### 过滤器与字符类型

`filter_var` `filter_input` `filter_has_var` `filter_list` `ctype_digit` `ctype_alpha`
`ctype_alnum` `ctype_space` `ctype_upper` `ctype_lower` `ctype_punct` `ctype_xdigit`

`filter_var()` 支持 `FILTER_VALIDATE_INT/BOOLEAN/FLOAT/EMAIL/URL/IP/REGEXP` 与
`FILTER_SANITIZE_*` 的常用项；`INPUT_GET/POST/COOKIE/SERVER/ENV` 五路都可用。

---

## 扩展开发

### 一个扩展长什么样

```c
#include "jhp_ext.h"          /* 带上 jhp.h、quickjs.h 和返回值工具 */

static JSValue x_greet(jhp_args *a) {
    const char *who = jhp_arg_string(a, 0, NULL);   /* 0 = 参数下标 */
    return jhp_ret_string(a, who ? who : "world");
}
static JSValue x_sum(jhp_args *a) {
    int i, n = jhp_arg_count(a);
    double s = 0;
    for (i = 0; i < n; i++) s += jhp_arg_double(a, i, 0);
    return jhp_ret_double(a, s);
}
static JSValue x_ini(jhp_args *a) {           /* 读 ini：键要带 jhp. 前缀 */
    const char *k = jhp_arg_string(a, 0, NULL);
    const char *d = jhp_arg_string(a, 1, "");
    return jhp_ret_string(a, jhp_ini_get(k ? k : "", d ? d : ""));
}

static const jhp_function_entry functions[] = {
    { "jhp_demo_greet", x_greet, 1 },
    { "jhp_demo_sum",   x_sum,  -1 },     /* argc < 0 = 变参 */
    { NULL, NULL, 0 }
};

static int req_startup(jhp_request *r) { (void)r; return 0; }

static jhp_module mod = {
    JHP_MODULE_ABI,          /* 必须与宿主一致，当前 20261223u */
    "jhp_demo", "1.0",
    NULL,                    /* module_startup：进程启动一次 */
    req_startup,             /* request_startup：每请求 */
    NULL,                    /* request_shutdown */
    NULL,                    /* module_shutdown */
    functions,
    { 0 }
};
JHP_EXT_ENTRY(mod)
```

### 编译与加载

```bash
# Linux/macOS
cc -shared -fPIC -I<jhp>/include -I<jhp>/third_party/quickjs \
   demo.c -o ext/jhp_demo.so
# Windows（MSVC，注意导出 thunk 与 CRT 一致）
cl /LD /I<jhp>\include /I<qjs> demo.c /Fe:ext\jhp_demo.dll
```

```ini
extension_dir = "ext"
extension = jhp_demo
```

加载失败（ABI 不匹配、符号缺失、`extension_dir` 不对）会记一条 ERROR，`jhp -m` 看不到它。
扩展只能链接 `jhp8ts.dll`/`jhp8.dll` 导出的公共 API（`JHP_MODULE_EXPORT` 那一套），不要
去碰 `jhp_request` 的内部结构。

### 参数与返回值工具

| 函数 | 说明 |
|---|---|
| `jhp_arg_count(a)` | 实参个数 |
| `jhp_arg_string(a, i, &len)` | 第 i 个参数转字符串（**借用**，不要 free），缺省返回 `NULL` |
| `jhp_arg_int/double/bool(a, i, dflt)` | 带默认值 |
| `jhp_arg_is_undefined(a, i)` | 是否没传 |
| `jhp_ret_string/string_len/int/double/bool/null/undefined` | 构造返回值 |
| `jhp_ret_array(a, n)` + `JS_SetPropertyUint32` | 构造数组 |
| `jhp_read_file` / `jhp_write_file` / `jhp_temp_dir` / `jhp_now_ms` / `jhp_random_bytes` | 运行时服务 |

出参（PHP 的 `&$out`）在 JHP 里是**传对象/数组进来改**，不要试图返回多个值。

### 生命周期与线程

- `module_startup`：进程内一次，早于任何请求；这里不要建 JS 值。
- `request_startup`：每请求一次，此时 `a->request` 可用，适合读 ini、建缓存。
- 同一个扩展会被多个 worker 线程同时调用，**静态变量要么只读、要么自己加锁**。
- 不要在扩展里长期持有 `JSValue`（runtime 随请求销毁）。

---

## 内置扩展

### jhp_mbstring（UTF-8）

`mb_strlen` `mb_substr` `mb_strpos` `mb_strtolower` `mb_strtoupper` `mb_str_split`
`mb_strwidth` `mb_convert_case` `mb_internal_encoding` `mb_substr_count`
`mb_convert_encoding` `mb_check_encoding`

内部编码恒为 UTF-8；`mb_convert_encoding()` 是码点级转换，目标字符集表示不了的字符变成
`?`。

### jhp_apcu（共享内存缓存）

`apcu_store` `apcu_add` `apcu_fetch` `apcu_delete` `apcu_exists` `apcu_inc` `apcu_dec`
`apcu_clear_cache` `apcu_cache_info` `apcu_sma_info` `apcu_enabled`

`apcu.shm_size` 决定段大小（不写时 **2 MiB**，`jhp.ini-production` 里配的是 `32M`）。

⚠ **只存标量**：bool、整数、浮点、字符串；字符串上限 **1008 字节**，键上限 **63 字节**，
超出或存数组/对象时 `apcu_store()`/`apcu_add()` 直接返回 `false`（不会静默转成
`"[object Object]"`）。要缓存结构就先 `json_encode()` 成字符串。

### jhp_mysqli（MySQL 客户端）

连接与查询：

```
mysqli_connect  mysqli_connect_error  mysqli_connect_errno  mysqli_close
mysqli_query  mysqli_real_query  mysqli_error  mysqli_errno  mysqli_insert_id
mysqli_affected_rows  mysqli_get_server_info  mysqli_get_host_info  mysqli_get_client_info
mysqli_real_escape_string  mysqli_escape_string  mysqli_set_charset  mysqli_select_db  mysqli_ping
mysqli_begin_transaction  mysqli_commit  mysqli_rollback  mysqli_autocommit
```

结果集：

```
mysqli_num_rows  mysqli_num_fields  mysqli_data_seek  mysqli_free_result
mysqli_fetch_assoc  mysqli_fetch_row  mysqli_fetch_array  mysqli_fetch_object
```

`mysqli.default_host/_user/_pw/_port` 提供默认连接参数。

⚠ **没有预处理语句**：`mysqli_prepare` / `mysqli_stmt_*` 都未实现，也没有字段元数据
（`mysqli_fetch_field`）与二进制协议。拼 SQL 时一律用 `mysqli_real_escape_string()`，
或把参数化交给自写的扩展——这是本扩展最需要注意的边界。

### jhp_mail（SMTP 客户端）

`mail` `mail_last_error`

`mail.transport=file` 时把整封信写成 `.eml` 落到 `mail.save_dir`，不碰网络——测试就用这个。
SMTP 侧支持 EHLO、AUTH PLAIN/LOGIN、`MAIL FROM`/`RCPT TO`/`DATA`、点填充，超时
`mail.timeout`；不支持 TLS。

### jhp_demo（示例扩展）

`jhp_demo_greet` `jhp_demo_sum` `jhp_demo_ini` `jhp_demo_version` —— 拿来对照着写自己的。

---

## 安全与资源限制

### 四道上限

| 参数 | 管什么 | 超限表现 |
|---|---|---|
| `memory_limit` | JS 堆（QuickJS runtime 的 malloc） | JS 异常 `out of memory`，500 |
| `post_max_size` | 请求体（含上传） | 413，模板不执行 |
| `http.max_response_size` | HTTP 客户端响应体 | 返回 `false` + WARN |
| `zlib.max_output_size` | 解压输出 | 返回 `false` + WARN |
| `max_execution_time` | 墙钟时间 | 504，异常文本含 `interrupted` |

前两个在 C 侧生效，后两个在 JS 原语里生效；四个都在 SAPI 之间一致（Apache 也读 ini，
不再写死 64MB）。

### 会话与上传

- 会话文件 `0600`，写入走临时文件 + rename；id 经过白名单校验，避免 `../` 穿越。
- 上传临时文件写在系统临时目录、`0600`、随机名，请求结束即删。
- 上传文件名只用 `$_FILES[...]['name']` 展示，落盘要自己清洗（`basename()` + 白名单后缀）。

### 错误页与信息泄露

- 生产环境：`display_errors=0`、`log_errors=1`、`expose_jhp=0`、`error_reporting="E_ALL & ~E_NOTICE"`。
- 打开 `html_errors=1` 时错误文本（含异常消息、模板文件名）会被 HTML 转义，
  不会变成活标记。
- `phpinfo()` 会打印 ini 原文，只在调试时给可信来源。

### 密码学注意

`password_hash()` 是加了盐的单次 SHA-256（见上），**不抗离线爆破**；`random_int()` 不是
安全随机源。生产上的口令散列请用 `hash_pbkdf2()` 或调用外部服务。

---

## 调试

| 手段 | 用法 |
|---|---|
| 语法检查 | `jhp -l file.jhp`，报第一个错误的位置 |
| 单发执行 | `jhp file.jhp` / `jhp-cgi -f file.jhp` |
| 交互 | `jhpdbg`，输入 JS 求值，`:info` 看 ini，`:modules` 看扩展 |
| 错误日志 | `log_errors=1` + `error_log=path`，格式 `[时间] level: 消息` |
| 行号 | 异常栈里的 `文件:行:列` 已被映射回**模板源文件**；`template.cache=0` 时同样准确 |
| 内存 | `memory_get_usage()` / `memory_get_peak_usage()` |
| 版本 | `jhp -v`、`jhp -i`、`phpversion()`、`JHP_BUILD_ID` |

模板缓存关掉（`template.cache=0`）不影响行号，只影响速度；`compile.check_mtime=0` 则必须
重启才能看到模板改动。

---

## 性能

- **模板编译缓存**是最大的杠杆：编译结果按"路径 + mtime"缓存，进程内全局共享，多 worker
  只编译一次。生产上保持 `template.cache=1`、`compile.check_mtime=1`。
- **每请求一个 QuickJS runtime** 是设计选择（隔离、无状态泄漏），代价是 prelude 的装载
  成本；这个成本已经压到毫秒级（prelude 编译结果是 C 数组，不读盘）。
- 大量小 include 会放大编译与内联开销：能合并的片段合并，能放进同一个文件的别拆。
- 热数据放 `apcu_store()`，避免每请求重算；跨进程可见、有锁。
- 输出大响应用 `ob_start()` 控制粒度，避免多次小写（SAPI 每次写都有系统调用）。
- 没有 JIT、没有 opcache：CPU 密集的逻辑建议放到扩展里用 C 做。

---

## 与 PHP 的差异（摘要）

完整清单见 [`COMPAT.md`](COMPAT.md)。最常踩的几条：

1. **字符串是 UTF-8 文本**：`strlen()` 给字节数，但没有"非法字节串"。
2. **没有 `&` 引用**：出参传对象/数组；数组默认按值语义看起来一致（其实是共享引用，
   写时复制不存在，`$b = $a` 之后改 `$b` 会影响 `$a` —— 需要复制请 `$b = [...$a]`）。
3. **`include` 返回解析后的路径**（失败 `0`），不是 `1`/`false`。
4. **`password_hash()` 不是 bcrypt**（见"安全"）。
5. **`preg_*` 是 JS 正则**，PCRE 专有语法不支持。
6. **`serialize()` 的对象会拍平**：文本格式与 PHP 兼容，但对象反序列化回来是关联数组。
7. **没有 heredoc/nowdoc、没有 `and/or/xor`、没有 `$GLOBALS`**。
8. **`exec()` 出参是对象**，`proc_open()` 的句柄结构不同。
9. **时间只认 `date.timezone`**，不读宿主 TZ。
10. **`flock()` 恒 false**（没有接文件锁）；并发互斥用 APCu。

---

## 常见问题

**Q：`.jhp` 里能直接写 `<script>` 和 `<?= $x ?>` 混排吗？**
能，文本段原样输出；`<?= ?>` 输出 `String(expr)`，不转义（要转义用 `htmlspecialchars()`）。

**Q：为什么 `$a = [1,2]; $b = $a; $b[] = 3;` 之后 `count($a)` 是 3？**
JS 数组是引用类型，JHP 没有 PHP 的写时复制。要独立副本用 `$b = array_slice($a, 0)` 或
`$b = [...$a]`。

**Q：模板里 `globalThis.foo` 拿不到我 `function foo(){}` 的定义？**
模板体是函数作用域，声明不挂到 `globalThis`（但 `function_exists('foo')` 是 true）。

**Q：改了 `.jhp` 不生效？**
先确认 `template.cache` 与 `compile.check_mtime`；再看 ini 是不是读到了可执行文件同目录
那份（`jhp -i` 打印生效值）。

**Q：`str_repeat()` 之类"PHP 有但 JHP 没有"的函数怎么办？**
用 JS 原生写法（`"x".repeat(3)`）；`docs/PHP-COVERAGE.md` 列出全部缺口与替代方案。

**Q：能跑 Composer 包 / 框架吗？**
不能。JHP 是模板运行时，不是 PHP 解释器：没有 `namespace`、autoload 协议、`composer.json`
语义。移植时把框架层换成自己的路由和数据库访问。

**Q：并发安全吗？**
一个 worker 一请求一线程，请求之间不共享 JS 状态；共享的只有编译缓存和 APCu（都有锁）。
`ini_set()` 是线程局部的。

**Q：怎么在 Caddy 里跑？**
用 `libjhp` 嵌入（FrankenJHP 那条路），不要起子进程；一个 worker 一个引擎，
`jhp_engine_exec()` 返回 envelope，Caddy 侧把它转成 HTTP 响应。

**Q：支持 HTTP/2、TLS？**
都不在 JHP 里：由前面的 Caddy/nginx/Apache 终结，JHP 只处理已经解好的请求。

**Q：Windows 上为什么有 `jhp8ts.dll` 和 `jhp8apache2_4.dll` 两个 DLL？**
前者是运行时（所有 exe 共用），后者是 Apache 模块（由 httpd 加载）。`ext\*.dll` 是扩展，
`libjhp.dll` 是嵌入 ABI。

---

## 附录

### 构建选项

| 选项 | 默认 | 作用 |
|---|---|---|
| `JHP_THREAD_SAFE` | ON | 产物名 `jhp8ts`；OFF 则 `jhp8`（nts） |
| `JHP_BUILD_APACHE` | Windows ON / 其他 OFF | 编 Apache 模块（需要 httpd 头文件与 apache-dist） |
| `JHP_BUILD_CGI` | ON | `jhp-cgi` |
| `JHP_BUILD_FPM` | ON | `jhp-fpm` |
| `JHP_BUILD_DEBUGGER` | ON | `jhpdbg` |
| `JHP_BUILD_EXTENSIONS` | ON | `ext/` 下的扩展 |
| `JHP_BUILD_EMBED` | ON | `libjhp` |
| `JHP_BUILD_TESTS` | ON | 注册 ctest |
| `JHP_INSTALL` | ON | 生成 install 规则 |

### 测试清单（38）

`cli_hello` `cli_stdlib` `cli_mysqli` `cli_mail` `cli_include` `cli_exit` `cli_lint` `cli_eval`
`cli_magic` `cli_eof` `cli_str` `cli_apcu` `cli_objops` `cli_strfns` `cli_regress`
`cli_error_escape` `cli_deep_include` `cli_nocache_lines` `cli_include_dirs` `cli_include_expr`
`cli_compile_error_escape` `cli_env` `cli_zlib_limit` `cli_timezone` `embed_threads` `embed_hello`
`cli_empty_include` `cli_ini_dir` `cli_echo_if` `cli_compat` `cli_php_syntax` `cli_time`
`cli_parity` `cli_functions` `cli_lint_error` `conformance`（243 条对拍）`cgi_hello` `cgi_post_limit`

Release 与 ASan（`-fsanitize=address`，开 LSan）都是 38/38。

（以 `ctest -N` 的实际输出为准。）

### 目录速查

| 路径 | 内容 |
|---|---|
| `src/core/jhp_compile.c` | 模板编译器（切分、改写、内联、行映射） |
| `src/core/jhp_request.c` | 请求对象、执行、异常与错误页、include 运行时 |
| `src/core/jhp_engine.c` | 引擎/上下文、prelude 装载、内存与超时 |
| `src/core/jhp_ini.c` | ini 解析、覆盖层、日志 |
| `src/core/jhp_std_*.c` | 原语：fs、net、http、zlib、hash、sys、proc、os |
| `src/js/jhp_prelude.js` | 400 多个 PHP 风格函数、超全局、会话、时区 |
| `include/jhp.h` | 公共 API 与扩展 ABI |
| `include/libjhp.h` | 嵌入 ABI |
| `include/jhp_ext.h` | 写扩展用的头（含返回值工具） |
