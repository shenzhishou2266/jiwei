# 0153 — 写路径量过不做：保留 pretty，不立后台写队列

> 架构审查候选 07（Speculative，写路径）。原报告的问题是「每次编辑同步重写整份
> goals.json」：5.3 MB / 20k 条目实测 pretty 序列化 9.7 ms、紧凑 7.5 ms（字节 −24%），
> ADR-0078 后一次保存约 10.7 ms。它同时留了两个前置决定：**pretty 是不是产品要求**，
> 以及**后台写失败时界面怎么回滚**。这一条先把数补到当前代码上，再给出结论。

## 背景

当前写路径（`storage::save_goals`）：

```text
GoalRepository::Edit 变更
  → GoalsHandle::save_to
    → storage::goals_json（serde_json::to_string_pretty）
    → storage::write_goals_text（std::fs::write）
    → publish_goals_snapshot（ADR-0151）
```

整段在调用 `jiwei_goals_save` / 变更 FFI 的线程上同步执行；界面侧就是 GUI 线程。
`jiwei_goals_save` 的返回值当前同时表达「写盘成功」与「发布快照成功」。

## 实测（release，同一台机器，7 轮中位数）

| 夹具 | pretty 序列化 | 紧凑序列化 | pretty 保存（序列化+写盘） | 紧凑保存 | 字节数 |
| --- | ---: | ---: | ---: | ---: | --- |
| 5.3 MB / 20k 条普通 JSON | **8.97 ms** | 6.52 ms | **11.12 ms** | 10.70 ms | 5,334,223 → 4,052,766（−24%） |
| 真实 66 KB / 12 目标 | **0.14 ms** | 0.09 ms | **约 5.3 ms（首次写）/ 0.4 ms（热写）** | 0.4 ms | 65,955 → 45,497（−31%） |

两个关键点：

1. **紧凑写省不下保存时间。** 5.3 MB 上序列化省 2.45 ms，但保存总时间只差 **0.42 ms**
   （写盘/文件系统占了大头），落在盘速噪声里。省下的是 **24% 文件体积**，不是用户能感知的
   那一下。
2. **真实数据没有 10 ms 问题。** 66 KB 的保存是毫秒级（首次写约 5 ms，热写约 0.4 ms；
   这个数还受杀毒/文件缓存影响），真正需要关心的是 5 MB 级压力夹具。

## 决定

1. **保留 pretty（ADR-0078 的写侧形状不变）。** 它利于人读/排错，而紧凑写换来的 24% 体积
   没有换到可感知的保存时间。不做一次性格式迁移。
2. **不立后台写队列。** 5.3 MB 夹具 11 ms、真实数据毫秒级；为这个量级引入
   「按序队列 + 失败回滚 + 退出 flush + Watcher 时序 + 异步返回值语义」不划算，
   而其中任何一项做错都会变成数据正确性问题。ADR-0054 的纪律同样适用：没有量到
   ≥16 ms 的常用路径，不换这一块面。
3. **不改 FFI。** `jiwei_goals_save` 保持同步返回；调用方不需要区分「已排队」与「已落盘」。
4. **不新增探针/测试目标。** 这条的复现是临时微基准（不随仓库保留），结论落在本 ADR
   与性能日志里。

## 代价与风险

- **保存仍是 GUI 线程同步。** 5.3 MB 夹具上一次编辑仍会占约 11 ms；如果未来真实数据
  增长到 5 MB 级，这一下会变成可感知的卡顿。届时按下面的重开门槛重开。
- **紧凑写的收益被记在“文件体积”而不是“保存时间”上。** 如果未来选择紧凑，仍要单独量
  一次保存 p95，不要拿 24% 字节数当延迟收益。
- **后台写的失败语义没有定义。** 这一条刻意不碰：写失败是回滚界面、重试、还是提示后保留
  旧文件，必须先有明确的产品决定；在决定之前做队列，只会把失败路径散到更多地方。

## 什么时候值得再动（重开门槛）

满足任一条再开新票，并先跑同一份微基准与 `test-goals-write` / `test-goals-noop-save`：

- 真实 `goals.json` 常态 **>4 MB**，或一次保存 p95 **>16 ms**，且用户报告编辑后有可感知停顿；
- 保存期间界面出现掉帧/输入延迟（不是只看单次保存的均值）；
- 产品明确要求紧凑格式（例如为了体积/同步），那是一次格式迁移，单独写 ADR，不与后台队列混在一起；
- 决定做后台写：先定义失败/回滚/退出 flush 的语义，再写新 ADR；不要直接在 `save_to` 里起线程。

## 验证

```powershell
cd rust; cargo test; cd ..
ctest --preset win-release          # 104/104
python build/tools/test-goals-write.py
python build/tools/test-goals-noop-save.py
```

- 本轮没有改代码；`cargo test` 与 `ctest` 仍全绿（候选 5 后连续三次 104/104）。
- 复现微基准（临时 example，已删除）：`storage::goals_json` / `serde_json::to_string` /
  `storage::save_goals` / `storage::write_goals_text` 的 7 轮中位数，夹具同上。

## 涉及文件

```text
rust/crates/jiwei-core/src/storage.rs   goals_json / write_goals_text / save_goals（未改）
docs/adr/0153-…                          本 ADR
内部性能记录             2026-11-03 候选 07 收口
```
