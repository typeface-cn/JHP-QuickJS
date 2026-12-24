# PHP 手册功能对位表

JHP 不是 PHP 的复刻，名字也不必一一相同；但既然模板是从 PHP 迁过来的，
`<?js ... js?>` 里的代码一般会直接调用 PHP 手册里的函数。这份表用来自查：
**PHP 手册里一个普通模板会用到的东西，JHP 里有没有对应的功能。**

## 怎么做这次核对

1. 从 PHP 手册的[函数参考](https://www.php.net/manual/zh/funcref.php)按类目挑出
   428 个左右"模板里真会写"的函数名，落在 `tools/php-functions.txt`（一行一个类目，
   可以自己加删）。
2. `tools/php_coverage.py` 从两处收集 JHP 暴露的全局名：
   - `src/js/jhp_prelude.js`：`var api = { ... }` 的键 + 所有 `function name(` 声明
     （prelude 编译期嵌进运行时，模板看到的就是这些）；
   - `ext/*/*.c`：每个扩展函数表里的 `{ "name", handler, argc }` 行。
3. 两边求差，按类目出覆盖率。

```bash
python3 tools/php_coverage.py            # 矩阵 + 合计
python3 tools/php_coverage.py --missing  # 只列缺口，方便照着补
python3 tools/php_coverage.py --strict   # 有缺口就退出码 1（可接进 CI）
```

## 当前结果（0.9.13）

```
字符串           66/67   98.5%  missing: metaphone
数组            61/63   96.8%  missing: compact extract
数学            52/52  100.0%
日期时间          14/14  100.0%
文件系统          60/60  100.0%
目录             5/5   100.0%
程序执行           6/8    75.0%  missing: proc_open proc_close
错误处理           7/7   100.0%
输出控制           8/8   100.0%
变量处理          26/29   89.7%  missing: compact extract get_defined_vars
类与对象          11/12   91.7%  missing: interface_exists
函数处理           3/6    50.0%  missing: func_get_args func_num_args func_get_arg
正则             8/8   100.0%
JSON           4/4   100.0%
哈希            12/13   92.3%  missing: crypt
URL            9/9   100.0%
HTTP           6/7    85.7%  missing: get_headers
Session        7/7   100.0%
多字节字符串         9/9   100.0%
杂项            19/19  100.0%
字符类型检测         8/8   100.0%
过滤器            4/4   100.0%
压缩             0/4     0.0%  missing: gzcompress gzuncompress gzencode gzdecode
网络             0/5     0.0%  missing: gethostbyname gethostbyaddr checkdnsrr fsockopen pfsockopen
TOTAL        405/428  94.6%
JHP exposes 508 global names
```

## 缺口清单（按类目计 23 项，去重 21 个函数名）

| 缺口 | 类目 | 原因 | 可用替代 |
| --- | --- | --- | --- |
| `compact` `extract` `get_defined_vars` | 数组 / 变量处理 | 需要读写"当前函数的局部作用域"。JS 没有把局部变量列表暴露给函数的手段，QuickJS 也没有反射 API | 自己写 `{a: a, b: b}`；模板参数用 `$GLOBALS` / `globalThis` |
| `func_get_args` `func_num_args` `func_get_arg` | 函数处理 | 同上，JS 里 `arguments` 已废弃且箭头函数没有：直接用 ES6 剩余参数 `function f(...args)` | `...args` |
| `proc_open` `proc_close` | 程序执行 | 需要 pipe + 进程句柄的完整生命周期；JHP 只做一次性捕获输出 | `exec()` / `shell_exec()` / `system()` / `passthru()` |
| `interface_exists` | 类与对象 | JS 没有 interface；模板里的 `class` 声明也不挂到 `globalThis`（见 COMPAT.md） | `class_exists()`、`typeof X === 'function'` |
| `metaphone` | 字符串 | 需要一张几百行的音素规则表，收益极低 | `soundex()` 已有 |
| `crypt` | 哈希 | 只覆盖 DES/MD5-crypt 的历史格式，PHP 自己也不推荐 | `password_hash()` / `password_verify()`（有） |
| `get_headers` | HTTP | 依赖 socket 层 | 运行时自己不发 HTTP 请求，交给 `curl`/外部命令 |
| `gzcompress` `gzuncompress` `gzencode` `gzdecode` | 压缩 | 需要 zlib；JHP 刻意不引入除 QuickJS 外的第三方库 | 用带 zlib 的宿主程序处理，或自己写 ext 挂 zlib |
| `gethostbyname` `gethostbyaddr` `checkdnsrr` `fsockopen` `pfsockopen` | 网络 | 同上，JHP 没有 socket 层（这也是它体积小的原因） | Web 侧用 `$_SERVER` / SAPI 已有信息；出网交给外部进程 |

除此之外 405 项都有对应实现，其中相当一部分连名字都和 PHP 一致；
少量不一致的（例如 `phpinfo()` 在 JHP 里叫 `jhpinfo()`，`header()` 的参数语义
按 SAPI 收敛）在 `docs/COMPAT.md` 里逐条说明。

## 与 PHP 语义不同的三处（容易踩）

1. **字符串是 UTF-8 文本，不是字节数组。** `strlen("中文")` 是 6（UTF-8 字节数，
   和 PHP 相同），但 `bin2hex()` 走 UTF-8 字节视图，`hex2bin()` 反向拼出来的
   必须是合法 UTF-8，非法字节会被替换成 U+FFFD（QuickJS 的字符串只存合法 UTF-8）。
2. **`mb_convert_encoding()` 是码点级转换。** 目标字符集表示不了的字符变成 `?`，
   结果仍是 UTF-8 文本——JHP 没有"字节串"类型可以交回 Latin-1 原始字节。
3. **模板里的 `class` / `function` 声明不污染全局。** 要按名字查（`class_exists('X')`、
   `is_a($o, 'X')`）得先 `globalThis.X = X;`。

## 维护方式

- 补了函数就重跑 `python3 tools/php_coverage.py`，把新矩阵贴回本文档；
- 想收窄范围（比如只关心模板常用的一百个），改 `tools/php-functions.txt` 即可，
  脚本不写死任何名字。
