# JHP

**JHP 是一个用 QuickJS 驱动 PHP 语法的模板运行时。** 模板里写 `<?js … js?>`，脚本部分既可以用
PHP 的变量、数组、`foreach`、`echo`、`include`，也可以直接写现代 JavaScript；它由 C 写的宿主
负责 HTTP、会话、上传、扩展与嵌入，不链接、不加载、也不需要任何 PHP 二进制。

```
<?js
$title = "订单";
$rows = db_rows();          // 模板里定义的函数也是 JS 函数
?>
<h1><?= htmlspecialchars($title) ?></h1>
<ul>
<?js foreach ($rows as $r): ?>
  <li><?= $r["id"] ?> — <?= $r["name"] ?></li>
<?js endforeach; ?>
</ul>
```

| | |
|---|---|
| 版本 | 0.9.26 |
| 引擎 | QuickJS（构建时从官方源获取，不 vendored） |
| 运行时 | C11，无第三方依赖（zlib/deflate、MD5/SHA、HTTP 客户端、SMTP 客户端都是自带的） |
| 测试 | 38 个 `ctest`（含 243 条与真 PHP 对拍的 conformance 用例），Release 与 ASan 均全绿 |
| 平台 | Windows x64（MSVC，主目标）、Linux、macOS |

## 它是什么，不是什么

- **是**：一个 PHP 语法层面的**模板引擎 + 运行时**——请求生命周期、超全局、`ini`、SAPI、
  扩展 ABI、嵌入 ABI 都有；把已有的 PHP 模板搬过来，多数能直接跑。
- **不是**：PHP 的实现。没有 `php.exe`，没有 opcode，没有 opcache；`<?js` 块里的语句最终
  编译成 JavaScript 交给 QuickJS，语义差异集中记录在 [`docs/COMPAT.md`](docs/COMPAT.md)。
- **不是**：通用 Web 框架。路由、ORM、模板继承这些交给宿主或你自己写；JHP 只负责
  “把这个 `.jhp` 文件当成一次请求跑完，把响应交回来”。

## 30 秒上手

```bash
python3 tools/fetch_deps.py          # 取 QuickJS 源码到 third_party/quickjs
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
ctest --test-dir build               # 38/38

./build/bin/jhp examples/hello.jhp
./build/bin/jhp -r 'echo strtoupper("hello") . " " . date("Y-m-d");'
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

## 五种跑法

| SAPI | 产物 | 用途 | 关键点 |
|---|---|---|---|
| CLI | `jhp.exe`、`jhp-win.exe`、`jhpdbg.exe` | 脚本、定时任务、`-r` 试语句、`-l` 查语法 | `jhp-win` 是 GUI 子系统（无控制台，错误弹窗）；`jhpdbg` 是诊断 shell（`:info`、`:modules`） |
| CGI | `jhp-cgi.exe` | Apache/nginx 的 CGI、以及 `jhp-cgi -f x.jhp` 单发 | 从环境读 `SCRIPT_FILENAME`；body 上限 `post_max_size`，超限回 `413` |
| FastCGI | `jhp-fpm.exe` | nginx / Apache `mod_proxy_fcgi` | `-l 127.0.0.1:9000` 或 `-l unix:/run/jhp.sock`，`-w N` 起 worker；支持 keep-alive，POSIX 用 `fork()`，Windows 用线程 |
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

## 配置

`jhp.ini` 的查找顺序（前者优先）：

1. `jhp -c <path>` / `jhp-cgi --ini <path>` / `jhp-fpm -c <path>` 指定的路径（可给目录）；
2. 环境变量 `JHP_INI`；
3. **可执行文件所在目录**的 `jhp.ini`；
4. 当前工作目录的 `jhp.ini`。

命令行 `-d key=value`（CLI 有，CGI/FPM 没有）在启动后写入线程局部覆盖层，`ini_set()` 同理。
键名可省略 `jhp.` 前缀，写 `memory_limit` 与 `jhp.memory_limit` 等价。

仓库里有两份示例：`jhp.ini-production`（对外服务）、`jhp.ini-development`（本地调试）。
最常改的几项：

| 键 | 默认 | 说明 |
|---|---|---|
| `extension_dir` | `ext` | 扩展 DLL/so 的位置，相对于 cwd，再退到 ini 目录 |
| `include_path` | `.` | `;` 分隔（POSIX 也可 `:`），`include` 的第二级搜索路径 |
| `display_errors` / `log_errors` / `error_log` | `1` / `0` / — | 错误页与日志；`html_errors` 决定是否转义并包 `<br />` |
| `max_execution_time` | `30` | 秒；`0` 表示不限 |
| `memory_limit` | `128M` | **只管 JS 堆**（QuickJS runtime 的 malloc 上限） |
| `post_max_size` | `64M` | 请求体上限（含 multipart 上传），超过回 413 |
| `http.max_response_size` | `32M` | `file_get_contents('http://…')` / `httpFetch()` 的响应体上限 |
| `zlib.max_output_size` | `64M` | `gzuncompress()` 等的解压输出上限（防压缩炸弹） |
| `template.cache` / `compile.check_mtime` | `On` / `On` | 模板编译缓存；关掉后错误行号仍按模板源文件报（行映射存在请求上） |
| `session.save_path` / `session.name` / `session.gc_maxlifetime` | `sessions` / `JHPSESSID` / `1440` | 文件会话，0600 权限，写入走临时文件 + rename |
| `date.timezone` | `UTC` | `date()`/`strtotime()` 只认它，不读宿主 TZ |

完整键表见 [`docs/MANUAL.md`](docs/MANUAL.md#配置)。

## 目录

```
src/core/        编译器、请求、引擎、ini、表和 8 个 std_* 模块（14 个 C 文件）
src/sapi/        cli / cgi / fpm / apache2handler / embed
src/js/          jhp_prelude.js —— 400 多个 PHP 风格函数的 JS 实现（3903 行）
ext/             apcu / mail / mbstring / mysqli / demo（各自独立 DLL，走 jhp_module ABI）
include/         jhp.h（公共 API）、libjhp.h（嵌入 ABI）、jhp_ext.h（写扩展用）
docs/            MANUAL.md（手册）、COMPAT.md（与 PHP 的差异）、CHANGELOG.md、PHP-COVERAGE.md
tests/           cases/、ini/、conformance/（243 条 PHP 对拍）、embed/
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
arginfo），`JHP_MODULE_ABI` 必须与宿主运行时一致（当前 `20261223u`），不匹配会在加载时被拒绝。完整流程（含
`request_startup` 里拿 ini、返回值构造、调试）见 [`docs/MANUAL.md`](docs/MANUAL.md#扩展开发)。

## 嵌进宿主

```c
jhp_engine *e = jhp_engine_new("{\"root\":\"/srv/site\",\"ini\":\"/etc/jhp.ini\"}", err, sizeof err);
jhp_result r;
if (jhp_engine_exec(e, request_json, &r) == 0)
    write_response(r.status, r.headers, r.body);   /* body 是 JSON envelope，内含 base64 */
jhp_result_free(&r);
jhp_engine_free(e);
```

一个 worker 线程创建一个引擎、用完就销毁；JHP 的每个引擎自带 QuickJS runtime，帧内不共享
状态（只有编译缓存和 APCu 段是加锁共享的）。请求/响应的 JSON 契约见 `include/libjhp.h`，
Linux 冒烟在 `tests/embed/`。

## 测试

```bash
ctest --test-dir build                # 38 个用例
ctest --test-dir build -R cgi_        # 只看 CGI
python3 tools/run_conformance.py --jhp build/bin/jhp \
        --expected tests/conformance/expected.txt --cases tests/conformance/cases.txt
python3 tools/fcgi_smoke.py build/bin/jhp-fpm       # 真 FastCGI 客户端
python3 tools/mysqli_smoke.py                        # 需要 JHP_MYSQL_TEST=1 与一个 MySQL
```

CI 在 Windows x64 上跑同一套：编译 → 38 个 ctest → FPM 冒烟 → Apache 模块冒烟 →
打包 `dist\jhp-<ver>-win64.zip` → 上传 artifact。

## 兼容性

`docs/COMPAT.md` 是权威清单，先说三条最容易踩的：

1. **字符串是 UTF-8 文本**，不是字节数组。`strlen("中文")` 是 6（字节数），但不存在
   “非法字节串”这种值，`hex2bin()` 的结果必须能按 UTF-8 解码。
2. **没有引用的 `&`**。数组/对象天然共享；`exec()` 的出参要传对象，`preg_match()` 的出参
   传对象或数组。
3. **`include` 的返回值是解析后的路径**（失败为 `0`），不是 PHP 的 `1`/`false`；`require`
   找不到文件会在编译期或运行期抛错。

## 许可

JHP 自身见 `LICENSE`。QuickJS 在构建时从官方源取，**源码包不含它的代码**；Windows
发布包（`tools/package_win.ps1` 生成）里附 `LICENSE-QuickJS.txt`。其余第三方组件见
`docs/THIRD-PARTY.md`。
