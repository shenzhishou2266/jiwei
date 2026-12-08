# 0057 — 时间线只对 goals.json 变化重载，并做去抖

> P0-3（时间线规模那一轮）。`data/DataChange` 的 `Watcher` 只回答"三个文件里有没有变"，
> 时间线订阅它之后，**计时落盘（sessions.json）与设置变更也会让整条时间线重排**；搜索每敲一个
> 字符也重建一次。20k 行时前者是每秒一次的无谓重排，后者是每字符 ~100ms。

## 决定

1. **`Watcher` 加一条带文件清单的信号**：`dataChangedPaths(const QVector<QString> &paths)`，
   与原来的 `dataChanged()` 同时发；既有订阅者一行不改。`notifyStale()`（换数据目录）把
   **全部被监视文件**作为清单发出去——只认 goals.json 的读者在那条路上也要重取。
2. **时间线只认 `m_context.goalsPath`**：`sessions.json`（计时落盘）与 `settings.json` 的
   tick 不再触发 `reload()`。数据目录切换走 `notifyStale()`，清单里含 goals.json，照旧重取。
3. **重载去抖 150ms**：连续 tick 合成一次；**窗口不可见时只记 `m_reloadPending`**，
   `showEvent` 再补跑（后台时间线不每秒重取）。直接写盘后的 `reload()`（保存/取消/编辑）
   路径不走这个定时器，行为不变。
4. **搜索去抖 200ms**：`textChanged` 只更新 `m_search` 并重启单次定时器；任何一次
   `rebuildList()` 都会消费掉挂起的搜索（那一轮读的就是当前 `m_search`）。
5. **判据进探针**：
   - `--debug-timeline-search`：快速连续输入 4 步（每步 20ms），报 `rebuilds=`；
   - `dumpGeometry` 末尾报 `reloadCount=` / `watcherReloads=` / `rebuildCount=`；
     `build/tools/test-timeline-reload.py` 只改 sessions.json → watcher 不涨，再改 goals.json →
     两者都涨。

## 后果（都量过）

- `test-timeline-search.py`：`typingSteps=4 debounceMs=200 rebuilds=1`（PASS）。
- `test-timeline-reload.py`：sessions.json 改动 `watcherReloads` 保持 0；goals.json 改动
  `0 -> 1`、`reloadCount 0 -> 1`（PASS）。
- `test-datachange-watch.py`（进程外改 goals.json → 开着的时间线自动刷新）仍 PASS；
  `test-timeline-filter-long` / `test-timeline-window` 等既有探针不受影响。
- 代价：外部写入 goals.json 后最多多等 150ms 上屏；隐藏窗口要等下次 show 才追上（这正是
  后台窗口不该白重排的取舍）。

## 不做的事

- **不把 `Watcher` 拆成三个信号**：一个清单参数已经够区分；拆三个会让三个文件的判据各长一处。
- **不让 `Settings` 也按路径过滤**：settings 的读取快照在任意数据文件变化时重读是既有行为
  （ADR-0008/0054 的量级），这一票只改时间线这一条重路径。
