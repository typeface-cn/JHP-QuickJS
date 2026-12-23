# 第三方组件

## QuickJS（quickjs-ng）

- 上游：https://github.com/quickjs-ng/quickjs
- 许可证：MIT（见上游 `LICENSE`）
- 用法：整套静态编译进 `jhp8ts.dll` / `libjhp.dll`；扩展 DLL 通过导出的 `JS_*` 符号使用它。
- 版本：**不固定**。仓库不保存其源码，`cmake` 配置阶段由 `tools/fetch_quickjs.py`
  下载最新发布（或 `-DJHP_QUICKJS_VERSION=` 指定的 tag / `master`），解到
  `~/.cache/jhp/quickjs/quickjs-<ver>` 后编译。
- 配置输出：`-- QuickJS 0.18.0 sources: …`，二进制发布包内 `LICENSE-QuickJS.txt`
  由 `tools/package_win.ps1` 从构建实际使用的树里拷出，含版本号。
- 离线构建：`-DJHP_QUICKJS_FETCH=OFF -DJHP_QUICKJS_DIR=<tree>`。

## Apache httpd（仅 Windows 构建时）

- 上游：https://www.apachelounge.com/download/ （Apache-2.0）
- 只用于编译 `jhp8apache2_4.dll`（头文件 + 导入库）与 CI 里的真加载冒烟
  （`--apache-full` 解出整棵树跑 `httpd.exe`）。不进仓库，也不进发布包。

## cJSON / 其他

无。JSON、字符串、日期等标准库都在 `src/js/jhp_prelude.js` 里自己实现。
