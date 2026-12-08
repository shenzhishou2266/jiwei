# 0146 单实例按 `settings.json` 路径一把锁

> **状态：有效**

## 决定

- 范围按**同一个 `settings.json` 路径**：同一个 `%APPDATA%\积微\settings.json` 只允许一个进程；
  不同 `APPDATA` 的副本可以并存。
- 锁名 = `jiwei-single-` + `sha256(规范化 settings 路径).left(16)`；规范化 = 绝对、`cleanPath`、
  小写。路径为空时回落到通用配置目录下的同名文件。
- 真正互斥用 Windows 命名互斥量（`Local\` 前缀）；`QLocalServer` / `QLocalSocket` 只负责把
  参数交给第一个进程。**实测 QLocalServer 在 Windows 上允许两个进程同时 listen**，所以
  「listen 成功 = 主实例」不成立。
- 检查点：`QApplication` 之后、`AppContext::load()` / `Settings::normalize()` / 启动维护之前。
- 第二个进程带参数：无参数唤出；`--page` 唤出并导航；`--timer` / `--alarm` 切首页模式；
  `--autostart` 静默退出 0；`--dark` 忽略。
- 探针绕过：`--show`、`--grab-page`、`--probe-*`、`--debug-*`、`--diagnose`、`--tray-menu-shot`、
  `--probe-list`。`--debug-single-instance-host` 例外：它要作为主实例，才参与锁。
- 交棒失败：等 ack 最多 1.5 秒；非自启弹一次「积微已在运行，但无法唤出」并退出非 0；
  自启失败静默退出非 0。
- 第二个进程不建 `AppContext`、不载多媒体；交棒成功后直接 `return 0`。
- 崩溃 / 强杀：命名互斥量随进程消失（`WAIT_ABANDONED` 视为可接管）；命名管道随进程消失。

## 为什么不用文件锁

`settings.json` 会被多个写入者以「读盘最新 → 改一个字段 → 写回」的方式写；文件锁无法在
`AppContext::load()` 之前可靠地表达「同一份设置只跑一个进程」，而命名互斥量可以。文件锁还
要处理残留文件与权限。

## 验证

- `SingleInstanceArgsTest`：探针分类、激活消息编解码、锁名大小写 / 分隔符稳定性。
- `scripts/e2e/single-instance.py`：第二进程退出 0、主实例收到激活、探针绕过、主实例被杀后重拿锁。
- `--debug-single-instance-host` / `--debug-single-instance-send`。
