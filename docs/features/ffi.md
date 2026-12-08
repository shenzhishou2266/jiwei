# FFI 导出必须有人用（ADR-0015）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

`jiwei_ffi.h` 的 141 个导出里曾有 **27 个 C++ 侧零调用**，全是"A 与 B 并存"的产物：21 个设置
逐字段窄 getter（`jiwei_settings_snapshot` 引入后它们成了同一批值的第二条读法）、以及
`jiwei_flat_count` / `jiwei_timer_total_seconds` 这类被批次接口取代的读法。它们没有任何测试或
调用点会因为存在而失败，但"该走哪条路"因此多了一个错误答案。现在**删掉 27、留下 5 并写明归属**。

`cargo test` 里加了一道闸（`every_export_has_a_caller_or_is_reserved`）：

```
每个导出要么在仓库代码里有调用方，要么列进 RESERVED 表并注明留给谁
```

写这条闸踩了四个坑，全在"什么算调用方"上，都写进测试注释了：`read_to_string` 只认 UTF-8
（本仓 C++ 含 GBK → 整个 `app/` 被静默跳过）、少数文件是 UTF-16LE（ASCII 间夹 NUL）、
仓库根数代数算错（少了 `crates/` 那一层）、**注释里提到不算调用方**（`jiwei_settings_refresh`
只在一句注释里出现，曾被误判成有人用）。另有一条兜底断言：抽查两个确定有调用方的符号，
确认扫描范围真的覆盖到了 `app/`。

```powershell
cargo test -p jiwei-ffi-c every_export_has_a_caller_or_is_reserved   # 加新导出而没人用 → 直接失败并报符号名
```

## 时长文案收成一处（`app/src/durationtext.{h,cpp}`，ADR-0014）

时长有两种口径，此前各有一份以上实现：**复合时长**（`"1d 2h"` / `"1h 1m 1s"`）在 Rust 核心
（经 FFI 取回），**小时数字**（`"12.5"` / `"0"`）在统计页与报表窗里**逐字重复两份**，
连 `"%1 h"` 的拼法都散在两处（共 16 个调用点）。

```cpp
QString formatHours(double hours);          // 恰好 0 → "0"，否则一位小数
QString formatHoursWithUnit(double hours);  // → "12.5 h" / "0 h"
inline double secondsToHours(int seconds);  // 全仓再无一处 `x / 3600.0`
```

**`"0"` 而不是 `"0.0"` 是有意的**（统计页/报表的"0 小时"位置很密，多一个小数点会明显变吵）
——这种"看起来能顺手改好"的地方最需要单一出处 + 测试，`DurationTextTest` 就是那条
断言。它还钉住一个容易搞混的边界：**不足 0.05 小时显示 `"0.0 h"`，不是 `"0 h"`**，
两种文案都可能出现，别想着合并。

`secondsToHours` 把秒→小时的换算收成一处（原先 12 处散在页面、仓库与差值计算里，
连整数除法陷阱 `x / 3600` 的隐患一并消掉）。这组函数放在独立的 `jiwei_duration_text` 库里：
它同时被 `jiwei_app_common`（StatsDelta）与 `jiwei_data`（StatsRepository）依赖，
塞进任何一个都会成环。

## 扁平行走批次接口（`jiwei_flat_goals_batch`）

目标行此前是 15 个逐字段 getter（`jiwei_flat_id` / `_title` / `_status` …）加逐串
`jiwei_string_free`；消费方要么写 15 次调用、要么写段装配循环（`GoalRepository::rowAt`
与目标选择菜单各有一份）。现在是一条批次调用取回整批：

```c
int32_t jiwei_flat_goals_batch(jiwei_flat_goals_handle *handle,
                               const jiwei_flat_goal_row_t **rows, int32_t capacity);
```

- `rows` 传 NULL 或 `capacity<=0` 时只返回总行数（先问大小）。
- 写入的是**行指针**（每项 8 字节），行结构的地址由核心装箱固定，所以指针可随查询结果
  长期持有；行里的字符串字段是借用指针，**不要** `jiwei_string_free`。
- 扁平结果里 `parent_id` 刻意留空（`flatten_into` 填 `None`）：扁平结果不参与"隶属于"
  独立展示，只有查询管线填它。这一点已写进 `GoalRowsBatchTest`——改成非空会改变
  `addParentGoalMenuItems` 的"排除当前父目标"行为。

字段对应关系是这个接口最容易错的地方（顺序/类型写错编译器不会说话），所以
`tests/GoalRowsBatchTest.cpp` 走真实路径核对：写 goals.json → `GoalRepository::snapshot()`
→ `flattenRows()`/`queryRows()`/`aliveIds()`，逐字段断言。

## 报表行走同一形状（`jiwei_report_goal_rows`）

报表目标行原先也是 14 条逐字段 getter（`jiwei_report_goal_title` / `_focus_sessions` /
`_is_completed` …），`ReportWindow::loadReport` 里是一段 12 次调用的装配循环。现在：

```c
int32_t jiwei_report_goal_rows(jiwei_report_handle *handle,
                               const jiwei_report_goal_row_t **rows, int32_t capacity);
```

约定与扁平行完全一致（NULL/0 只问大小；写入行指针；`goal_title` 是借用指针，不要释放）。
`jiwei_report_goal_count` 随之删除——批次调用返回的就是总行数。

两族的实现细节刻意保持对称，改动时成对看：

| | 扁平行 | 报表行 |
| --- | --- | --- |
| 行存储 | `BatchRows`（`Box<FlatGoalRow>`） | `ReportGoalRows`（`Box<ReportGoalRow>`） |
| 句柄字段 | `FlatGoalsHandle::batch` | `ReportHandle::batch`（均惰性装配） |
| 字符串 | `c_string_ref`（`CString::into_raw`） | 同左 |
| 释放 | `BatchRows::drop` | `ReportGoalRows::drop` |

> **装箱不是可选项**：行结构里存的是裸指针，若把结构体放进 `Vec`，`Vec::as_ptr()` 会随
> 扩容失效。`Box` 让行地址稳定，调用方存下的指针才不会变成悬垂。
> 另外 `String::as_ptr()` **不保证**尾部有 NUL，直接给 C 用是 UB——所以必须走
> `CString::into_raw`。

## 统计两族也走批次（`jiwei_stats_heat_rows` / `jiwei_stats_activity_rows`）

热力图格子（原 6 条 index getter + 1 条 count）与今日活动（原 3 条 + 1 条 count）同样收成
一次调用；`StatsHandle` 上各挂一个惰性装配的 `BatchRows`。

四族共用同一套批次机制，不再各写一份样板：

| 族 | 行结构 | 字符串字段 |
| --- | --- | --- |
| 扁平行 | `FlatGoalRow` | id / title / display_title / parent_title / parent_id |
| 报表行 | `ReportGoalRow` | goal_title |
| 热力图 | `StatsHeatRow` | 无 |
| 今日活动 | `StatsActivityRow` | goal_title |

`BatchRows<R: FreeBatchRow>` 负责装箱存储、按容量填充、并在释放时回收
`R::free_owned_strings()` 声明的那些 C 串。**加字段时只需改两处**：装配函数与
`free_owned_strings`——后者是这套接口唯一需要人肉对齐的地方，所以收在一个 trait 里。

统计家族里其余的是**标量**查询（今日/昨日/本月/累计的单个数值），没有可批次的"行"，
保持逐字段 getter 是对的。
