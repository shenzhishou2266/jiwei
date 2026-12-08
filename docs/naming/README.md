# 名字：积微 / jiwei

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

口径：**用户读得到的用「积微」，工具与构建系统解析的用 `jiwei`**。

- **积微**：发布包主目录 `积微\`、程序 `积微.exe`、压缩包 `积微.zip`；版本信息的
  `ProductName` / `FileDescription` / `CompanyName` / `OriginalFilename`；主窗口标题；
  `QApplication::setApplicationName`。
- **jiwei**：CMake 的 `project()` 与可执行目标名（于是**构建产物仍叫 `jiwei.exe`**）；
  版本信息的 `InternalName`；图标与 Qt 资源 ID `resources/icon/jiwei.{ico,png}`；
  仓库根目录；临时/日志文件名；Rust crate 名、静态库名、导出符号 `jiwei_*`、C++ 命名空间。

产品名不带工具链或实现方式后缀；用户看到的名字就是「积微」。

**刻意没改的几处**（改了要付代价，而且那不是名字问题）：

| 没改 | 为什么 |
| --- | --- |
| `%APPDATA%\积微\`（settings/goals/sessions） | **已有数据就在这个目录里**，改目录名是一次迁移。数据格式以本应用为准（[ADR-0028](../adr/0028-数据格式以当前应用为准.md)）；历史遗留的 `sounds/` 目录不删也不用（ADR-0021） |
| Rust crate `jiwei-core` / `jiwei-ffi-c`、静态库 `jiwei_ffi_c`、导出符号 `jiwei_*` | 这一族本来就是 `jiwei` 前缀，与产品名无关；改它要动 FFI 头、Rust 导出与本地验证脚本 |
| C++ 命名空间 `jiwei` | 同上 |

三处**容易漏的**：

- `app/app.rc` 的 `FileDescription` 有中文，而 rc.exe **没有** `/utf-8`——它按系统 ANSI 代码页
  解读 UTF-8 文件，中文会变乱码。所以文件头写了 `#pragma code_page(65001)`；核对用
  `(Get-Item build/win-release/app/Release/jiwei.exe).VersionInfo.FileDescription`。
- 本地验证脚本有的写死 exe 名或仓库绝对路径（`build/tools/` 与 `scripts/e2e/`）。搬仓库后
  这些脚本要按新路径核对；`build/` 不入库，但它是验证流程的一部分，路径漏改会让文档里的命令失效。
- **搬完仓库目录必须 `cargo clean`**：`rust/target` 跟着一起搬时，cargo 的指纹与测试里编译进去的
  `env!("CARGO_MANIFEST_DIR")` 都还指着旧路径，于是**它会复用旧目录编出来的二进制**——表现是
  "测试跑过了"，其实跑的是旧路径那个 exe。搬完后如果测试报"找不到仓库根"，先 `cargo clean`
  再重编。同理 CMake 的 `build/<preset>` 因 `CMakeCache.txt` 里存着旧的绝对路径，必须删掉重新 configure。
