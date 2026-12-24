# PHP 手册条目覆盖率（0.10.0）

`tools/php-functions.txt` 是 PHP 手册里**模板真正会用到的** 428 个函数名（分组清单）。
`tools/php_coverage.py --strict` 逐个对账：要么 JHP 的全局里有这个函数，要么
`tools/js-native-map.txt` 里写明“用哪个 JS 写法代替”。两者都没有，就记一条 missing。

```
TOTAL        428/428 100.0%
JHP exposes 540 global names (+54 个用 JS 内建写法，见 tools/js-native-map.txt)
```

## 分组

| 分组 | 覆盖 | 说明 |
|---|---|---|
| 字符串 | 67/67 | `str_replace`/`str_ireplace` 走 JS 写法，其余实现 |
| 数组 | 63/63 | `compact`/`extract` 走对象字面量/解构 |
| 数学 | 52/52 | 一半是 `Math.*` 的映射（`abs`、`ceil`、`sqrt`…），另一半真实现（`number_format`、`intdiv`、`mt_rand`） |
| 文件系统 | 60/60 | 含 `fopen` 家族、`scandir`、`move_uploaded_file` |
| 变量处理 | 29/29 | `is_*`、`serialize`、`var_dump`、`settype` |
| 日期时间 | 14/14 | 自带时区表，只认 `date.timezone` |
| 哈希 | 13/13 | MD5/SHA-1/SHA-256/SHA-512 + `password_hash` |
| 类与对象 | 12/12 | `get_class`、`method_exists`、`class_exists` |
| URL | 9/9 | `parse_url`、`http_build_query` |
| 多字节字符串 | 9/9 | 纯 JS + C 的 UTF-8 处理，不依赖扩展 |
| 程序执行 | 8/8 | `exec`/`shell_exec`/`system`/`proc_open` |
| 输出控制 | 8/8 | `ob_*`、`flush` |
| 正则 | 8/8 | PCRE 风格分隔符 |
| 字符类型检测 | 8/8 | `ctype_*` |
| 错误处理 | 7/7 | `error_log`、`trigger_error`、`set_error_handler` |
| HTTP | 7/7 | `header`、`setcookie`、`http_response_code` |
| Session | 7/7 | 文件存储 |
| 函数处理 | 6/6 | `call_user_func` 家族 → `func_get_*` 走剩余参数 |
| 目录 | 5/5 | `opendir`/`readdir` |
| 网络 | 5/5 | `fsockopen`、`get_headers`、`checkdnsrr` |
| JSON | 4/4 | `json_encode`/`json_decode`/`json_last_error*` |
| 过滤器 | 4/4 | `filter_var`、`filter_input` |
| 压缩 | 4/4 | `gzcompress`/`gzuncompress`/`gzencode`/`gzdecode` |
| 杂项 | 19/19 | `uniqid`、`sleep`、`hrtime`、`memory_get_usage`… |

扩展另计（不在 428 里）：`mysqli_*` 30 个、`mb_*` 12 个、`apcu_*` 11 个、`mail` 2 个、
`jhp_demo_*` 4 个。

## 为什么不追求“函数名一个不少”

0.10.0 的取舍标准是**能力**而不是**名字**：

- JS 里一个内建方法就能做完的，不再包一层别名（`str_replace` → `replaceAll`、
  `is_array` → `Array.isArray`、`abs` → `Math.abs`），共 54 条，列在
  `tools/js-native-map.txt`；
- 依赖 PHP 符号表、JS 里根本做不到的，直接删除并从映射表指路（`compact`、`extract`、
  `get_defined_vars`、`func_get_args` 家族）；
- 语义在 JS 里不成立的，按 JS 语义重新定义并写进 `docs/COMPAT.md` §3
  （`strlen` 数字节、`serialize` 输出 PHP 文本、`date()` 只看 ini 时区）。

## 复核命令

```bash
python3 tools/php_coverage.py            # 打印分组覆盖
python3 tools/php_coverage.py --strict   # 有任何 missing 就以非 0 退出
python3 tools/run_conformance.py --jhp build/bin/jhp   # 239 条与真 PHP 的对拍
```
