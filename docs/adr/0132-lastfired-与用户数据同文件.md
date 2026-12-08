# 0132 `LastFired` 与用户数据同文件

> `LastFired` 不是用户配置，也不产生历史：它只回答“这条闹钟这一天的这个应响时分
> 是否已经处理过”。它和 `Pages` 同存一份 `alarms.json`，按**应响日 + 应响时分**去重，
> 保存时剪掉已不存在的 id。

## 背景

重启不重复、跨日只补一次、改时间后新时刻能再响，都要求一份持久的“已处理”标记。
如果单独存一份文件，有两个问题：

- 一次响铃要同时改用户数据（不会改）和标记文件（会改），两个文件之间没有事务；
- 换数据目录 / 备份 / 恢复时要多管一份文件，还可能出现标记与闹钟 id 对不上。

按“实际响的墙钟时刻”记也不行：23:59 的闹钟在 00:00:30 补响，实际时刻是次日 00:00，
但这一组对应的应是昨天 23:59；按实际时刻记会让第二天的 23:59 被误判成已响。

## 决定

1. **同文件**：`{ Version, SelectedPageId, Pages, LastFired }` 一次读、一次写；
   标记与页 / 闹钟永远来自同一份快照。
2. **按应响日 + 应响时分去重**：`LastFired[alarmId] = { Date, Time }`；
   跨日补响写`Date=昨天, Time=23:59`，不写实际墙钟。
3. **逐条标记、一次事务**：`markFiredMany` 的 `ids` 与 `dates[]` / `times[]` 平行；
   合并响铃可以跨应响分钟。任一条不存在 / 标记不合法 → 整组不写。
4. **保存时剪掉不存在的 id**：删除闹钟 / 页后，`LastFired` 里对应项一起消失；
   不保留“曾经响过”的历史。
5. **只服务去重**：不做“今天已响”的行标记；标记丢失最多再响一次，不会破坏用户配置。

## 取舍

- **手改文件可能连带改标记**：接受；它不是用户配置，最坏结果是重复响一次。
- **不做跨实例协调**：同一文件 last-writer-wins；单进程是产品边界。
- **不按“实际响”记**：视觉上“刚刚响过”时间与实际墙钟可能差一两分钟（补响），
  但去重语义正确。

## 验证

- Rust `alarms_write`：`mark_fired_many_writes_each_own_due_date_and_time_in_one_transaction`。
- `AlarmDecisionTest`：今天已标记不候选、跨日回看昨天、改时间后新时刻可再响。
- `--debug-alarm-tick`：`startup-restart-dedup`、`cross-midnight-dedup`、`time-change`；
  `--debug-alarm-catchup`：`restart-after-fire`、`cross-midnight-restart`、`clock-rollback`。
- `--debug-alarm-ring`：`resolved=11 lastFired_writes=11`（每次进入 / 并入都逐条写）。

## 涉及文件

```text
rust/crates/jiwei-core/src/alarms.rs   LastFired 读写 / 剪枝 / mark_fired_many
app/src/alarms/alarm_decision.h/.cpp   按应响日 + 时分判定
app/src/alarms/AlarmRingController.cpp 进入 / 并入时逐条 markFired
app/src/data/AlarmRepository.cpp       markFired 一次写事务
```
