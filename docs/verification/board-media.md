# 分析板媒体验收

> 2026-10-29 的一次性验收记录，原样保留数字。特性叙事见
> [docs/features/attachments.md](../features/attachments.md)。

## 环境

| 项 | 值 |
| --- | --- |
| 被测程序 | `build/win-release/app/Release/jiwei.exe` |
| 系统 / 工具链 | Win11 / Qt 6.9.3 / MSVC 2022 |

## 场景与数字

| 场景 | 退出 / 耗时 | 内存 | 卡顿 |
| --- | --- | --- | --- |
| A0 20 张视频卡的分析板（纯缩略图，不播放） | exit=0 killed=0 elapsed=3546ms | peakPrivate=111.3MB | maxBlock=0.1ms@2022ms |
| A 20 张视频卡的分析板（播放） | exit=0 killed=0 elapsed=34014ms | peakWs=313.3MB peakPrivate=381.6MB | maxBlock=92.3ms@2134ms |
| B 时间线 10 条视频记录 | exit=0 killed=0 elapsed=2026ms | peakPrivate=71.5MB | maxBlock=0.0ms@0ms |
| C1 两窗：板内起播 → 关时间线（非 owner）→ 关板（owner） | exit=0 killed=0 elapsed=4473ms | — | maxBlock=10.7ms@2348ms |
| C2 反过来：时间线起播 → 关板（非 owner）→ 关时间线（owner） | exit=0 killed=0 elapsed=3363ms | — | maxBlock=13.9ms@2378ms |
| D 播放中切数据目录 | exit=0 killed=0 elapsed=3751ms | — | maxBlock=6.6ms@2150ms |
| E 删源与撤销 | exit=0 killed=0 elapsed=4356ms | — | maxBlock=10.4ms@2350ms |

A0 / A / B 的基线口径：

- A0：`baseline=54.6MB`、`eachCard=106.8MB`、`afterClose=82.7MB`
- A：`baseline private=54.6MB`、`open=110.8MB`；关板后（冷基线）增量 185.4MB——含一次性播放栈，不作为本场判据
- B：`videoPeak base=66.3MB peak=68.5MB gateWaits=0`

## 结论

```
RESULT: PASS
```
