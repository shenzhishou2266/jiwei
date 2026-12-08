# 设置的读与写（`app/src/data/Settings.h`）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

settings.json 的**读取**只有一条代码路径。此前是 15 个调用点在 8 个文件里各自重写
`jiwei_settings_load → 取字段 → jiwei_settings_free`（两个计时页还是**每秒**跑一遍只为读
一个布尔值），而 `AppContext` 里另并存着半份缓存——它按字段加载了 20 个中的 8 个，
**加载后从没有任何读取点**，只被原样传给 `TimerHandles`。现在：

- **读**一律经 `Settings::instance().current()`。它持有定型快照；**什么时候重读由外部通知**
  （第八轮的 `data/DataChange` 监视器盯 settings.json，变了就 `Settings::reload()`），
  所以"别处改了设置"本进程仍能跟上，而每次 `current()` 不再自己整读一遍文件——此前小组件的
  100ms 刷新会让它每秒整读并哈希 settings.json **10 次**，两个计时页再各 1 次，只为读一个
  `whiteNoiseEnabled`。
- **写**一律是**单字段合并写**（Rust 侧 `SettingsHandle::update`：读回磁盘最新内容 →
  只改这一个字段 → 写回），绝不整包写回——否则会把别人后写的字段回退。读侧与写侧
  **不共享句柄**：每次写入开一个临时句柄、写完即释放。
- **连续改的控件（音量滑杆）走「预览 / 提交」两档**（[ADR-0085](../adr/0085-滑杆只预览停手才提交且自写回声只重算一份.md)）：
  `previewSounds` / `previewWhiteNoise` 只记待写值（提示音与白噪音仍按每一格即时生效），
  停手 250ms 后 `commitSounds` / `commitWhiteNoise` 才做**一次**上面那种合并写。
  一次拖动因此只写一次、只发一次 `settingsSaved`；改前是每格一次（最多约 100 次）。
  `Settings::writeCount()` 与探针 `--debug-settings-drag` 把「写了几次」变成可断言的数字。
- settings.json 的路径只在这里拼（此前 `AppContext` / `TimerHandles` / `AudioService`
  各拼一次，还要把它当参数穿进那个单例）。`AppContext` 里那 8 个死字段与 `settingsPath`
  已删除。

指纹取 **mtime 纳秒 + 文件大小 + 内容哈希**（口径与 `data/DataChange` 一致）。前两项对标
原来的 `TimelineWindow::dataStamp()`，第三项是为了兜住 NTFS 的 100ns 时间粒度——同一刻度内
连写两次会让前两项都不变，而"漏掉一次外部改动"是静默的正确性问题，不是性能问题。

**第一次可单测**：`Settings::setFilePathProvider()` 可以把位置指到临时目录（**测试专用**），
于是这条缝不再只能靠"进程级改 `%APPDATA%`"做端到端。`app/tests/SettingsTest.cpp`（25 项）
钉住：缺文件回落到默认值、外部改写后 `reload` 生效、没 `reload` 时读的是快照、
单字段写不覆盖别人写的字段、写完重开仍在、文本字段的编解码容错、
**"保存提示音不碰手写的 `SoundSources`"**（ADR-0021 那条结构保证的回归）、
**"100 格预览只落盘一次、且最后一格才是落盘值"**（ADR-0085），
以及**写错形状的 `SoundSources` 会让整份设置回落默认**——这是接受了的已知代价
（ADR-0022 第 3 节），有测试钉住它，别当成缺陷去"修"。

**文本字段的编解码**收在 `data/SettingsText.{h,cpp}`：白噪音 `名称,启用,音量`、提示音名，以及
提示音这一侧的**词汇与常量**（槽位、三个预设名、槽位的内置默认音、预设 → 出厂文件那张表）；
"这份设置**现在**会响什么"由 `data/SoundSources.{h,cpp}` 回答（ADR-0025）。此前 `SettingsPage`
与 `AudioService` 各解析一份、默认音量也各写一份，`AudioService::NoiseState` 还与持久化用的
结构字段完全重复。现在读的一侧走同一套（`AudioService::NoiseState` = `WhiteNoiseState`）。
容错行为**照旧**（段数不足忽略、启用只认字面量 `true`、音量解析失败当 0）——那些不是随手定的，
别在重构里顺手"改好"。

两条实测过的行为（`--show widget --debug-dump-widget`）：

- 隔离 `APPDATA` + 一份非默认 settings.json，几何文本里 `themeIsDark=1`、
  `pos=120,240 topmost=1`、`whiteNoiseEnabled=1` 与设置一致；
- **运行中外部改写**：启动时 `WhiteNoiseEnabled=false` → 外部改成 `true` →
  `whiteNoiseEnabled=1` 且白噪音按钮真的出现。这条现在是自动核对的：

```powershell
python build\tools\test-settings-live.py   # 隔离 APPDATA；小组件开着时进程外改设置 → 几何文本里按钮出现

# 一次音量拖动改前/改后：写了几次盘、GUI 线程耗时、自写回声重算了几份指纹（ADR-0085）
$env:APPDATA = "$PWD\build\cand4-appdata"
build\win-release\app\Release\jiwei.exe --debug-settings-drag build\cand4-drag.txt
Get-Content build\cand4-drag.txt
```

`dumpGeometry` 里新增的 `pos=` / `topmost=` / `whiteNoiseEnabled=` 就是为核对这几项加的：
原来的几何文本不报窗口位置，"设置里的位置真的被读到了"只能目测。

> 决定与边界见 `docs/adr/0007-设置走单一读取模块与单字段合并写.md`。**不要**把 goals.json
> 也照这样缓存起来：判据是**写者面是否收敛**——settings.json 的写入方收敛，
> goals.json 有 6+ 个写者面（见 ADR-0001）。

## 设置页的四分类（ADR-0144 / ADR-0145）

设置页固定四类，顺序 **计时 / 声音 / 通用 / 关于**；导航 440 宽、四等分、48 高，
窄窗口收到 100%，不换行、不缩图标。

- **计时**：番茄钟时间设置、计时器设置。
- **声音**：提示音设置、白噪声设置。
- **通用**：外观、小组件、窗口与启动、数据、语音听写；每张卡片内部已有标题，卡外不再重复一层说明。
  外观与语音听写都留在这里，不单独成页。
- **关于**：版本、自动检查、检查更新、状态卡、发布说明、打开发布页面。

「窗口与启动」里：关闭行为是一行两档（收进托盘 / 完全退出）；开机自启是一行开关。
正常态**不显示**自启状态行，也不显示开发构建提示；只有异常态（未生效 / 被 Windows 禁用 /
路径仍是旧位置 / 写入失败）才出现一行警告 + 动作。

新字段仍走同一个 `settings.json` 与单字段合并写：`CloseBehavior`（字符串 `"Tray"` / `"Exit"`）、
`AutostartEnabled`、`TrayHintShown`、`AutoCheckUpdates`（旧文件缺字段时默认开）、
`LastUpdateAttemptAt` / `LastUpdateSuccessAt`（UTC Unix 秒）、`SkippedUpdateVersion`、
`AsrModelId`（空 = 语音听写用模型目录的默认项；ADR-0160）。
未知 `CloseBehavior` / 非字符串 skipped 走宽松反序列化回落默认，不让整份设置重置。
