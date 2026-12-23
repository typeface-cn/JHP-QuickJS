# 变更记录

## 0.9.4

缺陷修复
- 编译器在 `echo include`（`include`/`require` 后没有路径）时死循环：`rewrite_*` 返回 -1
  被当成“已改写”，扫描器原地打转。现在按 -1/0/1 三态处理，报 `empty include path`。
- `<?js ... js?>` / `<?= ... ?>` 闭合标签后紧跟的一个换行按 PHP 规则丢弃，响应不再多一个 `\n`。
- `header()` 拒绝含 CR/LF 的名称与值（响应头注入），名称里也不允许 `:`。
- `jhp_startup()` 改为原子一次性初始化（CAS + 发布），多线程同时建引擎不再竞争；
  `jhp_is_started()` 用 acquire 读，配合 release 发布。
- 启动后的 `ini_set()` 写入线程局部覆盖层：全局 ini 只读，多 worker 并发安全；
  `ini_get()` 先覆盖层后全局。启动前调用仍是进程级（供宿主设置 `extension_dir`）。
- 移除 `JHP_DUMP_SOURCE` 调试钩子（会把编译结果打到 stderr）。
- Windows：`<exe 目录>/jhp.ini` 查找改用 4096 字符缓冲并检查截断；`_chdir` 失败记日志。

嵌入/测试
- 新增 `embed_threads` ctest：4 线程 × 5 请求并发跑同一个引擎池，验证启动竞争、
  TLS 运行时隔离与 envelope；TSan 下无告警。
- 新增 `cli_empty_include` ctest 锁住死循环修复。
- 共 18 个 ctest；`-fsanitize=address,undefined` 下全绿，`-fsanitize=thread` 下嵌入用例全绿
  （`jhp_apcu` 的跨进程自旋锁在 TSan 里是已知误报，已用 4 线程 × 20000 次自增核对无丢失）。

## 0.9.3

嵌入（新）
- 新增 `libjhp.dll` / `libjhp.so`：把运行时包成 C ABI，供 FrankenJHP 等宿主 `dlopen` 后在进程内
  执行模板，无子进程、无 FastCGI。头文件 `include/libjhp.h`，导出
  `jhp_engine_new/exec/free/ready/version` 与 `jhp_result_free`。
- 契约与旧 V8 版一致：`request_json` 用 CGI 字段名 + base64 请求体，
  `result.body` 是 `{"status","headers","body"(base64)}` envelope。
- `options_json` 支持 `root`/`ini`/`appRoot`/`values`；`appRoot` 会自动把 `<appRoot>/ext`
  设为扩展目录，`values` 是 ini 覆盖（在启动后、首个 runtime 创建前生效）。
- 每线程一个引擎，`jhp_engine_free` 回收该线程的 QuickJS runtime；embed SAPI 走虚拟 cwd，
  多个 worker 不抢进程 cwd。
- 运行时额外导出 `jhp_buf_*`、`jhp_path_*`、`jhp_xstrdup`、`jhp_engine_runtime`
  等内部 ABI 供嵌入库链接（标记为内部，不保证跨版本稳定）。
- `ini_set()` 在 `jhp_startup()` 之前调用时先暂存、启动解析完 ini 后重放，
  宿主因此能在加载扩展前指定 `extension_dir`。
- 新增 `embed_hello` ctest：用 `tests/embed/embed_host.c` 链接 `libjhp`，验证 envelope、
  POST/表单/自定义头、`values` 覆盖和错误路径（共 16 个用例）。

打包/CI
- Windows 包新增 `libjhp.dll`、`lib\*.lib`、`include\*.h`。
- `windows.yaml` 增加嵌入产物检查；`libjhp.dll` 与 `jhp8ts.dll` 同目录，供
  `LOAD_WITH_ALTERED_SEARCH_PATH` 找到依赖。

## 0.9.2

编译/缓存
- 编译缓存记录每个被内联 include 的 mtime，任一依赖变化即失效（此前只比对根模板）。
- `if (c) echo ...;`、`else echo ...;`、`while (c) echo ...;` 等单语句写法与带花括号等价。
- 错误信息里没有行号映射时回退到原始行号（此前会打印 `:0`）。

标准库
- `hash()`/`hash_hmac()` 按算法分派 md5/sha1/sha256，未支持的算法返回 `false` 而不是悄悄用 sha256。
- 新增 `serialize`/`unserialize`、`addslashes`/`stripslashes`、`strtr`、`chunk_split`、`strpbrk`、
  `array_diff`/`array_intersect`/`array_merge_recursive`/`uasort`/`uksort`。
- 新增 `is_uploaded_file`/`move_uploaded_file`；上传临时文件在请求结束时自动清理。
- `mb_strtolower`/`mb_strtoupper` 支持 Latin-1 补充区（`é` ⇄ `É`）。

运行时/SAPI
- `jhp -c <目录>` 与 PHP 一样按目录查找 `jhp.ini`；未指定时依次看 `JHP_INI`、
  **可执行文件同目录**（zip 包里的 `jhp.ini`）、当前目录；`extension=` 只认 `[jhp]`/`[PHP]` 段。
- `jhp -i` 的 Thread Safety 改用 `jhp_is_thread_safe()`（此前链接到的是未定义该宏的前端）。
- `jhp-win.exe` 出错时弹出消息框，与 `php-win.exe` 一致；`LoadLibrary` 失败带错误码。
- 上下文创建失败时清理 TLS 指针，避免悬垂。

扩展
- `jhp_apcu`：删除/过期改为墓碑标记，线性探测不再因中间空槽漏掉后续键；共享段版本升到 3。

测试
- 新增 `cli_echo_if`、`cli_compat`、`cli_ini_dir` 三个 ctest；全部 15 个用例通过。
- 测试统一在 `build/bin` 下运行并生成 `jhp.ini`，真正加载 `ext` 下的扩展。

## 0.9.1

- Windows 共享运行时导出 QuickJS 符号，`ext\jhp_*.dll` 可链接。
- `php.exe + php7.dll` 式拆分：`jhp*.exe` + `jhp8ts.dll`，`jhp8apache2_4.dll`，`ext\jhp_apcu.dll` 等。
- `jhp-fpm` 支持 Windows 线程模型与 Unix fork 模型；Apache 模块补 `JHPIniPath`。
- 魔术常量、include 常量折叠、会话、cookie options、上传解析、`set_time_limit`。
