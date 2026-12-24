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

## 当前结果（0.9.17）

```
字符串           67/67  100.0%
数组            63/63  100.0%
数学            52/52  100.0%
日期时间          14/14  100.0%
文件系统          60/60  100.0%
目录             5/5   100.0%
程序执行           8/8   100.0%
错误处理           7/7   100.0%
输出控制           8/8   100.0%
变量处理          29/29  100.0%
类与对象          12/12  100.0%
函数处理           6/6   100.0%
正则             8/8   100.0%
JSON           4/4   100.0%
哈希            13/13  100.0%
URL            9/9   100.0%
HTTP           7/7   100.0%
Session        7/7   100.0%
多字节字符串         9/9   100.0%
杂项            19/19  100.0%
字符类型检测         8/8   100.0%
过滤器            4/4   100.0%
压缩             4/4   100.0%
网络             5/5   100.0%
TOTAL        428/428 100.0%
JHP exposes 550 global names
（其中 47 个不计入：它们用 JS 内建写法，见 tools/js-native-map.txt）
```

## 扩展函数也计入

`ext/*/*.c` 里每个扩展函数的 `{ "name", handler, argc }` 行都会被 `php_coverage.py` 收进
「JHP 暴露的全局名」，因为扩展加载后函数就是普通全局。0.9.22 的 `ext/mysqli` 带来
30 个 `mysqli_*`，0.9.23 的 `ext/mail` 又加上 `mail` / `mail_last_error`（518 → 550）；它们不在 `tools/php-functions.txt` 的 428 个清单里，所以不
影响总覆盖率，但确实存在于全局命名空间。扩展能提供的东西（`mb_*`、`apcu_*`、`mysqli_*`）
都不靠 prelude 复制一份。

## 行为对拍（conformance）

覆盖率只保证"名字在"，不保证"行为对"。`tests/conformance/` 补上后一半：

| 文件 | 作用 |
| --- | --- |
| `tests/conformance/cases.txt` | 243 条用例，`名字<TAB>表达式`，同一表达式在 PHP 与 JHP 上都合法 |
| `tests/conformance/expected.txt` | PHP 8.1.2 跑出来的期望值，随仓库提交 |
| `tools/gen_conformance.php` | 用真 PHP 重新生成期望值（`php tools/gen_conformance.php`） |
| `tools/gen_conformance_cases.py` | 把语料编译成可运行的 `.jhp` |
| `tools/run_conformance.py` | 跑 jhp、逐条 diff、打印 `php:` / `jhp:` 两列 |

ctest 里的 `conformance` 测试就是最后一行；CI 另有同名步骤，失败时日志里能直接
看到是哪条表达式、PHP 给什么、JHP 给什么。0.9.17 的起点是 269 条里 32 条不一致，
全部修完后 **269/269**；0.9.20 起语料里改为 JS 写法的那批数学函数不再参与对拍，
剩 **243 条**（0.9.21 又把改用 JS 写法的 14 条摘掉）。

## 与 JS 内建重合的名字（不提供别名）

`abs`/`ceil`/`floor`/`sqrt`/`pow`/`exp`/三角与双曲/`log10`/`log2`/`log1p`/`expm1`/
`fmod`/`hypot`/`pi`/`lcg_value`/`is_nan`/`is_finite`/`is_infinite` 共 30 个，语义与
JS 内建完全一致，JHP 不再起别名：模板里写 `Math.abs(x)`、`Number.isFinite(x)` 即可。

0.9.21 再扩到 47 个：凡是「一个内建方法就够」的也不再包一层——
`str_repeat`→`repeat`、`str_contains`/`str_starts_with`/`str_ends_with`→
`includes`/`startsWith`/`endsWith`、`array_push`/`array_pop`/`array_shift`/`array_unshift`→
`push`/`pop`/`shift`/`unshift`、`is_array`/`is_string`/`is_bool`/`is_int`/`is_float`/`is_null`→
`Array.isArray`/`typeof`/`Number.isInteger`/…、`rawurlencode`/`rawurldecode`→
`encodeURIComponent`/`decodeURIComponent`。
（`str_replace` 在 0.9.26 起改为真实实现——数组、`&$count` 与空针语义 `replaceAll` 表达不了，已从映射表移除。）
映射表在 `tools/js-native-map.txt`，`php_coverage.py` 把它们算作「已覆盖」，所以
`--strict` 仍是 428/428。

0.9.15 补掉的 21 个名字（0.9.14 时还是 405/428）：

| 名字 | 落地方式 | 说明 |
| --- | --- | --- |
| `crypt` | C（`jhp_std_hash.c`） | `$1$`/`$5$`/`$6$`，含 `rounds=`，与 PHP 逐字节一致 |
| `sha512` | C | 新增加密原语 |
| `gzcompress` `gzuncompress` `gzencode` `gzdecode` | C（`jhp_std_zlib.c`） | 自带 inflate/deflate，载荷以 base64 文本跨界 |
| `gethostbyname` `gethostbyaddr` `checkdnsrr` | C（`jhp_std_net.c`） | `checkdnsrr` 认 A/AAAA/ANY |
| `fsockopen` `pfsockopen` | C | TCP + 超时；返回的句柄能直接 `fread`/`fwrite`/`fclose` |
| `get_headers` | C + prelude | 走内置 http 客户端，`format=1` 返回顺序数组 |
| `proc_open` `proc_close` | C（`jhp_std_proc.c`） | `popen` 管道，`$pipes[1]` 可读，stderr 可合并 |
| `compact` | 编译器 + prelude | 全字面量参数展开成对象字面量，能取到局部变量 |
| `extract` `get_defined_vars` | prelude | 以全局命名空间为准 |
| `func_get_args` `func_num_args` `func_get_arg` | 编译器展开 | 变成所在函数的 `arguments`，顶层安全返回空 |
| `interface_exists` | prelude | 配合 `jhp_declare_interface()` 登记表 |
| `metaphone` | prelude（JS） | 与 PHP 在 2048 词表上 98.3% 一致 |

## 与 PHP 语义不同的地方（容易踩）

1. **字符串是 UTF-8 文本，不是字节数组。** `strlen("中文")` 是 6（UTF-8 字节数，
   和 PHP 相同），但 `bin2hex()` 走 UTF-8 字节视图，`hex2bin()` 反向拼出来的
   必须是合法 UTF-8，非法字节会被替换成 U+FFFD（QuickJS 的字符串只存合法 UTF-8）。
2. **`mb_convert_encoding()` 是码点级转换。** 目标字符集表示不了的字符变成 `?`，
   结果仍是 UTF-8 文本——JHP 没有"字节串"类型可以交回 Latin-1 原始字节。
3. **模板里的 `class` / `function` 声明不污染全局。** 要按名字查（`class_exists('X')`、
   `is_a($o, 'X')`）得先 `globalThis.X = X;`。

4. **压缩结果是 base64 文本，不是二进制串。** `gzcompress()` 返回 zlib 流的
   base64；`gzuncompress()` 接收 base64。要落盘就存这段文本，
   `gzuncompress(file_get_contents($p))` 原样能读回来（用 PHP 打开同一个文件则
   要先 `base64_decode`）。
5. **出网只有明文 HTTP。** 运行时没有 TLS 后端，`https://` 的
   `file_get_contents()`/`get_headers()` 返回 `false`；需要 TLS 时用
   `fsockopen` 之外的外部进程，或在宿主侧做。
6. **`compact`/`extract`/`get_defined_vars` 的作用域是全局。**
   `compact('a','b')` 这种全字面量写法由编译器就地展开，函数内的局部变量也取得到；
   传变量或对象时按全局命名空间查找。
7. **`metaphone()` 是近似实现。** 常见词与 PHP 逐词一致，`-ough/-ight/-hhea`
   这类 PHP 自己带特例的词会有出入。
8. **`proc_open()` 只提供可读管道。** 不支持向子进程写 stdin，也不支持
   `proc_get_status()` 这类轮询接口；退出码由 `proc_close()` 返回。

## 维护方式

- 补了函数就重跑 `python3 tools/php_coverage.py`，把新矩阵贴回本文档；
- 想收窄范围（比如只关心模板常用的一百个），改 `tools/php-functions.txt` 即可，
  脚本不写死任何名字。
