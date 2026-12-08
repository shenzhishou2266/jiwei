// 附件的**文件事实**：这一刻它在不在、有多大（架构审查候选 05）。
//
// 为什么要把这两样收成一个值：两者来自**同一次**量盘（Windows 上一次
// `GetFileAttributesEx` 就同时回答存在性与大小），而"这一行该画什么"只需要读这份事实。
// 从前 `AttachmentFileRow` 自己在构造函数里 `new QFileInfo` 再问一遍 exists + size——
// 那一下**绕开**了 ADR-0052 的一轮事实表（`TimelineWindow::m_fileFactsRound`），
// 于是"同一轮同一附件只 stat 一次"这句话在附件行上不成立。
//
// 本文件是事实的**值**与**唯一那次量法**。判定与呈现仍是纯口径：
//   - `attachment_display::fileSizeText` 把 `size` 写成 `1.0 KB` / `--`；
//   - `missing_attachment` 只读 `exists`。
//
// **谁量**：
//   - 时间线窗口：一轮 `updateRowWindow()` 里第一次问到时量一次，收进本轮表
//     （ADR-0052 的作用域**不变**：出轮即清，不是会话缓存）；
//   - 分析板：`refreshFromSources()` 开一轮，来源卡、时长文案与媒体运行时共用同一份
//     （架构审查 07；卡片与缩略图读模型里的 `sourceState`，不再各自 stat）；
//   - 编辑卡 / 待存预览里那些**还没有一轮事实**的待存项：`AttachmentAreaView` 在
//     建行之前显式量一次再传进去——行控件自己**不再碰盘**。
#pragma once

#include <QFileInfo>
#include <QHash>
#include <QString>
#include <QtGlobal>

namespace jiwei
{
namespace attachment_file_facts
{

/// 一个附件指向的文件在这一刻的事实。**目录**也会 exists=true（由挂载那一侧拦下，
/// 不是这一层的判据）；量不到大小时 `size = -1`，呈现成 `--`（不是 `0 B`）。
struct Facts
{
    bool exists = false;
    qint64 size = -1;
};

/// 文件不在 / 没量到。
inline Facts missing()
{
    return Facts{};
}

/// 文件在、大小已知（测试与调用方已经量过时用）。
inline Facts present(qint64 size)
{
    return Facts{true, size};
}

/// 量一次盘：存在性与大小来自**同一个** `QFileInfo`（Windows 上一次文件属性查询）。
/// 这是本模块唯一碰磁盘的地方；行控件与纯口径都不该再写第二份。
inline Facts measure(const QString &absolutePath)
{
    const QFileInfo info(absolutePath);
    Facts facts;
    facts.exists = info.exists();
    // 不存在的文件没有"大小"这回事：写 -1 而不是 0，`fileSizeText` 才会写 `--`
    // （0 B 是"文件真的是空的"，与"根本没量到"是两件事）。
    facts.size = facts.exists ? info.size() : -1;
    return facts;
}

/// 一轮的**事实表**（ADR-0052）：同一轮里同一个绝对位置只量一次，出轮即清。
///
/// 时间线先有这张表；分析板刷新（架构审查 07）也走它——来源卡、时长文案、
/// 媒体运行时与卡片缩略图因此读的是**同一份**"文件在不在"，不再各写一次
/// `QFileInfo::exists`。`get()` 在轮外仍可用：它退化成"量一次、不缓存"，
/// 调用方不必区分"这一拍有没有开轮"。
class RoundFacts
{
public:
    /// 开一轮：清掉上一轮，之后 `get()` 命中同路径不再量盘。
    void begin()
    {
        m_facts.clear();
        m_active = true;
    }

    /// 关一轮：出轮即清（不是会话缓存）。
    void end()
    {
        m_active = false;
        m_facts.clear();
    }

    bool active() const { return m_active; }

    /// 这一轮的事实；`measured` 回报这一次是否真的量了盘（探针计数用）。
    Facts get(const QString &absolutePath, bool *measured = nullptr) const
    {
        if (measured != nullptr) {
            *measured = false;
        }
        if (m_active) {
            const auto cached = m_facts.constFind(absolutePath);
            if (cached != m_facts.constEnd()) {
                return cached.value();
            }
        }
        const Facts facts = measure(absolutePath);
        if (measured != nullptr) {
            *measured = true;
        }
        if (m_active) {
            m_facts.insert(absolutePath, facts);
        }
        return facts;
    }

    /// RAII 开轮/关轮：作用域退出时一定 `end()`（异常/提前 return 都不漏）。
    class Scope
    {
    public:
        explicit Scope(RoundFacts &round)
            : m_round(round)
        {
            m_round.begin();
        }
        ~Scope() { m_round.end(); }
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;

    private:
        RoundFacts &m_round;
    };

private:
    mutable QHash<QString, Facts> m_facts;
    bool m_active = false;
};

} // namespace attachment_file_facts
} // namespace jiwei
