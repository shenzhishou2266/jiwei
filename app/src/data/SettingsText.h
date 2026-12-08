// settings.json 里**文本字段**的编解码与提示音的词表：白噪音状态、提示音名，以及提示音槽位的
// 词汇与常量（槽位名、三个预设名、内置默认音、预设 → 出厂文件那张表）。
//
// 这些口径此前各有两份（`SettingsPage` 与 `AudioService` 各写一遍），而且**语义还不同**：
// 设置页按行遍历、与自己的瓦片名对照；AudioService 按自己的定义遍历。默认值也是各写一份
// （设置页 `50`、AudioService 兜底 `音效一`）。加一个白噪音就要同时改两处解析、三处默认。
//
// 现在两边都读同一个值对象：`parseWhiteNoiseStates()` 给一行 `名称,启用,音量` → 结构化项
// （查不到的行给默认音量），`whiteNoiseStatesToText()` 反向拼回去。UI 只负责把值落到控件上。
//
// 提示音一侧（ADR-0019 / ADR-0021）：这个文件只提供**词汇与常量**——槽位、写下的那一项、
// 三个预设的名字、槽位的内置默认音、预设到出厂文件的表、以及"能不能播"的判据。
// "一份设置现在会响什么"由 `data/SoundSources` 那个 module 回答（ADR-0025）。
// 注意 `SoundSources` 字段是**用户手写、程序只读**的：界面不显示也不改写它（ADR-0021）。
#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include "data/GoalStatusAction.h"

namespace jiwei
{

/// 一个白噪音的持久化状态（对应 `settings.json` 里的一行 `名称,启用,音量`）。
struct WhiteNoiseState
{
    QString name;
    bool enabled = false;
    int volume = 50; // 缺省音量（"名称,启用" 两段、或该名称没出现过时用）
};

/// 解析白噪音状态文本：每行 `名称,启用,音量`（`\n` 连接，空行忽略）。
///
/// 容错与旧实现一致：段数不足 3 的行忽略；`启用` 只认字面量 `true`；`音量` 解析失败当 0
/// ——注意这些**不是**"随便定的"，是原先两份实现共有的行为，别在重构里顺手"改好"。
QVector<WhiteNoiseState> parseWhiteNoiseStates(const QString &text);

/// 反向拼回 `名称,启用,音量` 行（`\n` 连接，末尾不带换行）。空名称的项被跳过。
QString whiteNoiseStatesToText(const QVector<WhiteNoiseState> &states);

/// 按名字取状态；没有该名字时返回 `{name, false, 默认音量}`。
WhiteNoiseState whiteNoiseStateFor(const QVector<WhiteNoiseState> &states, const QString &name);

// ---- 提示音槽位（ADR-0019 / ADR-0021）----

/// 提示音落在哪件事上。**这是磁盘契约**（`SoundSources` 字段里的槽位名），别改已有的。
enum class SoundSlot
{
    Timer,      ///< 番茄钟 / 倒计时自然完成。**不参与 `SoundSources`**（只由预设名决定）
    Complete,   ///< 状态变更"完成" **与** 重复目标的"完成一次"
    Fail,       ///< 状态变更"失败"
    Pending,    ///< 状态变更"搁置"
    Reactivate, ///< 状态变更"重新开始"
};

/// 全部槽位，固定顺序（解析与测试按它遍历）。
QVector<SoundSlot> allSoundSlots();

/// 槽位在 `SoundSources` 里的名字（ASCII，避免编码问题）。**改了就等于丢用户的设置。**
///
/// **计时槽没有名字**（返回空串）：它不参与这个字段——手写的 `timer,…` 行会与界面显示不符
/// （界面勾着音效二、点了也不会清掉它），所以从解析那一层就不认它（ADR-0021 第 3 节）。
QString soundSlotKey(SoundSlot slot);

/// 磁盘上的名字 → 槽位；不认识的名字返回 false（别的版本写的槽位、以及没有名字的计时槽，
/// 都不该让这一版读错）。
bool soundSlotFromKey(const QString &key, SoundSlot &out);

/// 状态变更的**动作号** → 提示音槽位。不认识的动作号返回 false（调用方据此不响，而不是猜一个音）。
///
/// 这是"目标怎么变"（`GoalStatusAction`）与"响哪个声音"（`SoundSlot`）之间**唯一**的映射：
/// 两个枚举刻意不合并——以后加一个不发声的动作，不该动声音枚举（ADR-0026）。
bool soundSlotForStatusAction(GoalStatusAction action, SoundSlot &out);

/// 一个**状态槽**当前用哪个声音（对应 `SoundSources` 里的一项）。
///
/// **用户手写、程序只读**：核心只解析它，界面既不显示、也不改写它（ADR-0021）。
struct SoundSource
{
    enum class Kind
    {
        Default, ///< 用该槽的**内置默认音**（缺项，或写了 `default`）
        None,    ///< 明确无声音（只认 `none` 一个词，见 ADR-0022）
        File,    ///< 用 `Resources/audio` 下的某个文件（`fileName` 是**裸文件名**）
    };

    Kind kind = Kind::Default;
    /// 仅 `Kind::File` 有意义：`Resources/audio` 下的**裸文件名**（不含任何路径）。
    QString fileName;
};

/// 是不是一个"能播的文件名"（ADR-0022）：**裸文件名** + 扩展名在白名单里。
///
/// 特意不接受任何路径：带 `/`、`\`、`:` 的一律当没写过——`SoundSources` 是个手写字段，
/// 允许它引出安装目录没有任何好处，而不允许则让整个 `Resources/audio` 可以整体搬走。
bool isPlayableSoundFileName(const QString &name);

/// 槽位的**内置默认音**：音频表里的名字。空串 = 该槽默认无声音。
///
/// 计时 = 预设"音效一"、完成 = **"音效四"**（`achievement.aac`，就是改动前那处硬编码）、
/// 失败/搁置/重新开始 = 无。注意完成槽的默认音**不是**可选项：
/// "音效四"因此既不在 `notificationSoundNames()` 里、也不在界面上（ADR-0021）。
QString builtInSoundName(SoundSlot slot);

/// 提示音**预设**候选名（计时槽可以挑的那三个，也是 `SoundSources` 里作为键的那三个）。
///
/// 只有三条：`音效四` 被排除在外——它降级成了完成槽的内置默认音（ADR-0019），
/// 不再是用户可选的预设；但它仍在 `factorySoundFile()` 那张表里，
/// 所以"删一个预设"不等于"删一个音"。
QStringList notificationSoundNames();

/// **预设名 → 出厂文件名**（`Resources/audio` 下的裸文件名）。
///
/// 表里是四条：`音效一→intro-01.aac`、`音效二→old-church-bell.aac`、
/// `音效三→achievement_s.aac`、`音效四→achievement.aac`。
///
/// 这张表以前住在 `AudioService` 里（一个只编进 WIN32 exe、测试碰不到的 TU），于是
/// "这个预设是哪个文件"这条知识**测试不到、探针只能手搓类型假值来问**（架构复盘候选 1/3）。
/// 它现在和「预设叫什么名字」（`notificationSoundNames()`）、「槽位的默认是哪个预设」
/// （`builtInSoundName()`）住在一起——文件只是同一份知识的另一半。
///
/// 不认识的名字 → 返回 `音效一` 的文件：唯一的"宁可响也别哑"兜底。
/// （实际上到不了这里：身份要么来自 `normalizedSoundPresetName()`，要么来自 `builtInSoundName()`，
/// 两者都只会给出表里那四个名字之一。）
QString factorySoundFile(const QString &presetName);

/// 计时槽预设名的兜底：设置里为空、或读到不在候选里的名字时用它。
QString defaultNotificationSoundName();

/// 设定里的预设名 → 归一后的预设名（不在候选里就回落默认）。界面与播放共用。
QString normalizedSoundPresetName(const QString &raw);

/// 一个槽位的声音 = **身份**（哪个预设）+ **可选覆盖**（用户配的文件）——这两件事由
/// `data/SoundSources` 合成（ADR-0024/0025）。
///
/// **一个槽位最终会响哪个文件**——播放、试听、探针共用的答案类型。
///
/// 它由 `data/SoundSources` 那个 module 给出（ADR-0025）：那里把"设置文本 + 磁盘事实"合成为
/// 每个槽位的结论，调用方只管拿这个值去拼路径、去播。
struct SoundTarget
{
    /// `Resources/audio` 下的**裸文件名**；空 = 不响。
    QString fileName;
    /// 这个声音的身份（用来解释"为什么是它"；探针会打印）。
    QString presetName;

    bool isSilent() const { return fileName.isEmpty(); }
};

/// 音量夹到 0..100（核心与界面都要求这个范围；此前 `qBound(0,v,100)` 散在三处）。
int clampVolume(int volume);

} // namespace jiwei
