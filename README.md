# JHP — JavaScript Hypertext Preprocessor

JHP 是一个 **PHP 风格的模板/脚本运行时**：模板里用 `<?js ... js?>` 包裹代码，语言是 JavaScript，
引擎是 [QuickJS](https://github.com/quickjs-ng/quickjs)。对外形态刻意对齐 PHP：
`jhp.exe` + `jhp8ts.dll` 的「薄前端 + 共享运行时」拆分，`jhp-cgi.exe`、`jhp-fpm.exe`、
`jhpdbg.exe`、`jhp8apache2_4.dll`，以及 `ext\jhp_*.dll` 形式的扩展。

```jhp
<?js
var who = isset($_GET.who) ? $_GET.who : "world";
js?>
<h1>Hello, <?= htmlspecialchars(who) ?></h1>
<?js
echo "<p>现在是 " + date("Y-m-d H:i:s") + "</p>";
js?>
```

## Loading a real PHP extension binary

```bash
jhp --php-ext-dir=/path/to/php/ext --php-ext-load=bz2 script.jhp
```

```js
var c = bzcompress('hello');   // Uint8Array: real bytes, no base64
var d = bzdecompress(c);       // 'hello'
gettext('hello');              // 'hello'
php_ext_info();                // {mode:'direct', loaded:true, modules:[{name:'bz2',...}]}
```

JHP exports the Zend ABI itself, so the extension binary binds to JHP and runs inside the
process — no `php8ts.dll`.  Plain-function extensions (bz2, gettext) work today;
object/stream extensions need more of the ABI.  Details: `docs/PHP-EXT-DIRECT.md`.

## 特性

- **三种运行方式**：CLI、CGI、FastCGI（JHP-FPM），以及 Apache 2.4 模块（`mod_jhp` 等价物）。
- **薄前端 + 共享运行时**：所有 exe 只 `import` 一个 `jhp8ts.dll`，运行时只有一份，
  和 `php.exe` + `php7.dll` 的结构一致。
- **PHP 风格标准库**：字符串、数组、JSON、正则、文件、日期、HTTP、session、hash、数学/进制、
  常量（`define`/`defined`/`constant`）等 400+ 个函数在 `src/js/jhp_prelude.js` 里用 JS 实现，
  命名与语义对齐 PHP 手册（含 `serialize`/`unserialize`、`is_uploaded_file`/`move_uploaded_file`、
  `hash`/`hash_hmac` 的 md5/sha1/sha256/sha512、`crypt` 的 md5/sha256/sha512-crypt）。
- **PHP 语言层**：`$var`、关联数组字面量、`foreach`（两种写法）、`: ... end*;` 替代语法、
  双引号插值、`.` 与 `.=` 连接、`$a[] =` 追加，都按 PHP 语义编译，模板不用改写成 JS。
- **时区**：自带约 60 个常用时区（含美/欧/澳/新夏令时规则），Windows 无 tzdata 也能正确
  `date()`/`mktime()`/`strtotime()`；默认时区取 `date.timezone` ini，否则 UTC。
- **扩展机制**：`ext\jhp_apcu.dll`（共享内存缓存）、`ext\jhp_mbstring.dll`（UTF-8 字符串）、
  `ext\jhp_mysqli.dll`（MySQL/MariaDB 客户端）、`ext\jhp_demo.dll`（示例）。一个 DLL 导出一个
  `jhp_module_entry()` 即可，和 PHP 的 `get_module()` 同构。
- **模板编译缓存**：按 `path + mtime` 缓存编译结果，并记录每个被内联 include 的 mtime，
  任一依赖改动即失效；错误行号映射回模板行号。
- **PHP 风格的 include**：字面量路径（以及 `__DIR__ + '/x.jhp'` 这类常量表达式）在编译期内联并共享作用域，
  `__FILE__` / `__DIR__` / `__LINE__` 在编译期替换，`include_once` / `require_once` 只执行一次。
- **自带 MySQL 客户端**：`jhp_mysqli` 不链接 libmysqlclient，自己说 MySQL 线协议
  （text protocol），`mysqli_connect` / `mysqli_query` / `mysqli_fetch_assoc` … 的返回值与
  PHP 的 mysqli 逐行对得上（`tests/mysqli_parity.php` 与 `tests/cases/mysqli_parity.jhp` 同源对拍）。
  不支持预处理语句（`mysqli_stmt_*`）、TLS 和 `caching_sha2_password` 的 RSA 全量认证。
- **引擎随构建取最新**：QuickJS 不放进仓库，`cmake` 配置阶段从 quickjs-ng 官方发布
  下载最新版源码（按版本缓存、可指定 tag、可指本地树），所以每次构建用的都是上游当前版本。

## 构建

### Windows（MSVC 2022）

```powershell
python tools\fetch_deps.py            # 取最新 QuickJS（下载到用户缓存目录）
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
pwsh -File tools\package_win.ps1 -BuildDir build -Config Release
```

要连 Apache 模块一起编：

```powershell
python tools\fetch_deps.py --apache    # 拉 Apache Lounge 的 httpd 头文件与 .lib
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DJHP_BUILD_APACHE=ON
```

找不到 `third_party/apache/include/httpd.h` 时 CMake 只打印警告并跳过该模块，其余产物照常生成
（Linux 上会回退到系统 httpd 开发包）。`--apache-full` 会额外解出整棵 Apache 树，供
`tools/apache_smoke.py` 做真加载。
`fetch_deps.py` 会挑 Apache Lounge 上最新的 `httpd-2.4.x-…-Win64-VS*.zip`（站点换过
VS 版本，脚本按版本号取最大，不写死 VS17）。

### QuickJS：每次构建都取上游最新

仓库里不存 QuickJS 源码。`cmake` 配置阶段调用 `tools/fetch_quickjs.py`，从
[quickjs-ng](https://github.com/quickjs-ng/quickjs) 的官方发布取**最新 tag**，解包到
用户缓存目录（`~/.cache/jhp/quickjs/quickjs-<ver>`，Windows 上是
`%USERPROFILE%\.cache\jhp\quickjs`）。缓存按版本命名，所以第二次配置不再下载，
而一旦上游发了新版本，下一次配置就会自动用上。

```bash
python tools/fetch_quickjs.py --print-dir          # 预热，只打印源码路径
python tools/fetch_quickjs.py --version v0.18.0    # 指定 tag
python tools/fetch_quickjs.py --version master     # 跟随上游 HEAD（超过 24h 自动刷新）
python tools/fetch_quickjs.py --force              # 丢掉缓存重下
```

| CMake 变量 | 作用 |
| --- | --- |
| `-DJHP_QUICKJS_VERSION=v0.18.0` | 构建指定 tag（留空 = 最新发布） |
| `-DJHP_QUICKJS_VERSION=master` | 跟随上游主分支，每天自动刷新一次 |
| `-DJHP_QUICKJS_CACHE=D:/deps` | 改下载缓存位置 |
| `-DJHP_QUICKJS_DIR=/path/to/quickjs` | 直接用这棵树，完全不联网 |
| `-DJHP_QUICKJS_FETCH=OFF` | 禁止下载；此时必须同时给 `JHP_QUICKJS_DIR` |

配置时会打印实际用的版本，例如 `-- QuickJS 0.18.0 sources: ~/.cache/jhp/quickjs/quickjs-0.18.0`。
上游若有破坏性改动，构建会在编译或 ctest 阶段直接暴露，而不是几个月后才发现。
（0.9.10 已分别用 `v0.18.0` 与 `master` HEAD 各跑过一轮 18/18。）

第三方组件的许可证与来源见 `docs/THIRD-PARTY.md`；二进制包含
`LICENSE-QuickJS.txt`（内容取自本次构建实际使用的 QuickJS 树）。

### 交叉编译（Linux 上出 Windows 产物）

没装 Windows 也能先验证一遍 PE 侧的代码：

```bash
sudo apt-get install -y mingw-w64
cmake -S . -B build-win \
  -DCMAKE_TOOLCHAIN_FILE=tools/mingw-w64.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j
ls build-win/bin                    # jhp*.exe、jhp8ts.dll、libjhp.dll
```

产物与 MSVC 版同名同布局，用来提前发现只有 Windows 分支才会暴露的编译问题
（缺 `<direct.h>`、`getcwd` 不存在、DLL 命名不一致等）。发布仍以 MSVC 版为准。

### Linux / macOS

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

装在磁盘上的 httpd 开发包也能编出同一个模块（`lib/apache2` 或 `/usr/include/apache2`），
不需要 Apache Lounge：

```bash
sudo apt-get install -y apache2 apache2-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DJHP_BUILD_APACHE=ON
cmake --build build -j            # build/bin/jhp8apache2_4.so
python3 tools/apache_smoke.py --httpd /usr/sbin/apache2 \
        --module build/bin/jhp8apache2_4.so
```

`tools/apache_smoke.py` 写一份临时 `httpd.conf`，把模块真的 `LoadModule` 进 httpd，然后验证
查询串、POST 表单、chunked 上传、重复 `Set-Cookie`、`http_response_code(404)` 与错误状态页。
Windows 侧用同一脚本（CI 里是 `--apache-full` 解出的 `Apache24/bin/httpd.exe`）。

### 产物

| 文件 | 说明 |
| --- | --- |
| `jhp.exe` | 命令行解释器（`jhp -f a.jhp`、`jhp -r 'echo 1;'`、`-l` 语法检查、`-m` 模块列表） |
| `jhp-win.exe` | GUI 子系统版本，用于双击运行、无控制台场景 |
| `jhp-cgi.exe` | CGI/FastCGI 前端，给 Apache `mod_cgi`、IIS 等使用 |
| `jhp-fpm.exe` | FastCGI 进程管理器，nginx 用 `fastcgi_pass` 对接 |
| `jhpdbg.exe` | 交互式 REPL（`:info`、`:modules`、`:quit`） |
| `jhp8ts.dll` | 共享运行时（线程安全版；`-DJHP_THREAD_SAFE=OFF` 时为 `jhp8.dll`） |
| `jhp8apache2_4.dll` | Apache 2.4 模块 |
| `libjhp.dll` | 嵌入用共享库（FrankenJHP 等宿主 `dlopen` 它） |
| `libjhp.lib` / `include\*.h` | 嵌入库的导入库与头文件（`dist\lib`、`dist\include`） |
| `ext\jhp_*.dll` | 扩展 |

## 运行

```bash
# CLI
jhp examples/hello.jhp
jhp -r 'echo "hello";'
jhp -l examples/hello.jhp

# CGI
jhp-cgi -f examples/hello.jhp

# FPM（默认 127.0.0.1:9000，2 个 worker）
jhp-fpm -l 127.0.0.1:9000 -c jhp.ini
```

命令行另外还有 `--php-host=DIR --php-ext=openssl,zip`，见下面「PHP 扩展宿主」。

nginx 与 Apache 的配置样例在 `sapi/nginx/nginx.conf.example`、`sapi/apache/httpd.conf.example`。

## 嵌入（libjhp）

`libjhp.dll` / `libjhp.so` 把整个运行时包成一个 C ABI，宿主进程（FrankenJHP、自己的服务、
测试程序）用 `dlopen`/`LoadLibrary` 加载后直接在**本进程**里执行模板，没有子进程、没有 FastCGI。
头文件是 `include/libjhp.h`，6 个导出函数：

| 函数 | 说明 |
| --- | --- |
| `jhp_engine_new(options_json, err, err_size)` | 每个工作线程建一个引擎 |
| `jhp_engine_exec(engine, request_json, &result)` | 处理一个请求 |
| `jhp_result_free(&result)` | 释放一次响应 |
| `jhp_engine_free(engine)` | 线程退休时释放 |
| `jhp_engine_ready(engine)` | 启动是否成功 |
| `jhp_engine_version()` | 版本字符串 |

`options_json` 支持 `root`、`ini`、`appRoot`、`values`（ini 覆盖，可写 `memory_limit` 等）；
给了 `appRoot` 时会顺带把 `<appRoot>/ext` 设为 `extension_dir`。

`request_json` 的字段与 CGI 变量一一对应（`method`、`uri`、`query`、`scriptFilename`、
`scriptName`、`pathInfo`、`headers`、`body`(base64)、`protocol`、`serverName`、`serverPort`、
`remoteAddr`、`https`、`serverSoftware`）。成功时 `result.body` 是 JSON envelope：

```json
{"status":200,"headers":"Content-Type: text/html; charset=UTF-8\r\n","body":"PGh0bWw+"}
```

响应体用 base64，二进制输出与任意头值都能安全穿过 C 边界。

线程模型：引擎与线程绑定（运行时是 TLS 的一个 QuickJS runtime），`jhp_engine_free` 会回收本线程
的 runtime；多个 worker 各自独立，编译缓存与 APCu 共享段有锁。

FrankenJHP 用法：`go build -tags jhp_embed`，把 `libjhp.dll` 与 `jhp8ts.dll` 放在同一目录
（它的加载器会在 `LoadLibraryA` 报 126 后用 `LOAD_WITH_ALTERED_SEARCH_PATH` 重试），
`appRoot` 指向带 `ext\` 的目录即可。

## PHP 扩展宿主（可选）

想用 PHP 官方发行包 `ext\` 下的扩展（`php_openssl.dll`、`php_zip.dll`、`php_intl.dll` 等）时，
把 `--php-host` 指到官方包解压出来的目录即可——不用编译任何东西：

```bash
jhp --php-host=C:\php --php-ext=openssl,zip app.jhp
```

```php
<?js
$i = php_host_info();                 // {active, version, extensions: [...], error}
$iv = '0123456789abcdef';
$c  = php_ext_call_bytes('openssl_encrypt', 'secret', 'aes-128-cbc', $iv, 0, $iv);
echo php_ext_call('openssl_decrypt', array('b64' => $c), 'aes-128-cbc', $iv, 0, $iv);
js?>
```

做法是把官方 `php8ts.dll` 当**扩展宿主**：PHP 自己启动、自己按 `extension=` 加载自己的扩展、
自己执行函数，JHP 只给启动参数和输出缓冲区（不模仿 Zend ABI，也就不随 PHP 改版而崩）。
`ini` 里写 `jhp.php_host.dir` / `jhp.php_host.ext` 等价；不配时宿主不启动，行为与以前完全一致。
同名函数仍以 JHP 的为准（`strlen()` 还是 JHP 的，PHP 的走 `php_ext_call('strlen', ...)`）。
细节、二进制传参与限制见 `docs/PHP-HOST.md`。

## 模板语法

| 写法 | 含义 |
| --- | --- |
| `<?js ... js?>` | 代码块，多块共享同一函数作用域 |
| `<?js= expr js?>` / `<?= expr ?>` | 输出表达式的值（等价 `echo expr`） |
| `<?xml ...?>` | 不是 js 开头的标签原样输出 |

代码块里可以直接写 PHP 风格的 `echo expr;`、`print expr;`、`exit;`、`die;`，
编译器会补成函数调用；也可以直接用 `echo(...)`、`exit(1)`。

PHP 的语言层也照原样写，不需要翻译成 JS：

```jhp
<?js
$rows = ["a" => 1, "b" => 2];          // 关联数组字面量
foreach ($rows as $k => $v):
    echo "$k = {$rows[$k]}\n";        // 双引号插值
endforeach;

$sum = 0;                               // 变量先赋值：JS 里读未定义变量会报错
foreach ([1, 2, 3] as $v) { $sum = ($sum ?: 0) + $v; }
$list = [];
$list[] = "appended";                  // 追加
$title = "第 " . count($list) . " 条";  // 点号拼接
if ($sum > 3): echo "big"; elseif ($sum === 3): echo "three"; else: echo "small"; endif;
js?>
```

`echo (expr), "x";` 这种「括号首参 + 逗号」的写法与 `echo expr, "x";` 等价，
只有 `echo(...)` 后面不再跟逗号时才当作普通函数调用。

`foreach`/`if`/`while`/`for`/`switch` 的 `: ... end*;` 形式可以跨多个 `<?js ... js?>`
分块（整份模板编译成一个函数体，括号天然配平）；`$a[] = $v` 编译成 `push`，
`$a . $b` 编译成 `+`，双引号里的 `$var`/`{$expr}` 编译成连接表达式。

字面量路径的 `include`/`require`（含 `_once`）在**编译期**内联，因此被包含文件与主文件共享作用域；
动态路径走运行时 `__jhp.include`。

## 扩展开发

```c
#include "jhp_ext.h"

static JSValue hello(jhp_args *a)
{
    return jhp_ret_string(a, "hello from an extension");
}

static const jhp_function_entry my_functions[] = {
    { "my_hello", hello, 0 },
    { NULL, NULL, 0 }
};

static jhp_module my_module = {
    JHP_MODULE_ABI, "jhp_my", "1.0.0",
    NULL, NULL, NULL, NULL, my_functions, { 0 }
};

JHP_EXT_ENTRY(my_module)
```

编译成 `ext/jhp_my.dll`，在 `jhp.ini` 里写 `extension = jhp_my` 即可。
参数用 `jhp_arg_string/int/double/bool`，返回用 `jhp_ret_*`；`jhp_module` 还提供
`module_startup` / `request_startup` / `request_shutdown` / `module_shutdown` 四个钩子。

## 配置

`jhp.ini` 的查找顺序：命令行 `-c` 指定的路径 → 环境变量 `JHP_INI` → 当前目录的 `jhp.ini`。
完整清单见 `jhp.ini-production`，常用的：

| 键 | 默认 | 说明 |
| --- | --- | --- |
| `extension_dir` | `ext` | 扩展 DLL 目录 |
| `include_path` | `.` | `include` 查找路径，`;` 分隔 |
| `max_execution_time` | `30` | 秒，0 表示不限制；靠 QuickJS 中断回调实现 |
| `display_errors` / `log_errors` / `error_log` | `On/On/空` | 错误展示与落盘 |
| `template.cache` / `compile.check_mtime` | `On/On` | 编译缓存 |
| `session.save_path` | 空（用临时目录） | 文件型 session |
| `apcu.shm_size` | `2M` | 共享内存段大小 |
| `php_host.dir` / `php_host.ext` | 空 | 可选：用官方 `php8ts.dll` 当扩展宿主，见 `docs/PHP-HOST.md` |

## 与 PHP 的对应关系

见 `docs/COMPAT.md`，那里有逐项对照表（`$_GET`/`$_POST`/`$_FILES`/`$_SERVER`、`ob_*`、
`session_*`、`header()`、`preg_*`、`json_*`、`md5/sha1/hash_hmac`、`date/strtotime` 等）。

`docs/PHP-COVERAGE.md` 是"PHP 手册里模板会用的函数，JHP 有没有对应物"的覆盖矩阵：
按手册 25 个类目对位 **428/428（100%）**。其中 47 个（`abs`/`sin`/`pi`/`is_nan`/`str_replace`/`is_array` 这类）
**JHP 不提供同名别名**，按 JS 的写法直接用内建，映射表在 `tools/js-native-map.txt`；
其余逐个写了落地方式。矩阵不是手抄的，`python3 tools/php_coverage.py` 现算
（`--missing` 列缺口，`--strict` 可当 CI 门槛）。

## 目录结构

```
include/            公开头文件（jhp.h / jhp_ext.h / jhp_export.h）
src/core/           引擎、编译器、请求、标准库的 C 部分
src/js/             prelude：约 1000 行 JS 标准库
src/sapi/cli|cgi|fpm|apache2handler   各前端
ext/                apcu / mbstring / demo
src/compat/         jhp_phphost.c：把官方 php8ts.dll 当 PHP 扩展宿主（可选）
tools/              embed.py（打包 prelude）、fetch_quickjs.py、fetch_deps.py、
                    package_win.ps1、php_coverage.py（PHP 对位审计）、phphost_smoke.py
third_party/apache  仅下载缓存：httpd 头文件与 .lib（不进仓库）
tests/cases/        ctest 用例
.github/workflows/windows.yaml  Windows 自动构建 + 打包 + 发布
```

## 已知限制

- 只实现 UTF-8；`mbstring` 扩展的非 UTF-8 编码转换不在范围内。
- PHP 官方扩展（`php_openssl.dll` 等）通过可选的「PHP 扩展宿主」使用，见 `docs/PHP-HOST.md`；
  不启用时 `php_ext_call()` 会抛异常说明原因，不会静默失败。
- 没有 JIT；QuickJS 解释执行，性能量级接近 PHP 7 的解释器。
- 对象/数组在 C 扩展里以 QuickJS 值传递，扩展 ABI 只有标量与字符串访问器。
- Apache 模块需要 httpd 2.4 的头文件；CI 里通过 Apache Lounge 获取，拿不到时该 DLL 不产出。
- Apache（多线程）与 Windows 版 jhp-fpm 下不切换进程工作目录：相对路径按脚本所在目录解析
  （虚拟 cwd），`getcwd()` 返回脚本目录；只有 CLI / CGI 会真正 `chdir`。
- `ini_set()` 在启动后只影响**当前线程**（FPM/嵌入的每个 worker 各自一份），与 PHP 的“只作用于当前请求”语义一致；启动前调用则是进程级的，宿主可用来指定 `extension_dir`。

## 许可

MIT。
