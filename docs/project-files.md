# 项目文件说明

这份文件说明已提交、与项目构建和使用相关的目录与文档。

入口见 [README](../README.md)；词汇见 [GLOSSARY.md](../GLOSSARY.md)。

## 根目录

| 路径 | 作用 |
| --- | --- |
| `CMakeLists.txt` | 根工程：版本号、Qt 路径解析、Rust 构建编排 |
| `CMakePresets.json` | `win-debug` / `win-release` 构建、测试预设 |
| `README.md` | 面向用户的介绍、功能、下载安装与使用说明 |
| `CONTEXT.md` | 项目入口：这是什么项目、从哪读起 |
| `GLOSSARY.md` | 唯一的业务词汇源 |
| `screenshot/` | README 展示用的应用截图 |
| `.gitignore` | 构建产物、运行时数据与本地工具目录的排除规则 |
| `.gitattributes` | 换行归一化与二进制文件声明 |

## 源码与脚本

| 路径 | 作用 |
| --- | --- |
| `app/` | Qt 前端。`src/` 按页面、窗口、控件、数据、会话、探针等分目录；`tests/` 是 C++ 单元测试 |
| `rust/` | Cargo 工作区。`crates/jiwei-core` 是核心库，`crates/jiwei-ffi-c` 是 C ABI 边界与手写头文件 |
| `scripts/` | 构建、打包、文档生成与验证脚本；`scripts/e2e/` 是端到端脚本 |

## 文档

| 路径 | 内容 |
| --- | --- |
| `docs/features/` | 一个特性一页：怎么用、为什么这样设计，链到 ADR |
| `docs/verification/` | 命令与判据：构建、测试、探针、截图与验收矩阵 |
| `docs/adr/` | 架构决定记录；索引由 `scripts/adr-index.py` 生成 |
| `docs/naming/` | 积微 / jiwei 两套名字的边界与易漏点 |
| `docs/status.md` | 测试目标数、探针数、源码体积；由 `scripts/repo-stats.py` 生成 |

## 新增文件放在哪里

- 新的功能说明：`docs/features/<name>.md`，并在 `docs/features/README.md` 建索引；
- 新的验收命令：`docs/verification/<name>.md`，并在 `docs/verification/README.md` 建索引；
- 新的架构决定：`docs/adr/NNNN-<slug>.md`，然后运行 `python scripts/adr-index.py`；
- 新的可测口径：源码旁放纯函数 / 纯口径模块，并在 `app/tests/` 或 Rust 的 `tests` 模块里加测试；
- 新的脚本：`scripts/`（构建、打包、文档）或 `scripts/e2e/`（端到端验证）。

## 维护约定

- `docs/status.md` 与 `docs/adr/README.md` 是生成文件，不要手改；
- 文档里的命令必须能直接复制运行，路径与 flag 以当前代码为准；
- 文档引用截图时使用相对路径，并说明生成方式。
