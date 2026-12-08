# 目标页排序：更新时间按"可见子树"取最大值（ADR-0029）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

用户报的是"给子目标新增一条时间线记录，顶层目标却没排到最前面"。查下来是**两个叠在一起的毛病**：
排序键只取顶层目标自己的 `UpdatedAt`；而 `UpdatedAt` 连"这个目标自己变了"都没补齐——
`change_status`（完成/失败/搁置/重新开始）只写时间线与状态历史，**一行都不碰它**，所以**顶层目标
自己点"完成"也不排到前面**，父目标更没机会被子目标带动。

现在（口径与理由见 [ADR-0029](../adr/0029-目标页排序按可见子树取最新更新时间.md)）：

- **更新时间那把键 = "自己 + 全部会显示出来的子孙"里最大的 `UpdatedAt`**，查询时算，
  `goals.json` 一个字节不改（所以历史顺序也立刻对）；
- **"可见"只由状态 tab 与搜索决定**：被滤掉的子孙不计入，**折叠收起不算被滤掉**（折叠是视图状态，
  不进核心）；
- **兄弟之间也按同一把键、同一个方向排**：两把键都是（创建时间此前刻意不排兄弟、保持存储顺序，
  那条不对称已取消——它让"创建时间 · 降序"下顶层是新→旧、子目标却是老→新，方向相反）；
- 写入侧只补一处：`change_status` 推 `updated_at`。父目标镜像与 `remove_entry` **刻意不补**；
- 详情窗保存**只在五个字段真的有变化时才推**（标题/描述/过程分析/结果反馈/类型）——**空保存不算
  一次更新**：既不推 `UpdatedAt`，也不落盘（不白写 goals.json、不触发 DataChange 让各窗口白刷
  一轮）。**只改类型仍然算变化**，类型是目标自己的内容。

```powershell
# 单元：可见子树取最大 / 兄弟排序 / 滤掉的子孙不计入 / 创建时间不对称（+ 状态流转推 UpdatedAt
# + 只改类型算变化、空保存不推）
cargo test --manifest-path rust/Cargo.toml -p jiwei-core

# 端到端：拿真实数据造"父旧子新"，截图上第一张卡片应当是那个父目标
python build\tools\make-goals-order-fixture.py
$env:APPDATA = "$PWD\build\tmp-order-fixture"
cmd /c "build\win-release\app\Release\jiwei.exe --page goals --expand-goals --grab-page build\shots\goals-order.png > build\shots\goals-order.txt 2>&1"

# 端到端：空保存不写盘（带正向对照——真的改名必须写，否则脚本自己假绿）
python build\tools\test-goals-noop-save.py
```

**为什么不能只看"测试全绿"**：改前那 8 条 `query` 测试**没有一条**能抓住这次改动（逐条核对过），
所以新用例用三个变异验证过会红（退回"只取顶层" / 整棵子树不管过滤 / 不穿不可见中间层）。另外
"兄弟也排"能不能在屏幕上看见，取决于 Qt 对**已在布局里**的控件再调 `addWidget` 会不会移到末尾
（ADR-0013 记过这个坑）——实测**会**，钉在 `RowHostTest::plainReAddOnLaidOutWidgetsMovesToEnd`。

**两条已知残留**（本次不动）：删掉子目标的一条时间线条目后父目标不动；给子目标记一笔计时不会往
父目标时间线写镜像。

## 目标页搜索：200ms 单次去抖，不做页内第二套过滤（[ADR-0066](../adr/0066-目标页搜索按键去抖不做页内第二套过滤.md)）

搜索框此前每个 `textChanged` 都整份读 `goals.json`、查一次、重排一遍——连打四个字符就是四次
整份解析。现在每个输入只更新 `m_search` 与清除按钮，并重启 `controls/SearchDebounce` 的
**200ms 单次表**（与时间线 `m_searchTimer` 同一口径），停手后才 `refresh()`；trim 后与上次
已应用词相同则连表都不挂。`refresh()` 开头统一 `cancelPending(m_search)`，所以 tab/排序/
数据变化/写入后的立即刷新不会在 200ms 后再补刷一遍（与 `TimelineWindow::rebuildList()` 停
`m_searchTimer` 同一条）。页面隐藏时到点只记脏，显示时由 `RefreshGate` 补一次。

**没有做页内过滤**：搜索语义（小写子串、命中链展开、状态 tab 的独立卡片、可见子树排序键）
住在 Rust 查询里，页内另写一套会漂移；ADR-0001/0054 也不允许为此常驻目标快照。去抖省的是
"同一个查询做 N 遍"，每个真正应用的搜索词仍是一次整份解析。`SearchDebounceTest` 用真定时器
钉住"4 次输入 → 1 次刷新、同词不重刷、立即刷新停表"。

## 目标查询一次建 id 索引：去重与父链查找不再平方回扫（[ADR-0067](../adr/0067-目标查询一次建索引去掉两处平方回扫.md)）

`query.rs` 过去有两处按 id 线性回扫整份节点表：`collect_nodes` 每收一个目标都用
`out.iter().any(...)` 去重；`all_tab_tops` / `status_tab_tops` 为每个匹配节点沿父链向上找祖先时
都用 `nodes.iter().find(...)`。n 个目标、匹配又多时，两处叠起来就是千万级 id 比较——而目标页
每次搜索/切 tab/数据变化都会走一次 `jiwei_goals_query`。

现在 `collect_nodes` 用一个借用 id 的 `HashSet<&str>` 去重（重复 id 仍整棵子树跳过，保留先遇到
的节点）；`query()` 一次建 `id → 下标` 的 `HashMap<&str, usize>`，两个 tab 的父链查找都改用它，
每上一级 O(1)。`displayed_ids` / `matching_ids` 与排序键表也改成借用 `&str`，少掉逐个可见 id 的
clone。排序键、显示名、搜索命中链、状态 tab 独立卡片与"隶属于"语义都不变，FFI/C++ 不跟着改。

```powershell
# 单元：重复 id 只留第一个节点及其子树 / 多层父链搜索 / 状态 tab 沿同状态祖先
cargo test --manifest-path rust/Cargo.toml -p jiwei-core
```

**残留**：每个匹配节点仍沿父链逐级走（每步 O(1)，全匹配的深树总步数仍是 O(n × 深度)）；
`build_children` 的 `subtree_matches` 在深层非匹配链上仍可能重复扫子树。当前目标树很浅，
这两条留给以后需要时再收敛，不在本轮扩大成重写查询。
