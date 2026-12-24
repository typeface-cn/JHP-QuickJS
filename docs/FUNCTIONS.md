# JHP 全局函数索引

本文件由 `tools/php_coverage.py` 同源的清单生成（410 个全局函数）。分类与语义说明见
`docs/MANUAL.md` 第 8 章；左列是 PHP 名字，右列是“JHP 里没有这个函数，用 JS 写”的对照
（54 条），完整规则见 `tools/js-native-map.txt`。


## 1. 全局函数（410）

| | | |
|---|---|---|
| `addcslashes` | `fpassthru` | `pfsockopen` |
| `addslashes` | `fput` | `php_sapi_name` |
| `array` | `fputcsv` | `php_uname` |
| `array_chunk` | `fputs` | `phpinfo` |
| `array_column` | `fread` | `phpversion` |
| `array_combine` | `fseek` | `preg_grep` |
| `array_count_values` | `fsockopen` | `preg_last_error` |
| `array_diff` | `fstat` | `preg_match` |
| `array_diff_assoc` | `ftell` | `preg_match_all` |
| `array_diff_key` | `function_exists` | `preg_quote` |
| `array_fill` | `fwrite` | `preg_replace` |
| `array_fill_keys` | `get_class` | `preg_replace_callback` |
| `array_filter` | `get_class_methods` | `preg_split` |
| `array_flip` | `get_debug_type` | `prev` |
| `array_intersect` | `get_headers` | `print` |
| `array_intersect_assoc` | `get_loaded_extensions` | `print_r` |
| `array_intersect_key` | `get_object_vars` | `printf` |
| `array_is_list` | `get_parent_class` | `proc_close` |
| `array_key_exists` | `getallheaders` | `proc_open` |
| `array_key_first` | `getcwd` | `property_exists` |
| `array_key_last` | `getdate` | `putenv` |
| `array_keys` | `getenv` | `quotemeta` |
| `array_map` | `gethostbyaddr` | `rad2deg` |
| `array_merge` | `gethostbyname` | `rand` |
| `array_merge_recursive` | `gethostname` | `random_bytes` |
| `array_multisort` | `getmypid` | `random_int` |
| `array_pad` | `gettype` | `range` |
| `array_product` | `glob` | `readdir` |
| `array_rand` | `gmdate` | `readfile` |
| `array_reduce` | `gmmktime` | `readlink` |
| `array_replace` | `gzcompress` | `realpath` |
| `array_replace_recursive` | `gzdecode` | `register_shutdown_function` |
| `array_reverse` | `gzdeflate` | `rename` |
| `array_search` | `gzencode` | `reset` |
| `array_slice` | `gzinflate` | `restore_error_handler` |
| `array_splice` | `gzuncompress` | `rewind` |
| `array_sum` | `hash` | `rewinddir` |
| `array_unique` | `hash_algos` | `rmdir` |
| `array_values` | `hash_equals` | `round` |
| `array_walk` | `hash_file` | `rsort` |
| `array_walk_recursive` | `hash_hmac` | `rtrim` |
| `arsort` | `hash_pbkdf2` | `scandir` |
| `asort` | `header` | `serialize` |
| `base64_decode` | `header_remove` | `session_destroy` |
| `base64_encode` | `headers_list` | `session_id` |
| `base_convert` | `headers_sent` | `session_name` |
| `basename` | `hex2bin` | `session_regenerate_id` |
| `bin2hex` | `hex2bin` | `session_start` |
| `bin2hex` | `hexdec` | `session_status` |
| `bindec` | `hrtime` | `session_unset` |
| `boolval` | `html_entity_decode` | `session_write_close` |
| `cal_days_in_month` | `htmlentities` | `set_error_handler` |
| `call_user_func` | `htmlspecialchars` | `set_time_limit` |
| `call_user_func_array` | `http_build_query` | `setcookie` |
| `chdir` | `http_response_code` | `setrawcookie` |
| `checkdate` | `idate` | `settype` |
| `checkdnsrr` | `ignore_user_abort` | `sha1` |
| `chmod` | `implode` | `sha1_file` |
| `chop` | `in_array` | `sha512` |
| `chown` | `include_file` | `shell_exec` |
| `chr` | `include_file_once` | `shuffle` |
| `chunk_split` | `ini_get` | `similar_text` |
| `class_exists` | `ini_set` | `sizeof` |
| `clearstatcache` | `intdiv` | `sleep` |
| `closedir` | `interface_exists` | `sort` |
| `connection_aborted` | `intval` | `soundex` |
| `connection_status` | `is_a` | `spl_autoload_call` |
| `constant` | `is_callable` | `spl_autoload_register` |
| `copy` | `is_countable` | `spl_autoload_unregister` |
| `count` | `is_dir` | `spl_object_hash` |
| `count_chars` | `is_executable` | `sprintf` |
| `crc32` | `is_file` | `stat` |
| `crypt` | `is_function` | `str_getcsv` |
| `ctype_alnum` | `is_iterable` | `str_pad` |
| `ctype_alpha` | `is_numeric` | `str_split` |
| `ctype_digit` | `is_object` | `str_word_count` |
| `ctype_lower` | `is_readable` | `strcasecmp` |
| `ctype_punct` | `is_scalar` | `strcmp` |
| `ctype_space` | `is_subclass_of` | `strcspn` |
| `ctype_upper` | `is_uploaded_file` | `stream_get_contents` |
| `ctype_xdigit` | `is_writable` | `strip_tags` |
| `current` | `isset` | `stripcslashes` |
| `current_dir` | `jhp_declare_interface` | `stripos` |
| `current_file` | `jhp_uname` | `stripslashes` |
| `date` | `jhpinfo` | `stristr` |
| `date_default_timezone_get` | `join` | `strlen` |
| `date_default_timezone_set` | `json_decode` | `strnatcasecmp` |
| `decbin` | `json_encode` | `strnatcmp` |
| `dechex` | `json_last_error` | `strncasecmp` |
| `decoct` | `json_last_error_msg` | `strncmp` |
| `define` | `key` | `strpbrk` |
| `defined` | `krsort` | `strpos` |
| `deg2rad` | `ksort` | `strrchr` |
| `die` | `ksort` | `strrev` |
| `dir` | `lcfirst` | `strripos` |
| `dirname` | `levenshtein` | `strrpos` |
| `disk_free_space` | `link` | `strspn` |
| `doubleval` | `log` | `strstr` |
| `echo` | `lstat` | `strtolower` |
| `empty` | `ltrim` | `strtotime` |
| `end` | `max` | `strtoupper` |
| `error_clear_last` | `md5` | `strtr` |
| `error_get_last` | `md5_file` | `strval` |
| `error_log` | `memory_get_peak_usage` | `substr` |
| `error_reporting` | `memory_get_usage` | `substr_compare` |
| `escapeshellarg` | `metaphone` | `substr_count` |
| `escapeshellcmd` | `method_exists` | `substr_replace` |
| `exec` | `microtime` | `symlink` |
| `exit` | `min` | `sys_get_temp_dir` |
| `explode` | `mkdir` | `sys_getloadavg` |
| `extension_loaded` | `mktime` | `system` |
| `fclose` | `move_uploaded_file` | `tempnam` |
| `fdiv` | `mt_getrandmax` | `time` |
| `feof` | `mt_rand` | `tmpfile` |
| `fflush` | `mt_srand` | `touch` |
| `fgetc` | `next` | `trigger_error` |
| `fgetcsv` | `nl2br` | `trim` |
| `fgets` | `number_format` | `uasort` |
| `file` | `ob_end_clean` | `ucfirst` |
| `file_exists` | `ob_end_flush` | `ucwords` |
| `file_get_contents` | `ob_flush` | `uksort` |
| `file_put_contents` | `ob_get_clean` | `uniqid` |
| `fileatime` | `ob_get_contents` | `unlink` |
| `filectime` | `ob_get_level` | `unserialize` |
| `filemtime` | `ob_start` | `urldecode` |
| `fileperms` | `octdec` | `urlencode` |
| `filesize` | `opendir` | `usleep` |
| `filetype` | `ord` | `usort` |
| `filter_has_var` | `parse_ini_file` | `var_dump` |
| `filter_input` | `parse_str` | `var_export` |
| `filter_list` | `parse_url` | `version_compare` |
| `filter_var` | `passthru` | `vprintf` |
| `floatval` | `password_get_info` | `vsprintf` |
| `flock` | `password_hash` | `wordwrap` |
| `flush` | `password_needs_rehash` | `zlib_decode` |
| `fnmatch` | `password_verify` | `zlib_encode` |
| `fopen` | `pathinfo` |  |

## 2. 用 JS 内建写法（54）

| PHP | JS |
|---|---|
| `abs` | Math.abs |
| `ceil` | Math.ceil |
| `floor` | Math.floor |
| `sqrt` | Math.sqrt |
| `pow` | Math.pow |
| `exp` | Math.exp |
| `log10` | Math.log10 |
| `log2` | Math.log2 |
| `log1p` | Math.log1p |
| `expm1` | Math.expm1 |
| `sin` | Math.sin |
| `cos` | Math.cos |
| `tan` | Math.tan |
| `asin` | Math.asin |
| `acos` | Math.acos |
| `atan` | Math.atan |
| `atan2` | Math.atan2 |
| `sinh` | Math.sinh |
| `cosh` | Math.cosh |
| `tanh` | Math.tanh |
| `asinh` | Math.asinh |
| `acosh` | Math.acosh |
| `atanh` | Math.atanh |
| `fmod` | % 运算符（JS 的 % 就是 fmod 语义） |
| `hypot` | Math.hypot |
| `is_nan` | Number.isNaN |
| `is_finite` | Number.isFinite |
| `is_infinite` | !Number.isFinite(x)（Infinity / -Infinity） |
| `pi` | Math.PI |
| `lcg_value` | Math.random |
| `str_repeat` | s.repeat(n) |
| `str_contains` | s.includes(n) |
| `str_starts_with` | s.startsWith(n) |
| `str_ends_with` | s.endsWith(n) |
| `array_push` | a.push(...)（返回新长度，与 PHP 同） |
| `array_pop` | a.pop()（空数组给 undefined，PHP 给 null） |
| `array_shift` | a.shift()（同上） |
| `array_unshift` | a.unshift(...)（返回新长度） |
| `is_array` | Array.isArray(v) |
| `is_string` | typeof v === 'string' |
| `is_bool` | typeof v === 'boolean' |
| `is_int` | Number.isInteger(v)（is_integer / is_long 同） |
| `is_float` | typeof v === 'number' && !Number.isInteger(v)（is_double 同） |
| `is_null` | v == null（同时覆盖 undefined） |
| `rawurlencode` | encodeURIComponent(s)（保留字符集与 PHP 一致：A-Za-z0-9-_.~） |
| `rawurldecode` | decodeURIComponent(s) |
| `str_replace` | s.replaceAll(a, b)（数组搜索/替换用 map + replaceAll；&$count 用计数循环） |
| `str_ireplace` | s.replace(/a/gi, b)（不区分大小写只靠正则标志） |
| `compact` | { a: $a, b: $b }（对象字面量，键就是变量名） |
| `extract` | 解构（const { a, b } = obj）或 Object.assign(globalThis, obj) |
| `get_defined_vars` | 无对应：JS 没有可枚举的符号表，需要时就显式列出对象 |
| `func_get_args` | 剩余参数（function f(...$rest)） |
| `func_num_args` | $rest.length |
| `func_get_arg` | $rest[i] |

> 这些名字在 JHP 的全局里**不存在**，调用会得到 `undefined`。

