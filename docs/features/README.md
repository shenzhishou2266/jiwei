# 特性

一个特性一页：这里讲“它怎么用、为什么这样设计”，链到 ADR；入口见 [README](../../README.md)。
命令与判据的索引在 [docs/verification/](../verification/README.md)，词汇在
[GLOSSARY.md](../../GLOSSARY.md)。

| 页面 | 内容 |
| --- | --- |
| [提示音](sounds.md) | 五个槽位、三个预设、`SoundSources` 手改配方、回落规则 |
| [探针目录](probes.md) | `--probe-list`、`ProbeCatalogTest` 两向一致、闹钟探针 |
| [闹钟](alarms.md) | 三模式 / 页 / 三层开关 / 10 秒响铃 / 补响 / 独立数据 |
| [会话编排](sessions.md) | `SessionRegistry`、互斥、四个接缝、时钟启停 |
| [FFI 与批次接口](ffi.md) | 导出闸门、时长文案、扁平行 / 报表行 / 统计行 |
| [附件与时间线媒体](attachments.md) | 附件形状、迁移、来源、视频、其它文件、语音、板内媒体 |
| [目标页](goals.md) | 排序按可见子树、搜索去抖、查询建索引 |
| [图片查看窗](viewers.md) | 只留一份显示位图、长边预算 |
| [启动与首帧](startup.md) | 四页构造、空闲预热、首帧不等 emoji |
| [软件更新](updates.md) | 只检查 + 打开发布页面、8 状态、清单与残余风险 |
| [应用生命周期](app-lifecycle.md) | 关闭两档、托盘、开机自启、单实例 |
| [时间线](timeline.md) | 行池、行身份、逐行增量、四个分类 |
| [数据与统计](data.md) | 统计读门面、核心门面、数据变更令牌 |
| [界面与版式](ui.md) | 计时界面共用口径、窗口与控件版式、滚动与绘制细节 |
| [设置的读与写](settings.md) | 单一读取口径、单字段合并写 |
| [发布打包](release.md) | 打包流程、静态链接评估 |
| [里程碑路线](roadmap.md) | M1–M9、已知观察项 |
