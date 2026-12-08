# 会话编排收进注册表（`session/SessionRegistry`，ADR-0016）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

`SessionController`（一种计时器的目标选择/互斥/记录协议）本身没问题，但它**周围**有三处：

- 两个控制器**互持兄弟指针**（`setSibling`，还给 `SessionController` 开了 friend），互斥靠
  "问兄弟"实现；
- 互斥口径连同两句中文提示写在 `conflictMessage()` 里，**不可测**（要测就得造出 AppContext、
  TimerHandles 与两个 FFI 句柄）；
- 通知散在 MainWindow：**8 条 `connect`**，主窗口必须同时认识 `PomodoroPage`、`TimerPage`、
  `WidgetWindow` 三种类型——加一个视图就要再改一遍它。

现在：互斥口径是 `session/SessionConflict.h` 里的纯函数（`SessionConflictTest` 7 项钉住
"只拦开始方向 / 全局目标不参与 / 比目标 id"三条边界）；`SessionRegistry` 持有两个控制器、
自己裁互斥、自己广播 `ticked(kind)` / `stateChanged(kind)`；MainWindow 的 8 条 connect
变成 **2 条**。顺带删了两处死代码：`goalChanged()` 信号（全仓无订阅方，注释却在说"视图经它
跟上"）与 `onMainPageTickedProbe()`（只写一个没有读者的字段）。

**控制器不再收整个 `AppContext`**（架构审查 06）：它只认四个接缝——`GoalPort`（标题 /
累计 / 添加子目标）、`SessionSink`（落会话）、`SoundPort`（完成提示音）、`ClockSink`
（重判时钟）。生产适配器在 `session/SessionAdapters.*`；控制器与注册表住进 `jiwei_session`
库，`SessionControllerTest` 用四个假实现，`SessionRegistryClockTest` 不再重编
`AudioService`、不链 QtMultimedia。

**接线也有端到端验证**——纯函数测不到"注册表有没有把对侧接上去"：

```powershell
python build\tools\test-session-conflict.py    # 同目标被拒且状态不变、提示到位、跨目标放行
```

三处同步探针是这一族的核心验收（数值与改动前一致）：`--debug-widget-sync`
`samples=328 mismatches=0 maxMismatchMs=0`、`--debug-widget-reset-sync` `emitRoundTripMs=0`
且一轮事件循环内追上、`--debug-widget-mode-sync` 模式切换正确。
