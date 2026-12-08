# 0147 — goals.json 的普通 JSON 走直接建类型，不再为旧 Preserve 形状整棵树付费

> 架构审查候选 01（Strong）：先量、再改。[ADR-0054](0054-读快照量过了不重开ADR-0001.md)
> 留过重开门槛（goals.json 常态超过约 4 MB、或同一次动作连读好几遍）；这一轮用 5.3 MB /
> 20000 条的普通 JSON 夹具重开，只改**读侧的形状判断**，不动 Preserve 归一化本身。

## 背景

[ADR-0078](0078-写目标不再生成-Preserve-形状.md) 之后写侧只写普通 JSON（根是数组），
但 [`storage::load_goals`](../../rust/crates/jiwei-core/src/storage.rs) 仍对**所有**输入走：

```text
read_to_string → serde_json::Value（整棵树） → preserve::normalize → from_value → Vec<Goal>
```

旧 Preserve 文件（`{ "$id": …, "$values": […] }`）确实需要这条；但普通 JSON 不需要，
这份钱一直由所有读者（目标页、时间线、统计页、详情窗、分析板、写会话）分摊。

## 决定

`load_goals` 先看**根形状**：

- 根以 `{` 开头 → 旧 Preserve，走原路：`Value → preserve::normalize → from_value`；
- 其余（普通 JSON 的根是数组）→ `serde_json::from_str::<Vec<Goal>>` 直接建类型，再
  `ensure_entry_ids`。

**判据不是 `text.contains("$values")`**：时间线正文里完全可能写这四个字；那样会把普通文件
误判成旧形状（结果仍正确，但白付一次整棵树）。字符串解析 / 读侧兼容一个字都不动。

## 实测

环境：Windows x64、`win-release`、本机；夹具 `build/perf-review-big/积微/goals.json`
（7.0 MB 旧 Preserve）经 `save_goals` 转成 5.3 MB 普通 JSON（7 个根目标 / 20000 条时间线条目）。
每次 20 轮，预热 1 轮，取中位数：

| 输入 | 路径 | 中位数 | min / max |
| --- | --- | ---: | --- |
| 5.3 MB 普通 JSON | 改前：Value + normalize + from_value | **33.8 ms** | 32.6 / 34.9 |
| 5.3 MB 普通 JSON | 改后：直接建类型 | **11.5 ms** | 10.9 / 12.9 |
| 7.0 MB 旧 Preserve | 旧路径（不变） | **46.6 ms** | 45.4 / 51.9 |

拆开：读文件本身约 3.1 ms；根形状判断是 `trim_start().starts_with('{')`，O(1)；
旧 Preserve 的归一化仍是原实现。

端到端（`--debug-page-timing`，同一份 5.3 MB 普通 JSON 放进独立 APPDATA）：启动预热的
`prewarm.statsUs` **11.8–12.7 ms**、`prewarm.goalsUs` **15.4–16.2 ms**，与微基准的
11.5 ms 加上查询/建表开销一致；启动到首帧不变（首帧大头仍是首次原生窗口，不在本条）。

## 后果

- 所有经 `storage::load_goals` 的读者同时受益；不新增缓存、不碰 ADR-0001，也不改
  “每次读都整份解析”的既有取舍。
- 普通 JSON 的形状与错误文本不变；读失败仍报 `解析 {path:?} 失败: …`。
- 旧 Preserve 文件、正文含 `$values` 的普通文件、读入补 `legacy-` id 都有测试钉住。
- 想再省“同一次动作读好几遍”，仍应走 ADR-0054 的下一档（核心侧读快照 + 写透推进），
  不在本条里做。

## 验证

- `cargo test -p jiwei-core`：129 项全过；`cargo test`（工作区）全过。
- 新增 `storage::tests::plain_json_with_dollar_words_in_content_uses_the_fast_path`：
  正文里出现 `$values` / `$id` 仍走快路，且补了条目 id。
- `ctest --preset win-release -R "GoalRowsBatchTest|GoalsEditTest|DataChangeTest|StatsRepositoryTest|AlarmRepositoryTest|MissingAttachmentTest"`：6/6。

## 涉及文件

```text
rust/crates/jiwei-core/src/storage.rs     load_goals / read_normalized_text + 测试
docs/adr/0147-...                        本 ADR
```
