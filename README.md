# JHP

**JHP 是一个用 QuickJS 跑起来的模板运行时：块里写的是 JavaScript，函数库给的是 PHP 那一套能力。**

模板标签是 JHP 自己的，块里的代码**不做任何改写**——原样交给 QuickJS。所以 JavaScript 怎么
写，模板里就怎么写：`$title` 是合法标识符、数组成员用 `.` 访问、字符串用 `replaceAll()`、
遍历用 `for…of`。PHP 的味道只出现在**函数层**：`htmlspecialchars()`、`date()`、
`count()`、`serialize()`、`session_start()` 这些都还在，因为它们干的事 JavaScript 自己没有。

```
<?js
var $title = "订单";
var $rows = db_rows();               // 模板里定义的函数就是普通 JS 函数
?>
<h1><?= htmlspecialchars($title) ?></h1>
<ul>
<?js for (const $r of $rows) { ?>
  <li><?= $r.id ?> — <?= htmlspecialchars($r.name) ?></li>
<?js } ?>
</ul>
```

| | |
|---|---|
| 版本 | 0.10.2 |
| 引擎 | QuickJS 0.19.0（构建时获取并固定版本，不 vendored） |
| 运行时 | C11，无第三方依赖（deflate、MD5/SHA、HTTP 客户端、SMTP 客户端都是自带的） |
| 函数库 | 410 个全局函数（覆盖 PHP 手册条目 428/428，另 54 条改成 JS 内建写法） |
| 测试 | 47 个 `ctest`（含 239 条与真 PHP 对拍的 conformance），Release 与 ASan 均全绿 |
| 平台 | Windows x64（MSVC，主目标）、Linux、macOS |

## 它是什么，不是什么

- **是**：一个**模板引擎 + 请求运行时**。模板标签、请求生命周期、超全局、ini、SAPI、
  扩展 ABI、嵌入 ABI 都有。用它渲染 `.jhp` 文件，一次请求跑完把响应交回来。
- **是**：一层“PHP 能力的 JavaScript 外壳”。凡是 JS 里没有对应物的功能（会话、上传、
  `serialize`、`gzcompress`、`mysqli`、`mail`、`preg_*`、`date()` 的时区表……）都按 PHP 的
  语义实现，函数名也照 PHP 取，方便直接查 PHP 手册。
- **不是**：PHP 语法兼容层。`$a->b`、`foreach ($a as $k => $v)`、`array()`、`if(): endif;`、
  `echo $x;`、双引号插值 `"$x"`、`include 'a.jhp';` 这些都是**语法错误**，不是“不支持”，
  因为 0.10.0 起编译器不再翻译任何 PHP 语法。改写法见下面的对照表。
- **不是**：PHP 的实现。没有 `php.exe`、没有 opcode、没有 opcache，也不链接任何 PHP 二进制。
- **不是**：Web 框架。路由、ORM、模板继承交给宿主或你自己写。

## 30 秒上手

```bash
python3 tools/fetch_deps.py          # 取 QuickJS 源码到 third_party/quickjs
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build               # 44/44

./build/bin/jhp examples/hello.jhp
./build/bin/jhp -r 'echo(strtoupper("hello"), " ", date("Y-m-d"), "\n");'
./build/bin/jhp -l examples/hello.jhp          # 只做语法检查
```

Windows（MSVC，x64）：

```powershell
python tools\fetch_deps.py
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
tools\package_win.ps1 -Build build\bin\Release   # 生成 dist\jhp-<ver>-win64.zip
```

发布包是“PHP 式拆分”：`jhp.exe` / `jhp-cgi.exe` / `jhp-fpm.exe` / `jhp-win.exe` / `jhpdbg.exe`
都是薄前端，真正的东西在共享运行时 `jhp8ts.dll` 里；`ext\*.dll` 是可选的扩展，
`libjhp.dll` 是给宿主进程内嵌用的。`JHP_THREAD_SAFE=OFF` 时运行时叫 `jhp8`（nts）。

## 模板语法就三条

| 写法 | 含义 |
|---|---|
| `<?js … js?>` | 代码块。里面的内容是**纯 JavaScript**，原样执行，可以跨多行 |
| `<?= expr ?>` | 输出 `String(expr)`（等价于 `__jhp.write(String(expr))`） |
| `<?js= expr js?>` | 同上，换了 `js` 前缀的写法 |
| `<?js … ?>` | 关闭标签写 `?>` 也行，和 `js?>` 等价 |
| `<? … ?>` | **不认**，原样输出（连标签一起打出来） |

规则细节：

- 关标签后紧跟的**一个换行**归标签所有，不进输出；
- 文本里的换行会保留在生成代码的行号上，所以报错行号始终等于模板行号；
- 代码块不完整（到文件结尾还没关）时，EOF 视为关闭，和 PHP 一样；
- 相邻两个代码块之间会自动补分隔：`<?js var $a = 1 js?><?js ($a) js?>` 不会粘成 `1($a)`。

## 从 PHP 模板改过来：对照表

| PHP 写法 | JHP 里的写法 | 说明 |
|---|---|---|
| `$o->p`、`$o->m()`、`$o?->p` | `$o.p`、`$o.m()`、`$o?.p` | 只有一个成员操作符，就是 `.` |
| `foreach ($a as $v)` | `for (const $v of $a)` | 值遍历 |
| `foreach ($a as $k => $v)` | `for (const [$k, $v] of Object.entries($a))` | 键值遍历 |
| `array(1,2)`、`['k' => 1]` | `[1, 2]`、`{ k: 1 }` | 没有关联数组，只有对象 |
| `if (...): … endif;` 等替代语法 | `if (...) { … }` | 只认花括号 |
| `echo $x;` | `echo($x);` | `echo` 是函数，可以多参：`echo($a, $b)` |
| `print $x;` | `print($x)` 或直接用 `echo()` | — |
| `"$x"`、`"{$a['k']}"` | `` `hi ${$x}` `` 或 `"hi " + $x` | 字符串里不再做变量替换 |
| `include 'a.jhp';` | `include_file('a.jhp')` | 是**调用**，返回值是解析后的路径，找不到给 `false` |
| `include_once`、`require`、`require_once` | `include_file_once()` | 只有两个：是否只包含一次 |
| `$a[] = $v;` | `$a.push($v)` | 没有追加语法 |
| `__FILE__` / `__DIR__` / `__LINE__` | `current_file()` / `current_dir()` / 无 | 运行时才知道自己在哪个文件里 |
| `compact()`、`extract()`、`get_defined_vars()` | 对象字面量、解构 | JS 没有可枚举的符号表 |
| `func_get_args()` 家族 | 剩余参数 `function f(...$rest)` | 同上 |
| `str_replace()`、`str_ireplace()` | `s.replaceAll(a, b)`、`s.replace(/a/gi, b)` | JS 原生就有，不再包一层 |

被删掉的东西是**故意**删的：它们是 PHP 的语法糖，而 JavaScript 有等价写法。留着会变成
“第二套拼写方式”，模板就越写越不像 JS。功能层没有删——`str_pad()`、`preg_replace()`、
`number_format()` 这类 JS 里确实没有的，一个不少。

## 五种跑法

| SAPI | 产物 | 用途 | 关键点 |
|---|---|---|---|
| CLI | `jhp.exe`、`jhp-win.exe`、`jhpdbg.exe` | 脚本、定时任务、`-r` 试语句、`-l` 查语法 | `jhp-win` 是 GUI 子系统（无控制台，错误弹窗）；`jhpdbg` 是诊断 shell（`:info`、`:modules`） |
| CGI | `jhp-cgi.exe` | Apache/nginx 的 CGI、以及 `jhp-cgi -f x.jhp` 单发 | 从环境读 `SCRIPT_FILENAME`；body 上限 `post_max_size`，超限回 `413` |
| FastCGI | `jhp-fpm.exe` | nginx / Apache `mod_proxy_fcgi` | `-l 127.0.0.1:9000` 或 `-l unix:/run/jhp.sock`，`-w N` 起 worker；POSIX 用 `fork()`，Windows 用线程 |
| Apache 模块 | `jhp8apache2_4.dll` | 把 `.jhp` 直接挂进 httpd | `LoadModule jhp8_module …` + `SetHandler application/x-httpd-jhp`；`JHPIniPath` 指定 ini |
| 嵌入 | `libjhp.dll` / `libjhp.so` | FrankenJHP、Caddy、自研宿主 | `jhp_engine_new/exec/free`，一个 worker 线程一个引擎，进程内运行，不走子进程也不走 FastCGI |

nginx 最简配置：

```nginx
location ~ \.jhp$ {
    fastcgi_pass 127.0.0.1:9000;
    fastcgi_param SCRIPT_FILENAME $document_root$fastcgi_script_name;
    fastcgi_param SCRIPT_NAME     $fastcgi_script_name;
    fastcgi_param REQUEST_METHOD  $request_method;
    fastcgi_param QUERY_STRING    $query_string;
    fastcgi_param CONTENT_TYPE    $content_type;
    fastcgi_param CONTENT_LENGTH  $content_length;
    include fastcgi_params;   # REMOTE_ADDR、SERVER_*、HTTP_* 等
}
```

## 一个能跑的组合示例

`layout/header.jhp`：

```html
<!doctype html>
<html><head><title><?= htmlspecialchars($title) ?></title></head><body>
```

`index.jhp`：

```
<?js
var $title = "首页";
include_file('layout/header.jhp');   // 相对路径按“当前文件”解析
?>
<h1><?= htmlspecialchars($title) ?></h1>
<?js
for (const $id of [3, 1, 2]) {
    echo("<p>#", $id, " ", date("H:i:s"), "</p>");
}
?>
</body></html>
```

- 模板单元在**全局作用域**里执行，所以 `header.jhp` 能直接看到 `index.jhp` 里的 `$title`；
- `include_file()` 的相对路径按**正在执行的文件**的目录解析，再退到 `include_path`、
  主脚本目录，嵌套多深都一样；
- `include_file()` 返回解析后的路径，`include_file_once()` 去重；找不到文件给 `false`。

## 配置

`jhp.ini` 的查找顺序（前者优先）：

1. `jhp -c <path>` / `jhp-cgi --ini <path>` / `jhp-fpm -c <path>` 指定的路径（可给目录）；
2. 环境变量 `JHP_INI`；
3. **可执行文件所在目录**的 `jhp.ini`；
4. 当前工作目录的 `jhp.ini`。

命令行 `-d key=value`（CLI 有，CGI/FPM 没有）在启动后写入线程局部覆盖层，`ini_set()` 同理。
键名可省略 `jhp.` 前缀，写 `memory_limit` 与 `jhp.memory_limit` 等价；`php.` / `PHP.` 也认。

仓库里有两份示例：`jhp.ini-production`（对外服务）、`jhp.ini-development`（本地调试）。
最常改的几项：

| 键 | 默认 | 说明 |
|---|---|---|
| `extension_dir` | `ext` | 扩展 DLL/so 的位置 |
| `include_path` | `.` | `;` 分隔（POSIX 也可 `:`），`include_file()` 的第二级搜索路径 |
| `display_errors` / `log_errors` / `error_log` | `1` / `0` / — | 错误页与日志；`html_errors` 决定是否转义并包 `<br />` |
| `max_execution_time` | `30` | 秒；`0` 表示不限 |
| `memory_limit` | `128M` | **只管 JS 堆**（QuickJS runtime 的 malloc 上限） |
| `post_max_size` | `64M` | 请求体上限（含 multipart 上传），超过回 413 |
| `http.max_response_size` | `32M` | `file_get_contents('http://…')` / `httpFetch()` 的响应体上限 |
| `zlib.max_output_size` | `64M` | `gzuncompress()` 等的解压输出上限（防压缩炸弹） |
| `template.cache` / `compile.check_mtime` | `1` / `1` | 模板编译缓存；关掉后错误行号仍按模板源文件报（行映射挂在请求上） |
| `session.save_path` / `session.name` / `session.gc_maxlifetime` | `""` / `JHPSESSID` / `1440` | 文件会话，默认 `<tmp>/jhp-sessions`，0600 权限，写临时文件 + chmod + rename |
| `date.timezone` | `UTC` | `date()`/`strtotime()` 只认它，不读宿主 TZ |

完整键表（27 个）与语义见 [`docs/MANUAL.md`](docs/MANUAL.md#5-配置)。

## 目录

```
src/core/        编译器、请求、引擎、ini、表和 std_* 模块（17 个 C 文件）
src/sapi/        cli / cgi / fpm / apache2handler / embed
src/js/          jhp_prelude.js —— 410 个 PHP 风格函数的 JS 实现（3796 行）
ext/             apcu / mail / mbstring / mysqli / demo（各自独立 DLL，走 jhp_module ABI）
include/         jhp.h（公共 API）、libjhp.h（嵌入 ABI）、jhp_ext.h（写扩展用）
docs/            MANUAL.md（手册）、COMPAT.md（功能对照）、CHANGELOG.md、PHP-COVERAGE.md
tests/           cases/（模板）、ini/、conformance/（239 条 PHP 对拍）、embed/
tools/           fetch_deps、fetch_quickjs、package_win、各类 smoke 脚本
.github/workflows/windows.yaml   MSVC x64 构建 + 打包 + 冒烟
```

## 写扩展

一个扩展就是一个导出 `jhp_module_entry()` 的 DLL：

```c
#include "jhp_ext.h"

static JSValue greet(jhp_args *a) {
    const char *who = jhp_arg_string(a, 0, NULL);
    return jhp_ret_string(a, who ? who : "world");
}
static const jhp_function_entry fns[] = { { "jhp_demo_greet", greet, 1 }, { NULL, NULL, 0 } };
static jhp_module mod = {
    JHP_MODULE_ABI, "jhp_demo", "1.0", NULL, NULL, NULL, NULL, fns, {0}
};
JHP_EXT_ENTRY(mod)
```

编成 `ext/jhp_demo.dll`，在 ini 里 `extension = jhp_demo`。`argc` 只是提示（像 PHP 的
arginfo），`JHP_MODULE_ABI` 必须与宿主运行时一致（当前 `20261223u`），不匹配会在加载时被拒绝。
完整流程见 [`docs/MANUAL.md`](docs/MANUAL.md#12-扩展开发)。

## 嵌进宿主

```c
jhp_engine *e = jhp_engine_new("{\"root\":\"/srv/site\",\"ini\":\"/etc/jhp.ini\"}", err, sizeof err);
jhp_result r;
if (jhp_engine_exec(e, request_json, &r) == 0)
    write_response(r.status, r.headers, r.body);   /* body 是 JSON envelope，内含 base64 */
jhp_result_free(&r);
jhp_engine_free(e);
```

一个 worker 线程创建一个引擎、用完就销毁；每个引擎自带 QuickJS runtime，帧内不共享状态
（只有编译缓存和 APCu 段是加锁共享的）。请求/响应的 JSON 契约见 `include/libjhp.h`。

## 测试

```bash
ctest --test-dir build                # 47 个用例
ctest --test-dir build -R cgi_        # 只看 CGI
python3 tools/run_conformance.py --jhp build/bin/jhp \
        --expected tests/conformance/expected.txt --cases tests/conformance/cases.txt
python3 tools/php_coverage.py --strict              # 428/428
python3 tools/fcgi_smoke.py build/bin/jhp-fpm       # 真 FastCGI 客户端
python3 tools/mysqli_smoke.py                        # 需要 JHP_MYSQL_TEST=1 与一个 MySQL
```

CI 在 Windows x64 上跑同一套：编译 → 47 个 ctest → FPM 冒烟 → Apache 模块冒烟 →
打包 `dist\jhp-<ver>-win64.zip` → 上传 artifact。

## 安全默认值

- `password_hash()` 是 PBKDF2-HMAC-SHA256（128 位随机盐，`opts.cost` 为迭代次数，默认 120000），
  `password_verify()` 按哈希串里的迭代次数重算并做常数时间比较；只实现这一种算法，
  传入 `"bcrypt"`、`"argon2id"` 之类返回 `false`，**不静默降级**；
- `random_int()`、`random_bytes()`、`randomHex()` 只用操作系统 CSPRNG（`/dev/urandom`，
  Linux 上再兜底 `getrandom()`；Windows `BCryptGenRandom`），取不到就抛错，不回退 `Math.random()`；
- `header()` 的名字/值不许带 CR/LF，同名头覆盖的分支同样校验；HTTP 客户端请求头按
  token / 逐行校验，也可以把 `{"Name":"value"}` 对象交给运行时拼装；
- 会话文件与上传临时文件以 `0600` 直接创建（`open(..., O_CREAT, 0600)`，没有先 0644 再 chmod
  的窗口），写入走随机名临时文件 + rename；
- `jhp.doc_root` 非空时，Web SAPI 拒绝执行文档根之外的脚本（403）；
- QuickJS 默认钉在 `v0.19.0`，并校验 tarball 的 SHA-256（`tools/fetch_quickjs.py`）。

## 三条最容易踩的兼容性

1. **字符串是 UTF-8 文本**，不是字节数组。`strlen("中文")` 是 6（字节数），但不存在
   “非法字节串”这种值：`hex2bin()` 遇到非 UTF-8 字节返回 `false`；`random_bytes(n)`
   返回 `n` 个由 CSPRNG 生成的可打印 ASCII 字符（94 个取值 = 6.55 bit/字节，需要满
   8 bit/字节熵时用 `randomHex(n)`）。
2. **没有引用的 `&`**。数组/对象天然共享；`preg_match()` 的出参传对象（`$m.value`）或数组。
3. **`echo` 是函数**。`echo $x;` 是语法错误，必须写 `echo($x);`；这也是把 PHP 模板搬过来时
   最常见的第一个报错。

## 许可

JHP 自身见 `LICENSE`。QuickJS 在构建时从官方源取，**源码包不含它的代码**；Windows
发布包（`tools/package_win.ps1` 生成）里附 `LICENSE-QuickJS.txt`。其余第三方组件见
`docs/THIRD-PARTY.md`。
