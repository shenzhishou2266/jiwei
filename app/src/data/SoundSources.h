// **声音计划**：把"这份设置现在会响什么"收成一个 module（ADR-0025）。
//
// 这条链以前长这样：调用方自己读两处设置文本 → 调 `parseSoundSources()` → 再调
// `parseSoundFiles()`（**必须成对，漏一个就静默丢功能**）→ 把两个映射一起交给 `resolveSound()`，
// 再自己查 `factorySoundFile()`、自己 `QFileInfo::exists()`、自己调 `resolveTarget()`。
// 三个调用点（播放、试听、探针）各拼了一遍，探针那段甚至把同一份文本解析了三次。
//
// 现在只有一个问题："**这个槽位最终会响哪个文件**"，而答案是这里的 `target()`。
// 解析、身份与覆盖的合成、出厂文件名、存在性回落——全在这一个 module 的里面。
#pragma once

#include <QMap>
#include <QString>

#include <functional>

#include "data/SettingsText.h" // SoundSlot / SoundSource / SoundTarget / factorySoundFile

namespace jiwei
{

/// 一份设置"现在会响什么"的完整答案。
///
/// 不变式（构造时一次性建立，之后只读）：
/// - 解析只发生**一次**（`fromText` 里），调用方再也看不到"先 parse 哪个、再 parse 哪个"；
/// - 每个槽位的"身份 + 覆盖"在构造时定下：身份 = 计时槽当前选中的预设 / 状态槽的内置默认音；
/// - `fileExists` 也是构造的一部分——计划回答的是"**这一刻**会响什么"，播放、试听、探针
///   都是"现在就要"，没有谁需要"缓存的计划 + 后来的磁盘状态"。
class SoundSources
{
public:
    /// `soundSourcesText` 与 `timerPresetName` 就是 settings.json 里那两处设置文本；
    /// `fileExists` 收一个**裸文件名**，回答它是否落在音频目录里（磁盘事实由调用方注入，
    /// 所以这个 module 自己不碰文件系统，能被单测钉住）。
    static SoundSources fromText(const QString &soundSourcesText, const QString &timerPresetName,
                              std::function<bool(const QString &)> fileExists);

    /// 一个槽位最终会响哪个文件——**播放、试听、探针共用的唯一答案**。
    /// 覆盖的文件不在时，回落到"身份那个预设的出厂文件"（ADR-0024）。
    SoundTarget target(SoundSlot slot) const;

    /// 一个**预设名**（音效一 / 二 / 三）最终会响哪个文件。闹钟按预设名响，
    /// 必须与计时 / 状态槽共用同一套"映射 + 存在性回落"，不另拼一遍。
    SoundTarget targetForPreset(const QString &presetName) const;

    /// 用户为这个槽位写下的那一项（探针显示"写的值"；没写过 = `Kind::Default`）。
    SoundSource written(SoundSlot slot) const;

    /// 三个预设里这个被配成了哪个文件（空 = 没配 → 用出厂文件）。探针用它显示 `mapped=`。
    QString mappedFile(const QString &presetName) const;

private:
    SoundSources() = default;

    /// "身份（预设名）+ 覆盖文件" → 最终文件；槽位与预设名共用这一条回落。
    SoundTarget resolveIdentity(const QString &presetName, const QString &fileName) const;

    QMap<SoundSlot, SoundSource> m_written; ///< 槽位 → 写下的那一项
    QMap<QString, QString> m_mapped;        ///< 预设名 → 它被配成的文件
    QString m_timerPresetName;              ///< 计时槽预设名（**已归一**）
    std::function<bool(const QString &)> m_fileExists;
};

} // namespace jiwei
