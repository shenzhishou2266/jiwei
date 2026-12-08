# 构建与测试

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。
> 测试目标数、探针数与源码体积只有一个出处：[docs/status.md](../status.md)（脚本生成）。

```powershell
cargo test --manifest-path rust/Cargo.toml      # Rust（含 FFI 导出闸门）
ctest --preset win-release                      # C++ 单元测试（目标数见 docs/status.md）
build/win-release/app/Release/jiwei-ffi-check.exe   # FFI 链路自检，返回 0 即通过
```

构建与测试默认 8 路并行（preset 里的 `CMAKE_BUILD_PARALLEL_LEVEL` / `CTEST_PARALLEL_LEVEL`），
`jiwei` 目标用 `/MP` 与 Qt 头 PCH；理由与实测见
[ADR-0148](../adr/0148-构建与测试默认并行.md)。机器更大时可只改 preset 里的两个数字。

C++ 侧此前**没有任何测试目标**（`app/` 下只有 `jiwei` 与 `jiwei-ffi-check`），
`app/src` 的体量与当前状态见 [docs/status.md](../status.md)；那套离屏截图 + 几何文本核对能看出"窗口长什么样"，
但看不出"判定临界值对不对"。测试目标从时间线的筛选/排序开始：

`app/tests/TimelineRowsTest.cpp` 覆盖 `visibleTimelineRows()`（4 条筛选判定 + 排序 + **搜索：内容与
附件名**，41 个用例）与 `timelineRowKey()` 这条**行的身份判据**：下标移位身份不变，内容/分类/时间戳/附件
任一变化身份就变，附件块与内容之间不歧义（内容里带换行也不会与"内容 + 附件"撞成同一个键），
编辑卡那个"正在预览的身份"（`previewRowKey`）也是纯函数、直接测得到。
它之所以可测，是因为这段口径已经不嵌在 `rebuildList()` 里了——

```cpp
// app/src/windows/TimelineRows.h：纯函数，行进去、行出来
QList<TimelineRow> visibleTimelineRows(const QList<TimelineRow> &rows,
                                      const TimelineFilter &filter);
```

`rebuildList()` 现在只做两件事：把窗口的筛选条件装进 `TimelineFilter`、把结果挂成控件。
口径的源文件由 `jiwei_app_common` 静态库提供，**app 与测试链接同一份**（不各自编译一份，
否则又成了"同一口径两份实现"）。

第二块是统计页的「与昨天相比」（`app/src/data/StatsDelta.{h,cpp}`，`tests/StatsDeltaTest.cpp`）：
原先四张今日卡片各写一遍"算差值 → 判正负 → 拼文案 → setStyleSheet 换色"，共 12 处内联
`color: %1;`，四份里任意一份漂移都不会有人发现。现在是一个纯函数返回 `{文案, 颜色角色}`，
颜色以 `ThemeColor` 角色表达（测试因此不受换主题影响）。

**新增一个可测口径**：把 `.cpp` 加进 `app/CMakeLists.txt` 的 `jiwei_app_common`，
在 `tests/` 下加一个 `*Test.cpp` 并加进那个 `foreach` 列表。纯口径模块不需要额外链接库；
把结果落进控件的那一层（如 `applyDelta`）留在页面里，否则 `Theme.cpp` 会被拖成测试依赖。
需要动目标数据的测试（如 `GoalRowsBatchTest`）改连 `jiwei_goal_repository`——app 与测试
依旧链接同一份 `GoalRepository.cpp`，不各编一份。**头文件即模块**的纯口径也可照此办：
`windows/AttachmentKinds.h`（扩展名 → 附件类别 / **图标**）没有 `.cpp`，加进 `jiwei_app_common`
的来源列表只为"它属于哪个库"一眼可见，`tests/AttachmentKindsTest.cpp` 直接测它；
`windows/AttachmentDisplay.h`（大小文案 + 点开之后的反馈判定）与 `tests/AttachmentDisplayTest.cpp`
同一条（票 06）。

**一层若带着 QtMultimedia，别塞进 `jiwei_app_common`**：那个库被**每个**测试目标链接，塞进去等于
让所有测试都去链解码器。票 10 的播放模型因此单独一个库（`jiwei_voice_playback`：纯模型 + 可注入的
后端接口 + 读容器头量时长的那个纯口径，只连 Core 与 `jiwei_duration_text`），真后端再一个
（`jiwei_voice_player_backend`，QtMultimedia）——**不进 `foreach`** 的那几条测试在
`app/CMakeLists.txt` 里显式写清各自连什么（模型那一族连前者、真后端那条连后者），
而且**链接的是库、不是把 `.cpp` 再编一份**（这条容易顺手写错，评审时抓过一次）。

口径**可以问核心**：`jiwei_app_common` 经 `jiwei_duration_text` 已经带着 FFI 头路径与 Rust
静态库，所以"这个判定只有核心那一份实现"优先于"本库一个 FFI 都不碰"——附件来源
（`TimelineRows.cpp` 的 `attachmentSourceOf` → `jiwei_attachment_is_self_produced`）就是这么做的。

日期断言用本地时间表达式而非硬编码 epoch，时区/夏令时变了不会假失败。
