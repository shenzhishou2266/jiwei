# 0128 `alarms.json` 独立成一份

> 闹钟的数据既不塞进 `settings.json`，也不塞进 `goals.json`：单独一份带版本的
> `alarms.json`，由 Rust 核心读写，C++ 只经 `AlarmRepository` 的值快照操作。
> 这样闹钟可以整目录替换数据、坏了只影响闹钟，也不和目标 / 会话 / 统计的历史形状纠缠。

## 背景

闹钟需要保存的是：页（id、名字、页总开关）、每条闹钟（id、`HH:mm`、文本、预设音效、
单条启用），以及一份只服务去重的 `LastFired`。它跟已有三份数据的关系都很弱：

- `settings.json` 是“单字段合并写”的全局设置（[ADR-0007](0007-设置走单一读取模块与单字段合并写.md)），
  还有“不认识的字段整包写回时会丢”的已知取舍（[ADR-0020](0020-settings-json-未知字段会被整包写回抹掉.md)）。
  把每天会变的页 / 闹钟放进去，会让每次编辑都碰整份设置，也让“坏文件只坏闹钟”做不到。
- `goals.json` / `sessions.json` 是目标与会话的历史；闹钟不产生历史、不进统计、不写会话。
  放进去会把两套生命周期绑在一起（[ADR-0001](0001-目标数据不做常驻缓存.md) 的读快照口径也会被拖下水）。
- 闹钟要求“整体换数据目录”时一起换（[ADR-0074](0074-变化清单按我读哪些文件过滤.md) 的路径清单），
  独立文件让 `DataPaths` 多一项就够，不需要在换目录时拆分设置里的闹钟字段。

## 决定

1. **一份文件一个版本**：`{ Version, SelectedPageId, Pages, LastFired }`；缺省 `Version` 按 1 读，
   大于 1 按读失败处理（不猜、不丢字段）。
2. **用户数据与运行状态同文件**：`Pages` 与 `LastFired` 一起写；`LastFired` 保存时剪掉已经
   不存在的 id（理由见 [ADR-0132](0132-lastfired-与用户数据同文件.md)）。
3. **读失败不碰原文件**：返回可用句柄 + `loadError`，内存里给一份空白「日常」；第一次保存前
   把坏文件备份成同目录 `alarms.json.bak`（覆盖旧备份，见 [ADR-0133](0133-闹钟写事务每次读最新.md)）。
4. **`DataPaths.alarms` 进监视清单**：仓库只对 `alarmsPath` 发 `changed()`（ADR-0074 的同一条口径）。
5. **不与更早的数据形状共享**：沿用 [ADR-0028](0028-数据格式以当前应用为准.md)，不为兼容旧形状加字段。

## 取舍

- **多一份文件、多一条读写路径**：换来坏文件隔离、整目录切换和独立的写事务。
- **`LastFired` 不是用户配置**：它跟用户数据同文件，手改文件时可能一起被改；这是有意的——
  闹钟不需要“今天已响”的历史，去重标记丢了最多再响一次，不会破坏用户配置。
- **不做跨实例锁**：单进程是产品边界；两个实例同时编辑接受窗口内 last-writer-wins。

## 验证

- Rust：`alarms_read` / `alarms_write` 覆盖缺文件、缺省版本、坏文件、页 / 闹钟往返、
  `LastFired` 逐条、`.bak`、上限与错误文本。
- C++：`AlarmRepositoryTest` 覆盖快照、写事务、外部重载、自写 rebase、删选中页后的相邻页。
- 端到端：`build/tools/test-alarms.py` 用隔离 `APPDATA` 跑两页 / 切页 / 坏文件 / 写失败。

## 涉及文件

```text
rust/crates/jiwei-core/src/alarms.rs     文档形状 / 读写 / 校验 / .bak
rust/crates/jiwei-ffi-c/                 类型化 FFI（读 batch + 逐操作写）
app/src/data/AlarmRepository.h/.cpp      值快照 + 写事务 + changed()
app/src/data/Alarms.h                    纯值类型与上限
app/src/appcontext.h                     DataPaths.alarms / alarmsPath / alarms
```
