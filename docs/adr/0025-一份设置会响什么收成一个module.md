# 0025 — 「一份设置现在会响什么」收成一个 module：`data/SoundSources`

## 背景

ADR-0024 修掉"回落目标错了"那个缺陷时，顺手把出厂文件名表搬进了纯层、让试听与真播同源。
但**那条链本身还是散的**——架构复盘（提示音子系统）候选 1 测出来的形状：

回答"这个槽位最终会响哪个文件"，调用方必须自己知道一串函数与顺序：

```
读两处设置文本 → parseSoundSources() → parseSoundFiles()（**必须成对，漏一个就静默丢功能**）
→ resolveSound(slot, sources, presetFiles, presetName) → factorySoundFile() → QFileInfo::exists()
→ resolveTarget()
```

三个调用点各拼一遍，探针那段甚至把**同一份文本解析了三次**（两个手调 + `resolveAllSounds` 内部两次），
而它之所以只能自己拼、还手搓 `ResolvedSound{name, QString()}` 这种假值来提问，正因为这条链的
interface 上没有"这个预设是哪个文件"这一问。

## 决定

### 1. 一个 module 回答一个问题：`data/SoundSources`

```cpp
const SoundSources sounds = SoundSources::fromText(soundSourcesText, timerPresetName, fileExists);
const SoundTarget target = sounds.target(slot);     // 播放、试听、探针共用的唯一答案
```

- **解析只发生一次**（`fromText` 里）：调用方再也看不到"先 parse 哪个、再 parse 哪个"，
  "必须成对调用"这类 bug 从根上不可能再犯。
- **`fileExists` 也是构造的一部分**：计划回答的是"**这一刻**会响什么"，而播放、试听、探针
  都是"现在就要"，没有谁需要"缓存的计划 + 后来的磁盘状态"。于是查询干净到零参数。
- 另外两个查询只为**探针**存在：`written(slot)`（用户写下的那一项）与 `mappedFile(preset)`
  （预设被配成了哪个文件）。interface 一共一个构造 + 三个查询。

### 2. 名字用 `SoundSources`（「声音来源」）

- 它就是 CONTEXT 里的术语：字段里住的正是"声音的来源"——槽位的来源（`complete,aaa.mp3`）
  与预设的来源（`音效一,my-bell.aac`）。
- 与已有的单数类型 `SoundSource`（一个来源项）天然成对。
- 与 settings.json 的字段名同词，正是本仓已有的模式：`Settings`（模块）/ `AppSettings`（值）/
  `settings.json`（文件）——**同一个概念的不同形态用同一个词**，而不是给每种形态起新名。
- 否决过 `SoundPlan`（机制名，不是领域词——用户直接指出"感觉怪"）、`NotificationSounds`
  （与 `NotificationSoundName` / `notificationSoundNames()` 同一前缀，三兄弟容易混）、
  `SlotSounds`（像容器，而且没盖住预设那一半）。

### 3. 旧 interface 全部退休

从 `SettingsText.{h,cpp}` 消失（不再是 module 的 interface）：`parseSoundSources()`、
`parseSoundFiles()`、`resolveSound()`、`resolveAllSounds()`、`resolveTarget()`、`ResolvedSound`。
它们变成 `SoundSources.cpp` 里匿名命名空间的实现细节（`parseSlots` / `parsePresetFiles` /
`identityFor`）——**深 module 可以内部由小件组成**，只是它们不构成 interface。

留在 `SettingsText` 的是**词汇与常量**（它们不是计划的一部分，而是计划的输入）：
`SoundSlot` / `allSoundSlots()` / `soundSlotKey/FromKey/ForStatusAction` / `SoundSource` /
`SoundTarget` / `isPlayableSoundFileName()` / `builtInSoundName()` / `notificationSoundNames()` /
`factorySoundFile()` / `normalizedSoundPresetName()` / `defaultNotificationSoundName()`。

### 4. 测试面跟着 interface 走

`SettingsTest` 里那些解析/合成用例改成**问这个 module**（`soundsWith(...)` 建一个"文件都在"的
实例，然后 `written()` / `target()`），删掉一条已经变成同义反复的
`previewAndPlaybackShareOneAnswer`（试听与真播现在是**同一个 module 的同一个方法**，
不是"两次调用结果恰好相同"）。测试与调用方从此走同一道缝。

## 考虑过的其他做法

- **保持函数式**（每个函数自己解析）：调用方仍得知道顺序，探针继续解析三遍。这正是要收掉的东西。
- **每次查询传 `fileExists`**：计划保持"纯数据"，但每个调用点都要自己把磁盘事实传进去——
  "注入点越多、分叉机会越多"，而分叉正是 ADR-0024 修掉的那个缺陷。
- **只收"最终答案"，解析仍公开**：两条路都在，随时可以漂移回"调用方自己拼"。
- **放进 `SettingsText`**：那个文件已经背了"三个文本字段的编解码 + 出厂资产表"，
  再加"从设置到播放的答案"就是两件事同屋。拆开后 `SettingsText` 只提供词汇与常量。
- **`SoundPlan`**：见第 2 节。

## 后果

- `AudioService::targetFor()` 变成"读两处文本 → 建一个 `SoundSources` → 问一个槽位"；
  它自己不再碰 `parse*` / `resolve*`。
- 探针那段从"三次解析 + 手搓假值"变成"建一次、问到底"。
- 响应式：每次响铃仍会新建一个 `SoundSources`（解析一次、必要时一次 `QFileInfo::exists`）。
  这点开销与"一次响铃"相比可忽略，换来的是"调用方不可能拼错顺序"。
- `SoundTarget` 留在 `SettingsText.h`（它是"声音"这套词汇里的值类型），由 `SoundSources` 给出。
