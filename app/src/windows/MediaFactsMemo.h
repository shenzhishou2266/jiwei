// **媒体事实的会话内备忘**（架构审查候选 4）：同一个文件在一次会话里只读一次容器头。
//
// 与 `windows/ImageThumbnailMemo.h` / `windows/VideoThumbnailMemo.h` 是**一族的**：同一条约定
// ——不落盘、不跨次运行，只保证"同一个文件在一次会话里别读两遍"；**文件换了内容不重读**
// （按绝对路径记，这一版接受这个代价）。
//
// 它解决的是什么（票 04 的问题）："这一段语音有多长"过去住在**视图控件的构造里**
// （`VoicePlayerRow` 构造时 `media_facts::probeDurationMs`），而附件是行身份的一部分
// （ADR-0031），所以**附件一变那张卡就重建、这一段文件再读一遍**；点一次播放，模型又要
// 从头量一遍同一个文件。于是"每建一次行 + 每点一次播放"各读一次。这里把"这一段有多长"
// 收成一个**按绝对位置备忘**的媒体事实：行控件问它，把量到的那一份作为 `durationHintMs`
// 交给 `MediaPlayback`（见 `VoicePlayerRow.h`），两处都不再自己 probe。
//
// **它在哪一侧**：它只碰 `QFile`（读容器头那一步在 `MediaFacts.cpp`），**不吃 QtMultimedia
// 也不吃 QtGui**——所以它跟着 `MediaFacts` 一起住在 `jiwei_voice_playback` 这个静态库里
// （`MediaPlayback` 的纯口径也在那一层；见 app/CMakeLists.txt 里那一段）。这与
// `ImageThumbnailMemo`（要 QtGui 的 `QImageReader`，app 侧头文件）是同一件事的两面。
//
// **记账（ADR-0087）**：`m_facts` 也向 `MediaCaches` 那本总账借钱（路径 + 一条事实的保守
// 字节数），并且**条数有上限**（`kMaxPathEntries`）——两张表都不再是无界的。真实数据下
// 离上限很远，行为不变。
//
// **探针专用的按路径计数（`readsOf` / `bytesReadOf`）不在普通进程里常驻**：它们只在
// `probeAccounting()` 为真时挂（`ProbeRunner` 在探针进程里打开），而且再按
// `kMaxPerPathEntries` 封顶。`reads()` / `bytesRead()` 这两个总数任何进程都照旧精确——
// 探针字段的含义不变。
//
// **判据（探针的可断言数字）**：`reads()` / `readsOf(path)` / `bytesRead()` 是"真的读了几次、
// 读了多少字节"——与 `ImageThumbnailMemo::decodes()` 同一条思路（不是内部计数给内部看，
// 而是"这一层真的做了什么"）。验收要的就是"建 N 行 + 点一次播放之后，同一段音频只被读了
// 1 次"，以及"读入量与文件大小无关"（`bytesRead`）。`--debug-voice-player` 报它们。
#pragma once

#include "windows/MediaBudget.h"
#include "windows/MediaFacts.h"

#include <QHash>
#include <QList>
#include <QString>

#include <algorithm>

namespace jiwei
{
namespace media_facts
{

/// 这个进程要不要保留"每个路径读了几次 / 多少字节"这两张探针表。
///
/// 默认关：普通进程只留两个总数（`reads` / `bytesRead`），不为每个文件常驻一条记录。
/// `ProbeRunner` 在探针进程里打开；单测默认按探针那一档构造。
inline bool &probeAccountingFlag()
{
    static bool enabled = false;
    return enabled;
}

inline bool probeAccounting()
{
    return probeAccountingFlag();
}

inline void setProbeAccounting(bool enabled)
{
    probeAccountingFlag() = enabled;
}

class MediaFactsMemo
{
public:
    /// 事实表的条数硬上限（ADR-0087）：字节账本也记着它，但路径很短时 48 MB 能折算成
    /// 几十万条，所以另给一条条数上限。真实数据 57 个附件，离它还远。
    static constexpr qsizetype kMaxPathEntries = 4096;
    /// 探针按路径计数表的条数上限（即使开着探针也不让它无界；超出先丢最早的那条）。
    static constexpr qsizetype kMaxPerPathEntries = 512;

    /// `budget` 为空 = 自己一本 48 MB 的账（单测与独立使用者）；应用里由 `MediaCaches`
    /// 与图片、视频共用同一本（ADR-0087）。`probeAccounting` 默认开是为了单测直接测
    /// `readsOf` / `bytesReadOf`；应用侧显式传 `probeAccounting()`。
    explicit MediaFactsMemo(MediaBudget *budget = nullptr, bool probeAccounting = true)
        : m_ownBudget(MediaBudget::kDefaultMaxBytes)
        , m_facts(budget != nullptr ? budget : &m_ownBudget, kMaxPathEntries)
        , m_probeAccounting(probeAccounting)
    {
    }

    /// 取（必要时读一次容器头并记下）。**读不出来也记**（无效事实）：文件不在 / 坏文件这一档
    /// 代价只是 `--:--`，但它每建一次行都会再摸一次盘——记住它，与 `ImageThumbnailMemo` 的
    /// `m_sources`（失效尺寸也记）同一条。这一条的代价是**文件后来出现了也不再重读**——与
    /// "换了内容不重读"是同一条明确接受的取舍。
    Facts get(const QString &absolutePath)
    {
        if (absolutePath.isEmpty()) {
            return probeFacts(absolutePath); // 空路径没有"备忘"可言（也不会真读盘）
        }
        if (const Facts *cached = m_facts.object(absolutePath)) {
            return *cached;
        }
        qint64 bytes = 0;
        const Facts facts = probeFacts(absolutePath, &bytes);
        m_facts.insert(absolutePath, facts, entryCost(absolutePath));
        ++m_reads;
        m_bytesRead += bytes;
        if (m_probeAccounting) {
            accountRead(absolutePath, bytes);
        }
        return facts;
    }

    /// 时长（毫秒）——语音那一行与播放模型都只关心这一个数（`get` 的窄形态）。
    qint64 durationMs(const QString &absolutePath) { return get(absolutePath).durationMs; }

    /// 这一层**真的读了几次盘**（跨所有文件；同一个文件第二次问就是命中了）。
    int reads() const { return m_reads; }
    /// **这个文件**被真读了几次（验收要的"同一段音频 = 1"）。备忘命中时不再计数。
    /// 普通进程（`probeAccounting()` 为假）不挂这张表，因此返回 0；总数 `reads()` 不受影响。
    int readsOf(const QString &absolutePath) const { return m_readsByPath.value(absolutePath, 0); }
    /// 备忘里此刻有几条（按**路径**计；`--debug-timeline-mem` 报它）。
    qsizetype entryCount() const { return m_facts.size(); }
    /// 这份备忘在总账上占了多少字节（路径 + 事实的保守估计；`MediaCaches::usedBytes()`
    /// 把它与图片、视频加在一起）。
    qsizetype usedBytes() const { return m_facts.totalCost(); }
    /// 真读了多少字节（跨所有文件）——"不整段读"的判据（见 `MediaFacts.h` 的 `kProbeHeadBytes`）。
    qint64 bytesRead() const { return m_bytesRead; }
    /// **这个文件**被真读了多少字节（大音频那一档用它证明"与文件大小无关"）。
    /// 普通进程返回 0（原因同 `readsOf`）。
    qint64 bytesReadOf(const QString &absolutePath) const
    {
        return m_bytesByPath.value(absolutePath, 0);
    }

private:
    /// 一条事实在总账上的保守开销：QString（UTF-16）+ QHash 节点 + Facts 本体。
    static qsizetype entryCost(const QString &absolutePath)
    {
        return std::max<qsizetype>(1, qsizetype(64 + sizeof(Facts) + absolutePath.size() * 2));
    }

    /// 探针那张按路径的账：开表时记一条，关表时什么都不做（总数仍在 `reads()` / `bytesRead()`）。
    /// 条数封顶，超出先丢最早的那条——"同一段音频 = 1 次"在真实规模下不受影响。
    void accountRead(const QString &absolutePath, qint64 bytes)
    {
        if (!m_readsByPath.contains(absolutePath)) {
            if (m_readOrder.size() >= kMaxPerPathEntries) {
                const QString oldest = m_readOrder.takeFirst();
                m_readsByPath.remove(oldest);
                m_bytesByPath.remove(oldest);
            }
            m_readOrder.append(absolutePath);
            m_readsByPath.insert(absolutePath, 0);
            m_bytesByPath.insert(absolutePath, 0);
        }
        m_readsByPath[absolutePath] = m_readsByPath.value(absolutePath) + 1;
        m_bytesByPath[absolutePath] = m_bytesByPath.value(absolutePath) + bytes;
    }

    /// 没有外部账本时自己的那一本（应用里传进来，三份备忘共用）。
    /// 声明在 `m_facts` 之前：它要先构造，指针才有意义。
    MediaBudget m_ownBudget;
    /// 绝对路径 → 容器头读出来的事实（含"读不出来"那一档）。**按字节记账 + 条数上限**。
    BudgetedLruCache<Facts> m_facts;
    bool m_probeAccounting = true;
    /// 每个路径真读了几次（备忘命中不计；只在探针进程里挂）。
    QHash<QString, int> m_readsByPath;
    /// 每个路径真读了多少字节（同上）。
    QHash<QString, qint64> m_bytesByPath;
    /// 按路径计数表的淘汰顺序（front = 最早进来，超出上限先丢它）。
    QList<QString> m_readOrder;
    int m_reads = 0;
    qint64 m_bytesRead = 0;
};

} // namespace media_facts
} // namespace jiwei
