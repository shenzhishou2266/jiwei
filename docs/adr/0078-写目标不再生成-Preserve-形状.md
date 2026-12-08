# 0078 — 写目标不再生成 Preserve 装饰形状

> 架构审查候选 4（Strong）。问题一句话：`save_goals` 每次落盘都先建一棵 `Value` 树、再建一棵
> 带 `$id/$values/Parent` 的装饰树、最后才序列化成文本；6.9 MB 的 `goals.json` 保存期间三四份
> 表示同时驻留。ADR-0028 已经写明"新写的形状不必让其它客户端读得懂"，这一条把写侧真的改掉。

## 背景

历史数据格式使用 `ReferenceHandler.Preserve` 风格的 `$id` / `$values` / `Parent` 装饰，
目标页靠 `Parent == null` 判断顶层卡片。为兼容这种形状，`storage::save_goals` 一直做三趟：

1. `serde_json::to_value(goals)` → 一整棵 `Value` 树；
2. `preserve::decorate_preserve(plain)` → 又一棵带 `$id` / `$values` / `Parent` 反引用的树；
3. `write_pretty(&decorated)` → 再序列化成文本。

[ADR-0028](0028-数据格式以当前应用为准.md) 已经把"跨客户端兼容"从产品约束降级为
"读侧兼容还没拆"。[ADR-0054](0054-读快照量过了不重开ADR-0001.md) 只处理了读侧
（非 Preserve 的两份收成一次解析），写侧那两棵树一直留着。

## 决定

1. **写侧只写普通 JSON。** `save_goals` 直接把 `&[Goal]` 交给 `write_pretty`
   （`serde_json::to_string_pretty`），不再 `to_value`、不再 `decorate_preserve`。一次保存从
   "`Value` 树 + 装饰树 + 文本"变成"文本"。
2. **读侧原样保留。** `preserve::normalize` / `storage::read_normalized` 不动：用户磁盘上可能
   仍是历史 Preserve 文件，读侧必须继续归一化；新写出的普通 JSON 对 `normalize` 是恒等，
   同一套读法两边都吃得下。`goals.json` 的两趟解析也**不**收成一次（ADR-0054 的决定仍然有效）。
3. **删掉写侧死代码。** `preserve::decorate_preserve` / `decorate` / `take_id` 及其反向测试删除；
   `normalize` 的测试（解包、去 `$id`、`$ref` 原样、普通 JSON 恒等、嵌套）全部保留。
4. **写出的形状。** `goals.json` 和其它两份一样是普通 PascalCase 缩进 JSON：根是数组，
   `Children` / `Timeline` / `StatusHistory` / `Attachments` 都是普通数组，没有 `$id` / `$values`，
   也没有 `Parent` 字段。
5. **旧文件仍然读得进来。** 用现有的历史格式夹具（`$id/$values` + `Parent`）加了一条
   "从磁盘 load"的测试；读进来、写回普通 JSON、再读，数据等值。

## 实测（release，同一台机器，5 轮均值）

夹具：`build/r13-appdata-scale/积微/goals.json`，2 万条时间线条目 / **6.9 MB**（7 个目标）。
计时与堆峰值都只量 `save_goals` 一次调用（去掉加载夹具与首次热身；峰值用全局分配器记
"保存期间相对保存前"的增量）：

| 量 | 改前（`Value` + 装饰树 + 文本） | 改后（只写文本） | 变化 |
| --- | --- | --- | --- |
| 一次保存 | **51.7 ms** | **10.7 ms** | **−79%**（约 4.8 倍） |
| 保存期间堆峰值 | **35.3 MiB** | **8.0 MiB** | **−77%** |
| 写出的文件 | 6.96 MB（装饰形状） | **4.51 MB（普通 JSON）** | **−35%** |

耗时五轮：改前 52.1 / 53.2 / 49.6 / 51.9 / 51.5 ms；改后 10.5 / 10.8 / 10.6 / 11.3 / 10.6 ms。
堆峰值五轮都是 35.3 / 8.0 MiB。省下的正是那两整棵树；文件也小了，因为不再重复写元数据。

## 代价与风险

- **更早的客户端读不懂新写出的 `goals.json`。** 这是 ADR-0028 已经接受的方向；如果两个实现
  还要共用同一个数据目录，那么"新形状"与"其他实现可读"不可兼得。写侧的装饰逻辑已从代码里删除，
  真需要回头时按 git 历史恢复，或另做一个显式的导出接口——不要把它重新混进每次保存。
- **读侧兼容不是永久的。** 本 ADR 只定"不再写旧形状"；旧文件要不要**永远**读得进来仍未决定
  （ADR-0028 的保留项）。真要退役 `preserve::normalize`，先清点用户数据、单独写 ADR。
- 保存后的附件清理（后续按 [ADR-0083](0083-保存只写附件清扫按产生垃圾的时机.md) 移出保存路径）、
  改名同步会话、删除子树清附件、空保存不落盘这些写路径都在 `save_goals`
  之外，行为不变。

## 测试与验收

```powershell
cd rust; cargo test; cd ..
ctest --preset win-release
python build\tools\test-goals-write.py
python build\tools\test-goals-noop-save.py
python build\tools\test-kind-migration.py
python build\tools\test-attachment-migration.py
```

- `storage` 单测：写出的文本没有 `$id` / `$values` / `Parent`，根与 `Children` / `Timeline`
  是普通数组；写→读全树等值（含子目标、时间线、附件）。
- 历史 Preserve 夹具从磁盘 load 成功；写回普通 JSON 后再读等值。
- `preserve` 只剩读侧测试（5 条），全过。
- Python 的 `walk` 本来就兼容两种形状，这四条端到端逐一 PASS；`test-goals-noop-save.py`
  仍钉住"空保存逐字节不动"。

## 什么情况下重开

- **跨客户端兼容重新成为约束**（例如要求两个实现共用同一个数据目录、且较旧实现必须能读新文件）：
  重新引入写侧装饰，并重新评估它值不值那两棵树；那时应该先量"是否真的必须共用文件"。
- 读侧兼容要退役：先回答 ADR-0028 留下的"旧数据要不要永远读得进来"，再谈删除 `normalize`。
