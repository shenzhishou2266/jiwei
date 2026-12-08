# 0020 — settings.json 整包写回会丢掉未知字段，我们接受

## 背景

settings.json 是本应用的设置文件（`%APPDATA%\积微\settings.json`）。但"写一个字段"并不是
"改文件里的某一个值"，而是：

1. `storage::load_settings()` 把整个文件反序列化进 `AppSettings`——一个**没有 catch-all**
   （没有 `#[serde(flatten)] extra`）的普通 serde 结构体，`rename_all = "PascalCase"`，
   所以**文件里它不认识的键在这一步就被丢掉了**；
2. `SettingsHandle::update()` 把这次改动重放到"磁盘上的最新内容"上（这正是"单字段合并写"
   的实现，避免把别人后写的字段回退）；
3. `storage::save_settings()` 用 `serde_json::to_string_pretty(&AppSettings)` **整包写回**。

于是有一个固定事实：**任何 `AppSettings` 里没有对应字段的键，会在下一次设置写入时消失**——
不管它是手写的、较早版本写的，还是将来某个版本写的。提示音改造（ADR-0019）第一次让它有了
实际代价：新增的 `SoundSources` 只要被一次不认识它的写入整包覆盖就会丢掉。

## 决定

**接受**，与 ADR-0018 的 `MigratedLegacyTimelineKinds` 同等待遇：不认识的字段被忽略；
被抹掉后**回落默认值**。新增的共享字段必须自己扛得住"被抹掉"这件事。

认真考虑过、并且**不做**的三件事：

- **给 `AppSettings` 加 catch-all**（`#[serde(flatten)] extra: Map<String, Value>`）：
  能把手写或旧版本字段原样带回去，但救不了"当前结构体不认识的新字段"——序列化当前类型时
  照样丢。代价是"核心认识哪些字段"从此不可枚举（还会与 `default` / 反序列化容错那几条
  `de_::string` 之类的约定互相影响）。真要做，应该与"缩小 settings.json 的共享面"一起做。
- **把新字段放侧车文件**（如 `settings.qt.json`）：代价是多一个文件、多一条读写路径、
  多一个"哪个是真源"的问题，以及用户备份 / 迁移数据时容易漏掉一份。
- **把提示音设置整体挪出 settings.json**：同上，而且提示音本来就是"应用级设置"，
  放在设置文件里最自然（ADR-0018 也是这个理由把迁移标记放这里）。

## 什么时候该推翻它

- 出现"被抹掉会造成**数据损坏**、而不只是回落默认"的字段；
- 或者决定给设置文件加一个稳定的扩展区 / 独立的字段容器。

`MigratedLegacyTimelineKinds` 已经踩在这条边界上：被抹掉 = 迁移重跑一次，幂等、无害；
但"再抹一次"的代价随字段增多而上升，所以每加一个共享字段都该按上面那句自检一遍。

## 后果

- 提示音槽位的设置被一次不认识它的整包写入覆盖后会回落默认；设置页文案与 ADR-0019 都写明了
  这一点。
- 判据可复现于仓库内：`AppSettings` 里删掉任一字段，再走一次"改一个字段 → 写回"，
  磁盘上那个键就没了（`rust/crates/jiwei-core/src/storage.rs` 的 settings 往返测试一族）。
