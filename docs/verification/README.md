# 验收

命令 + 判据，尽量做成可复制运行。入口见 [README](../../README.md)；特性叙事在
[docs/features/](../features/README.md)。

| 页面 | 内容 |
| --- | --- |
| [构建与测试](build-and-test.md) | `cargo test` / `ctest` / FFI 自检；新增可测口径的连库规则 |
| [闹钟验收](alarms.md) | 探针矩阵、e2e、几何 / 截图、性能数字 |
| [分析板媒体验收](board-media.md) | 20 张视频卡的分析板、时间线视频、窗口 owner 交接、切数据目录、删源撤销 |
| [更新验收](updates.md) | 清单 / 状态机 / 本地 HTTP / 版本契约 |
| [应用生命周期验收](app-lifecycle.md) | 关闭两档、自启注册表、单实例交棒 |
| [调试 / 截图入口](debug.md) | `--debug-*`、`--grab-page`、离屏抓图与像素核对 |

特性页里的命令仍是可复制运行的；按特性找：

| 特性 | 命令在哪 |
| --- | --- |
| 提示音 / 设置 | [sounds](../features/sounds.md)、[settings](../features/settings.md) |
| 探针目录 | [probes](../features/probes.md)（`--probe-list`） |
| 会话编排 | [sessions](../features/sessions.md)（`build/tools/test-session-conflict.py`） |
| 附件 / 视频 / 其它文件 / 语音 | [attachments](../features/attachments.md)（迁移、来源、视频、文件、录音） |
| 分析板 | [分析板媒体验收](board-media.md) 与 `--debug-analysis-board` |
| 图片查看窗 / 版式 | [viewers](../features/viewers.md)、[ui](../features/ui.md) |
| 发布 | [release](../features/release.md)（`scripts/package.ps1`） |
