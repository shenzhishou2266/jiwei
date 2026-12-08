# 0139 闹钟写流程收成一个 module

> 架构审查候选 02 的第二刀：把 4 个 `dialog.exec()` 重试循环与 8 处失败提示收进
> `AlarmEditFlow`；对话框与仓库各是一个 adapter，重试 / 回滚政策只在 module 里说一遍。

## 背景

ADR-0138 把“失败是什么类别”收成了 `AlarmMutationResult::kind`，但“失败之后做什么”仍散在
页面里：

- `openAddPage` / `openPageSettings`：输入错误 → `dialog.setExplanation()` → 重新 `exec()`；
  写失败 → 弹“保存失败” → 页设置还要 `render()` 回滚；取消 / 未改名 → 直接返回。
- `openAddAlarm` / `openAlarmEditor`：写失败 → 弹“保存失败” → 重新 `exec()`；编辑态删除失败
  还要 `render()` 回滚，更新失败不回滚。
- `selectPageInCore` / `deleteAlarm` / 两个开关：失败 → 弹“保存失败” → `render()`。

结果是同一套“什么时候重开、什么时候回滚、什么时候不提示”写了四遍；唯一能验证它的方式是
真实窗口 + 探针。`AlarmPage.cpp` 仍无法在不建窗口的情况下测这些分支。

## 决定

1. **新增纯头 `app/src/pages/AlarmEditFlow.h`**：`AlarmEditFlow` 只认五个 port：
   - `write(const AlarmWriteRequest &) → AlarmMutationResult`（仓库 adapter）；
   - `nextPageDraft()` / `nextAlarmDraft()`（对话框 adapter，返回 `nullopt` = 取消）；
   - `showPageExplanation()`（校验失败回填说明行，然后重开）；
   - `showFailure(title, result, rollback)`（写失败提示，`rollback` 决定是否按快照重画）。
2. **一次写是一条命令**：`AlarmWriteRequest::Action` 九种，对应 `AlarmRepository` 的九个写入口。
   页面只在一个 `writeAlarm()` switch 里把命令映射到仓库；测试只用一个假 `write` 记录命令。
3. **流程自己拥有循环**：
   - 输入错误（`Validation` / `Capacity`）→ 回填说明行、重新 `exec()`，不关对话框；
   - 写失败 → 提示；页设置与“编辑态删除”回滚，新增 / 编辑态更新不回滚；继续重试；
   - `nullopt` → 取消；页设置未改名且未删 → `NoChange`，不产生写事务。
4. **无对话框的简单写也走同一个失败出口**：切页、页总开关、单条开关、行内删除用
   `mutate(request, title, rollback)`，不再各写一遍“提示 + render”。
5. **`AlarmMutationResult` 从 `AlarmRepository.h` 搬到 `data/AlarmErrors.h`**：flow 只依赖
   纯值头，不把 `QObject` / FFI 头拖进纯 module。
6. **行为逐条保留**：新增页 / 新增闹钟失败不回滚；页设置失败回滚；编辑态删除失败回滚、
   更新失败不回滚；删除失败后对话框重开并仍处于删除意图（既有脾气，不在这一刀修）。

## 考虑过的替代

- **把循环留在页面**：改动最小，但四份重试 / 回滚政策继续各写一遍，页面仍无 test surface。
- **虚拟 `AlarmDialog` 接口**：比 `std::function` ports 更“面向对象”，但每个对话框要新增
  一个 adapter 类；本仓已有的控制器端口（`AlarmRingController` / `SessionController`）都用
  `std::function`，这里沿用同一档。
- **flow 直接拿 `AlarmRepository*`**：少一个 `write` port，但 flow 测试要写临时文件 + 真实
  FFI，回到 `AlarmRepositoryTest` 那种集成形状；这一刀要的是政策测试，不是再测一次仓库。

## 后果

- `AlarmPage.cpp` 里不再有 `dialog.exec()` 的业务循环，`showMutationError` 只剩 flow 的
  failure port 一个调用点。
- `AlarmEditFlowTest` 用假 draft + 假 write 钉住 12 条分支：校验回填、写失败回滚 / 不回滚、
  取消、未改名、删除失败重试、简单写成功与失败。
- 页面仍需真实窗口探针验证装配（`--debug-alarm-edit` / `--debug-alarm-ring` /
  `--debug-alarm-geometry`）；纯 module 只负责政策。
- 以后加一种写动作：扩 `Action` 枚举 + 仓库 switch 一处，流程方法按需加一个；不会再复制
  一套“提示 + 回滚”。

## 验证

- `AlarmEditFlowTest`：新增页校验重试、写失败不回滚、取消、页设置未改名 / 改名 / 删除 /
  校验重试 / 写失败回滚、新增闹钟字段错误仍走保存失败、编辑态删除失败回滚、更新失败不回滚、
  `mutate` 成功 / 失败。
- `AlarmErrorsTest` / `AlarmRepositoryTest`（kind 与真实写事务）。
- `--debug-alarm-edit` 的增删改 / 上限 / 坏文件 / 写失败段；`--debug-alarm-ring` 的
  停响 / 合并段；`--debug-alarm-geometry` 的两档尺寸。

## 涉及文件

```text
app/src/pages/AlarmEditFlow.h        新增：draft / 命令 / ports / 四个流程方法 + mutate
app/src/data/AlarmErrors.h           AlarmMutationResult 搬进来；flow 只依赖纯值头
app/src/pages/AlarmPage.h/.cpp       editPorts / writeAlarm；四个对话框入口与四个简单写接上 flow
app/tests/AlarmEditFlowTest.cpp      新增：假 draft + 假 write 的政策测试
docs/adr/0139-...                    本 ADR
```
