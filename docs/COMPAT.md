# JHP 与 PHP：功能对照

一句话：**JHP 不是 PHP 的方言，是一套“PHP 功能 + JavaScript 语法”的模板运行时。**
所以本文档不再罗列“语法差异补丁”，而是按三个问题回答：

1. 哪些 PHP 能力 JHP 有？（§1）
2. 哪些 PHP 写法 JHP 没有、该换成什么？（§2）
3. 有同名函数但语义不一样的地方（§3）

---

## 1. 能力对照

| 领域 | JHP | 说明 |
|---|---|---|
| 模板标签 | `<?js … js?>`、`<?= … ?>`、`<?js= … ?>` | 裸 `<? ?>` 不认，原样输出 |
| 语言 | JavaScript（QuickJS） | 块内代码零改写 |
| 标准函数库 | 410 个全局函数 + 54 条 JS 内建对照 | 覆盖 PHP 手册条目 428/428，见 `docs/FUNCTIONS.md` |
| 超全局 | `$_SERVER` `$_GET` `$_POST` `$_FILES` `$_COOKIE` `$_SESSION` `$_ENV` `$_REQUEST` | 都是普通对象 |
| 会话 | 文件存储，`session_start()` 家族 | 文件以 0600 创建，随机临时名 + rename |
| 共享缓存 | APCu（标量、跨进程） | 段大小 `apcu.shm_size` |
| 上传 | multipart 解析、`$_FILES`、`move_uploaded_file()` | 请求体上限 `post_max_size` |
| 输出缓冲 | `ob_*`、`flush()` | 栈式 |
| 压缩 | `gzcompress`/`gzuncompress`/`gzencode`/`gzdecode`/`gzinflate`/`gzdeflate` | deflate 自带，输出上限 `zlib.max_output_size` |
| 正则 | `preg_match`/`preg_match_all`/`preg_replace`/`preg_split`/`preg_grep`/`preg_quote` | PCRE 风格分隔符 |
| 哈希 | `md5`/`sha1`/`sha256`/`sha512`/`hash`/`hash_hmac`/`password_hash`/`password_verify`/`crc32` | 自带实现；口令用 PBKDF2-HMAC-SHA256 |
| 数据库 | `mysqli_*`（30 个函数，无预处理语句） | 独立扩展 |
| 邮件 | `mail()`（mail/smtp/file 三种传输，无 TLS） | 独立扩展 |
| 多字节 | `mb_*`（12 个函数，UTF-8/ASCII/latin1/cp1252） | 纯 JS + C 的 UTF-8 处理 |
| 日期时间 | `date`/`strtotime`/`mktime`/`getdate`/`DateTime` 风格函数 | 自带时区表，只看 `date.timezone` |
| 进程 | `exec`/`shell_exec`/`system`/`proc_open`/`proc_close` | 与宿主权限一致 |
| 网络 | `fsockopen`/`get_headers`/`gethostbyname`/`checkdnsrr`/`file_get_contents('http://…')`/`__jhp.httpFetch` | 响应体上限 `http.max_response_size`；请求头逐个校验 |
| SAPI | CLI / CGI / FastCGI / Apache 模块 / 嵌入 | 见手册 §3 |
| 扩展 | `jhp_module` ABI（DLL/so，可选加载） | ABI 不匹配拒绝加载 |
| 嵌入 | `libjhp`（`jhp_engine_new/exec/free`） | 进程内、不走 FastCGI |

---

## 2. PHP 写法 → JHP 写法

这一节是“语法层”：左列在 JHP 里是**语法错误**，不是“不支持”。

### 2.1 成员访问

| PHP | JHP |
|---|---|
| `$o->p` | `$o.p` |
| `$o->m($x)` | `$o.m($x)` |
| `$o?->p` | `$o?.p` |
| `$this->p` | `this.p` |
| `Cls::method()` | `Cls.method()`（静态方法就是类的属性） |

`$this` 不是关键字；`var $this_ = 1` 是合法标识符。

### 2.2 数组与遍历

| PHP | JHP |
|---|---|
| `array(1, 2)` | `[1, 2]` |
| `['k' => 1]` | `{ k: 1 }` |
| `$a[] = $v` | `$a.push($v)` |
| `foreach ($a as $v)` | `for (const $v of $a)` |
| `foreach ($a as $k => $v)` | `for (const [$k, $v] of Object.entries($a))` |
| `count($a)` | `count($a)`（对数组是长度，对对象是自有可枚举属性数） |
| `array_push($a, 1)` | `$a.push(1)` |
| `array_keys($a)` | `Object.keys($a)` |
| `in_array($v, $a, true)` | `in_array($v, $a, true)`（保留：严格比较） |

PHP 的数组既是列表又是映射；JS 必须二选一。需要“有序键值”时用 `Map`。

### 2.3 控制流

| PHP | JHP |
|---|---|
| `if (...): … endif;` | `if (...) { … }` |
| `foreach (...): … endforeach;` | `for (…) { … }` |
| `for (...): … endfor;` | `for (...) { … }` |
| `while (...): … endwhile;` | `while (...) { … }` |
| `switch (...): … endswitch;` | `switch (...) { … }` |
| `echo $x;` | `echo($x);` |
| `print $x;` | `print($x)` |
| `exit;` | `exit()`（**注意**：`exit;` 在 JS 里是合法表达式语句，什么都不做） |

### 2.4 字符串

| PHP | JHP |
|---|---|
| `"$x"` | `` `hi ${$x}` `` 或 `"hi " + $x` |
| `"{$a['k']}"` | `` `${$a.k}` `` |
| `'it\'s'` | `'it\'s'`（相同） |
| `<<<EOT … EOT` | 模板字符串（反引号，可跨行） |
| `"a\x41b"` | `"a\x41b"`（JS 的 `\xNN` 是**码位**，不是字节；UTF-8 字节序列请直接写字符） |
| `str_replace(...)` | `s.replaceAll(a, b)` 或 `s.replace(/…/g, …)` |
| `str_ireplace(...)` | `s.replace(/a/gi, …)` |
| `str_repeat` / `str_contains` / `str_starts_with` / `str_ends_with` | `repeat` / `includes` / `startsWith` / `endsWith` |

### 2.5 组合

| PHP | JHP |
|---|---|
| `include 'a.jhp';` | `include_file('a.jhp')` |
| `include_once 'a.jhp';` | `include_file_once('a.jhp')` |
| `require 'a.jhp';` | `include_file('a.jhp')`，再判 `=== false` |
| `require_once 'a.jhp';` | `include_file_once('a.jhp')`，再判 `=== false` |
| 相对路径按“包含者所在目录” | 相同（运行时文件栈） |
| `include` 返回 `1`/`false` | 返回**解析后的路径**/`false` |

### 2.6 魔术常量与符号表

| PHP | JHP |
|---|---|
| `__FILE__` | `current_file()` |
| `__DIR__` | `current_dir()` |
| `__LINE__` | 无（错误页与异常栈里有模板行号） |
| `__FUNCTION__` / `__CLASS__` / `__METHOD__` / `__NAMESPACE__` | 无（JS 没有这些元信息） |
| `compact('a','b')` | `{ a: $a, b: $b }` |
| `extract($arr)` | `const { a, b } = $arr` |
| `get_defined_vars()` | 无（JS 没有可枚举的符号表） |
| `func_get_args()` / `func_num_args()` / `func_get_arg($i)` | 剩余参数 `function f(...$rest)`、`$rest.length`、`$rest[$i]` |

---

## 3. 同名但语义不同

这些函数**名字还在**，行为按 PHP 对齐，但底层是 JS，边界情况要注意。

### 3.1 字符串是 UTF-8 文本，不是字节数组

- `strlen("中文")` = 6（字节数），`mb_strlen("中文")` = 2；
- 不存在“非法字节串”这种值：`hex2bin()` 的结果必须能按 UTF-8 解码，否则返回 `false`；
- `ord()` / `chr()` 按**码位**工作；要处理原始字节请用 `base64_decode($s, true)` 之类；
- `mb_convert_encoding($s, 'ISO-8859-1', 'UTF-8')` 把不可表示的字符换成 `?`。

### 3.2 数字

- 只有一种数字类型（double），整数值上限 `PHP_INT_MAX` = 2^53-1；超出请用 `BigInt`；
- `is_int()` 判断“是不是整数值”（`3.0` 为真），`is_float()` 判断“有小数部分”；
- `intdiv()`、`%`、位运算都先转成 32 位整数（与 JS 的位运算一致），大整数请用 `BigInt`。

### 3.3 引用与出参

没有 `&`。出参改成传对象或数组，函数把结果写进去：

```js
var $m = {};
preg_match("/(\d+)/", "a12", $m);      // $m.value 是匹配数组，$m[0] 也行
var $c = {};
str_replace("a", "b", "banana", $c);   // 已删除，仅作历史示例
```

`sort()`/`usort()` 直接改数组本身（JS 数组是引用类型），返回值是布尔。

### 3.4 序列化

`serialize()` 输出**真 PHP 文本格式**（`a:1:{s:1:"a";i:1;}`），不是 JSON。
`unserialize()` 认 `a:`/`s:`/`i:`/`d:`/`b:`/`N;`/`O:`，对象还原成普通对象。
需要跨语言交换时用 `json_encode()`。

### 3.5 JSON

`json_encode()` 默认转义 `/` 与非 ASCII（`\/`、`\u4e2d`），与 PHP 一致；
可读输出用 `JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_PRETTY_PRINT`。

### 3.6 排序

`sort()`/`rsort()`/`asort()`/`ksort()` 的第二个参数接受 `"SORT_STRING"`、`"SORT_NUMERIC"`、
`"SORT_REGULAR"`（也接受数字常量），比较规则是 JS 的 `<`/`>`，与 PHP 的 `SORT_REGULAR`
在混合类型上略有差别（JS 不做 PHP 7 那种“数字字符串”特判）。

### 3.7 时间

`date()`/`strtotime()`/`mktime()` 只看 `date.timezone`（默认 UTC），**不读**宿主 `TZ`；
`date()` 不支持 `B`（Swatch 节拍）；`strtotime()` 支持 `now`、`+1 day`、`next monday`、
`2026-03-05`、`2026-03-05 10:00:00`、`@1700000000` 这些常见形式。

### 3.8 会话

`session_start()` 之后 `$_SESSION` 才是持久的；`session_save_path()` 不提供，改 ini。
`session.save_path` 为空时直接用系统临时目录（`/tmp`、`%TEMP%`），文件名 `jhp-sess-<id>`。
文件以 0600 创建（先写 `<file>.<12 位随机 hex>.tmp` 再 rename），不经过 0644 的中间态。
`session_regenerate_id(true)` 会删旧文件。

### 3.9 APCu

只存标量；数组/对象 `apcu_store()` 返回 `false`（不静默转换）。值为 ≤1008 字节、键 ≤63 字节。

### 3.10 随机数与口令

- `random_int($min, $max)` 与 PHP 一样是闭区间、参数非法抛 `Error`，但宽度上限是 2^53
  （超出抛 `Error`，不静默取一个偏移过的值）；熵源只有操作系统 CSPRNG，失败即抛 `InternalError`；
- `random_bytes($n)` **返回 `Uint8Array`，不是二进制字符串**。PHP 的字符串是字节数组，
  JHP 的字符串是 UTF-8 文本，把任意字节塞进去会被重新编码（`strlen()` 也就不是 n 了）。
  要十六进制用 `bin2hex(random_bytes(16))`，要 base64 用
  `btoa(String.fromCharCode(...random_bytes(n)))`；`strlen()`/`bin2hex()` 直接吃 typed array；
- `password_hash($pw, $algo, ['cost' => n])` 生成 `$jhp2$<cost>$<盐>$<派生键>`（PBKDF2-HMAC-SHA256，
  cost 是 2 的指数，默认 17，范围 4..22）。`$algo` 只认 `PASSWORD_DEFAULT`/`PASSWORD_JHP`/`'jhp-pbkdf2-sha256'`，
  `PASSWORD_BCRYPT`、`argon2id` 之类**返回 `false`**——这里没有 bcrypt/Argon2 实现，不会假装有；
- `password_verify()` 用哈希串里记录的 cost 重算，所以换默认 cost 不会让旧口令失效；
  `password_needs_rehash()` 用于判断是否该按新 cost 重算；
- `password_get_info()` 的 `algo` 恒为 `1`，`algoName` 为 `'jhp-pbkdf2-sha256'`，`options.cost` 是实际的 cost。

### 3.11 文件与进程

- 文件函数按 UTF-8 路径工作，Windows 上走宽字符 API；
- `flock()` 恒 `false`；
- `exec()` 返回最后一行输出，`$output` 传数组（会把每行推进去），`$code` 传对象
  （`$code.value` 是退出码）；
- `proc_open()` 的 `$descriptors` 用 `{0:["pipe","r"], 1:["pipe","w"]}` 形状。

---

## 4. 明确不提供的 PHP 概念

- 命名空间（`namespace`/`use`）——JS 有模块，但 JHP 的模板是脚本，用对象组织即可；
- trait、interface 的语法——`jhp_declare_interface()`/`interface_exists()` 只做注册查询；
- 引用赋值、`global` 关键字——用 `globalThis`；
- `declare(strict_types=1)`——JS 本来就没有隐式转换的类型声明；
- opcache / JIT 开关——编译缓存是进程内的 LRU；
- `php.ini` 的全部键——只实现 27 个（手册 §5）。

---

## 5. 出错时的对照

| 现象 | 原因 | 处理 |
|---|---|---|
| `SyntaxError: expecting ';'` | 大概率是 `echo "x";` 或 `$a->b` | 改成 `echo("x")`、`$a.b` |
| `ReferenceError: x is not defined` | 用了不存在的 PHP 函数（如 `str_replace`） | 查 `tools/js-native-map.txt` |
| 页面只输出 `1` | `<?js 1 ?>` 这种表达式不会输出 | 用 `<?= 1 ?>` 或 `echo(1)` |
| 行号对不上 | 之前版本的缓存 | 清 `template.cache` 或重启；0.10.0 起映射挂在请求上 |
| `include_file()` 给 `false` | 路径不对 | 用 `current_dir()` 拼绝对路径排查 |
