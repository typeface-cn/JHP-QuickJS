# PHP 扩展宿主（可选）：直接用 PHP 官方编译的扩展

JHP 自己的标准库在 `src/js/jhp_prelude.js` 里，全部是 QuickJS 上现写的 JS。但有一类东西没法自己写：
PHP 官方发行包 `ext\` 下的 `php_openssl.dll`、`php_zip.dll`、`php_intl.dll`…… 它们不是普通动态库，
而是 `get_module()` + 一整套 Zend API 的导入（实测 `php_openssl.dll` 从 `php8ts.dll` 导入 152 个符号），
只能跟编译它的那个 PHP 运行时同进程存在。

0.9.22 起 JHP 不去模仿那套 ABI（`zend_string` / `zval` / `HashTable` 的布局每个大版本都在变，
模仿一遍就是永久维护一个假 PHP），而是**把官方 `php8ts.dll` 当扩展宿主**：

```
jhp 进程
├── QuickJS 运行时            ← 模板照旧
└── php8ts.dll（官方，dlopen/LoadLibrary）
    ├── 私有 SAPI "jhp"        ← 只负责把输出交回 JHP
    ├── MINIT：按 ini 里的 extension= 加载 php_openssl.dll 等
    └── 每次调用：RINIT → zend_eval_string → RSRQ
```

也就是说：PHP 自己启动、自己加载自己的扩展、自己执行函数，JHP 只提供启动参数和一块输出缓冲区。
`--php-host` 指到一个官方 Windows 包解压出来的目录就行，**不需要编译任何东西**。

## 配置

| 方式 | 写法 |
| --- | --- |
| 命令行 | `jhp --php-host=C:\php --php-ext=openssl,zip,mbstring app.jhp` |
| jhp.ini | `jhp.php_host.dir = C:\php`<br>`jhp.php_host.ext = openssl,zip` |
| 脚本里 | `php_host_start('C:\\php', 'openssl')` |

`jhp.php_host.dir` 是含 `php8ts.dll`（POSIX 上 `libphp.so`）的目录；扩展目录固定取它下面的
`ext\`。`jhp.php_host.ext` 写 `openssl`、`php_openssl` 或 `php_openssl.dll` 都认。
没配 `jhp.php_host.dir` 时宿主完全不启动，JHP 的行为和 0.9.21 一模一样。

## 用到的四个函数

```php
<?js
$i = php_host_info();          // {active, version, extensions: [...], error}
$c = php_ext_call_bytes('openssl_encrypt', 'secret', 'aes-128-cbc', $key, 0, $iv);
echo php_ext_call('openssl_decrypt', array('b64' => $c), 'aes-128-cbc', $key, 0, $iv);
echo php_eval('echo PHP_VERSION;');
js?>
```

| 函数 | 说明 |
| --- | --- |
| `php_host_info()` | 宿主状态；未启动时 `error` 会说明原因（没配置 / 找不到 DLL / 扩展加载失败） |
| `php_ext_call(name, ...args)` | 调一个 PHP 函数，参数按 JSON 传，返回值还原成 JS 值 |
| `php_ext_call_bytes(name, ...args)` | 同上，但 PHP 字符串**以 base64 原样返回**，供压缩/加密这类二进制结果使用 |
| `php_eval(code)` | 直接跑一段 PHP 源码，返回它 `echo` 出来的文本；代码编译不过时抛异常，未捕获的异常会以文本返回（`Exception: boom (line 2)`，行号含 1 行包裹偏移） |
| `php_host_start(dir, ext)` | 运行中启用（等价于配置两项 ini 后重启） |

二进制走 `php_ext_call_bytes` + `{b64: ...}` 参数：

```php
$z = php_ext_call_bytes('gzcompress', 'hello');   // base64 的压缩字节
echo php_ext_call('gzdecompress', array('b64' => $z));  // hello
```

**为什么不都自动 base64**：普通文本用得最多，`strtoupper('ok')` 应该直接得到 `'ok'`，
而不是 `'b2s='`。所以默认按文本还原，只有显式选择 `_bytes` 才拿 base64。
`array('b64' => ...)` 这个单键数组是唯一的参数约定，其他数组原样传递。

## 与 JHP 自己的函数的关系

同名时 JHP 的实现在前，PHP 宿主不会覆盖任何全局函数：

```php
echo strlen('中文');                       // 6，JHP 的（也是 PHP 的字节数语义）
echo php_ext_call('strlen', '中文');       // 6，走 PHP
echo phpversion('openssl');                // "OpenSSL 3.x"，宿主在时向 PHP 问
```

`extension_loaded()` / `get_loaded_extensions()` 报的是 **JHP 自己的**扩展（`jhp_apcu` 等），
PHP 那边加载了什么看 `php_host_info()['extensions']`。

## 限制

- 一次调用一个请求（`php_request_startup` → `eval` → `php_request_shutdown`），
  所以 PHP 侧 `static` 变量、会话、`define()` 都**不跨调用保留**；
  需要状态就把它留在 PHP 全局或 ini 里，或者一次 `php_eval` 里做完。
- 传参只走 JSON：资源、对象句柄、闭包传不过去（对象会报错，`php_ext_call` 直接抛异常）。
  `php_ext_call` 的返回值里，PHP 对象只回类名。
- 宿主与 JHP 共享一个进程：PHP 扩展里崩溃等于整个 JHP 崩溃（这与 php-fpm 里扩展崩溃同理）。
- 线程：宿主全局加锁，多线程 SAPI 下调用是串行的；`php8ts.dll` 本身是 ZTS 构建，
  `php_tsrm_startup()` 在第一次启动时调用。
- 输出里 `display_errors=1`：PHP 的警告会进 `php_eval` 的返回文本，JS 侧也能在 `php_eval` 返回值里看到。
- 只支持“能当作扩展宿主”的 PHP：官方 Windows TS 包（`php-8.x-Win32-vsXX-x64.zip`）或
  `--enable-embed=shared` 编译出的 `libphp.so`。NTS 包也能启动，但 ZTS 专用扩展（少见）不行。

## 实现位置

| 文件 | 作用 |
| --- | --- |
| `src/compat/jhp_phphost.c` | 加载运行时、镜像 `sapi_module_struct`、RINIT/RSRQ、eval、JSON→PHP 参数还原 |
| `include/jhp_phphost.h` | `jhp_phphost_start/stop/active/version/error/eval/call/extensions` |
| `src/core/jhp_std_phphost.c` | `__jhp.phphost*` 原生函数 + 启动时按 ini 自动拉起 |
| `src/js/jhp_prelude.js` | `php_host_info` / `php_host_start` / `php_ext_call` / `php_ext_call_bytes` / `php_eval` |
| `tests/cases/phphost.jhp` | 无宿主时的行为（ctest `cli_phphost`，任何机器都跑） |
| `tests/cases/phphost-live.jhp` | 真宿主冒烟（openssl 加解密往返） |
| `tools/phphost_smoke.py` | 给 CI 与本地用：起宿主跑 live 用例，并与 `php.exe` 的输出逐字节对比 |

`sapi_module_struct` 的字段顺序按 `php-src` 的 `main/SAPI.h` 抄（8.3 → 8.6 未变），
启动顺序照 `sapi/embed/php_embed.c`：`php_tsrm_startup()` → `zend_signal_startup()` →
`sapi_startup(&mod)` → **`mod.ini_entries = ...`（必须在 sapi_startup 之后，它会把这一项清零）** →
`php_module_startup()`。`ub_write` 是唯一的实质回调；`send_headers` 必须给（返回“已发送”），
否则 PHP 输出第一步就会调空指针（`sapi_send_headers()` 只检查前者是否为 NULL）。
