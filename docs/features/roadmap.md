# 里程碑路线

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

- [x] M1 技术栈验证骨架（CMake + Qt 空窗口 + Rust FFI 链路）
- [x] M2 主窗口外壳：导航栏 / 明暗主题 / 托盘图标
- [x] M3 数据层：Rust 数据模型 + JSON 持久化（读侧兼容历史 JSON 形状；写侧自 ADR-0078 起是普通 JSON）
- [x] M4 计时器：番茄钟 + 秒表/倒计时 + NumberScroll（音频与提示音在 M8）
- [x] M5 目标管理页：状态 tab / 搜索 / 排序 / 卡片 / 增删改 / 层级展开
- [x] M6 时间线 + 图片 + 快速记录
- [x] M7 统计页 + 热力图 + 报表
- [x] M8 小组件窗 + 设置页 + 音频
- [x] M9 发布：静态链接评估 + 打包（scripts/package.ps1）

## 已修观察项

- `--show report` / `--debug-analysis-board` 报告落盘后进程在退出阶段逗留：探针退出统一走
  `QCoreApplication::exit(0)`；`--show` 与 `--grab-page` 组合时不再各起一个事件循环。
