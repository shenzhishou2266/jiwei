#include "windows/TimelineRows.h"

#include "jiwei_ffi.h"
#include "windows/AttachmentDisplay.h" // attachmentFileName：搜索匹配的就是卡片上写的那个名字

#include <QDateTime>
#include <QElapsedTimer>
#include <QTime>

#include <algorithm>
#include <utility>

namespace jiwei
{
namespace
{
/// 探针状态（只由 `timeline_search_probe::reset()/take()` 打开和读取；生产路径一直关着）。
constexpr quint64 kProbeFnvBasis = 14695981039346656037ULL;
constexpr quint64 kProbeFnvPrime = 1099511628211ULL;

struct SearchProbeState
{
    bool active = false;
    qint64 matchNs = 0;
    int calls = 0;
    int scans = 0;
    int hits = 0;
    int lowerBuilds = 0;
    quint64 hitDigest = kProbeFnvBasis;
};
SearchProbeState g_searchProbe;
} // namespace

namespace timeline_search_probe
{
void reset()
{
    g_searchProbe = SearchProbeState{};
    g_searchProbe.active = true;
}

Snapshot take()
{
    Snapshot snapshot;
    snapshot.matchNs = g_searchProbe.matchNs;
    snapshot.calls = g_searchProbe.calls;
    snapshot.scans = g_searchProbe.scans;
    snapshot.hits = g_searchProbe.hits;
    snapshot.lowerBuilds = g_searchProbe.lowerBuilds;
    snapshot.hitDigest = g_searchProbe.hitDigest;
    g_searchProbe.active = false;
    return snapshot;
}
} // namespace timeline_search_probe

AttachmentSource attachmentSourceOf(const QString &path)
{
    // 判据（含"判不准按引用"那条）在核心，这里不写第二份：判错的后果不对称——猜成引用最多
    // 留个孤儿文件，猜成自产会去删用户自己的文件（ADR-0032）。
    const QByteArray utf8 = path.toUtf8();
    return jiwei_attachment_is_self_produced(utf8.constData()) != 0 ? AttachmentSource::SelfProduced
                                                                    : AttachmentSource::Referenced;
}

bool attachmentPathIsAbsolute(const QString &path)
{
    // 与来源同理：形状的判据也在核心（`attachments::is_absolute_shape`）。它决定"附件的真实
    // 位置"怎么拼（绝对原样 / 相对拼数据目录），而它与来源**不是同一个问题**——见头文件说明。
    const QByteArray utf8 = path.toUtf8();
    return jiwei_attachment_is_absolute_path(utf8.constData()) != 0;
}

namespace
{
/// 把筛选用的日期区间折成秒。返回 (startSec, endSec)，0 表示该端不限。
///
/// 保留原实现的语义：起止各自独立、都能为空；`endSec` 取"结束日当天 23:59:59"，
/// 即结束日整天都算在区间内。
std::pair<qint64, qint64> dateBounds(const TimelineFilter &filter)
{
    const qint64 startSec =
        filter.startDate.isValid() ? QDateTime(filter.startDate, QTime(0, 0)).toSecsSinceEpoch() : 0;
    const qint64 endSec = filter.endDate.isValid()
                              ? QDateTime(filter.endDate.addDays(1), QTime(0, 0)).toSecsSinceEpoch() - 1
                              : 0;
    return {startSec, endSec};
}

/// 这一行命中搜索吗：**内容**子串 **或** 任一附件的**文件名**子串（票 11 / 规格第 21 条）。
///
/// 匹配的是**名字**，不是整条路径（`attachment_display::attachmentFileName` 就是那份口径，
/// 也是卡片上写着的那几个字的来源）：挂着 `D:/工作/报告.docx` 的那条该被"报告"命中，
/// **不该**被"工作"命中——目录名不是用户挂着的那样东西的名字，拿它去命中会"搜一个目录名捞出一
/// 大片"。
///
/// 与卡片上写的名字（`attachmentDisplayName`）只在**"拿不到名字"那一档**不同：那时卡片退回写
/// 整条路径，而这里**不**拿整条路径去比（空名字命中任何非空搜索词都是误命中）。
///
/// **一行只判一次、只收一次**：附件多、名字重复（甚至同一个名字挂了两遍）都只让这一行走出去一次
/// ——结果里的单位是"一条记录"，不是"一个命中的附件"。
///
/// 匹配分两步（架构审查候选 07）：
///   1. 搜索词非空时，先看**按行缓存的 lowercase**（`TimelineRow::contentLower` /
///      `attachmentNamesLower`）：没有就为这一行 `toLower()` 一次并留下，之后同一行复用；
///   2. 在缓存的小写正文 / 小写文件名上做**大小写敏感**的 `contains`。
///
/// 两边都是 `toLower()` 的产物，所以与改前 `toLower().contains(toLower())` 的口径**逐字一致**
/// （包括 Unicode 的折叠规则）；区别只是小写副本**每行只造一次**，不再每轮搜索为每行正文 /
/// 每个附件名重新分配。第一次搜索的成本与改前持平（那一遍本来就要 `toLower()`），第二拍起
/// 不再有 O(正文总长) 的临时拷贝。
///
/// `searchLower` 是搜索词 `toLower()` 的结果（调用方每轮算一次）；调用方仍只在搜索词非空时
/// 问这一句（空搜索 = 不筛选）。
bool rowMatchesSearch(const TimelineRow &row, const QString &searchLower)
{
    if (row.contentLower.isNull() && !row.content.isEmpty()) {
        row.contentLower = row.content.toLower();
        if (g_searchProbe.active) {
            ++g_searchProbe.lowerBuilds;
        }
    }
    if (row.contentLower.contains(searchLower)) {
        return true;
    }
    if (row.attachmentNamesLower.size() != row.attachments.size()) {
        row.attachmentNamesLower.clear();
        row.attachmentNamesLower.reserve(row.attachments.size());
        for (const TimelineAttachment &attachment : row.attachments) {
            row.attachmentNamesLower.append(
                attachment_display::attachmentFileName(attachment.path).toLower());
        }
        if (g_searchProbe.active) {
            g_searchProbe.lowerBuilds += int(row.attachments.size());
        }
    }
    for (const QString &nameLower : std::as_const(row.attachmentNamesLower)) {
        if (nameLower.contains(searchLower)) {
            return true;
        }
    }
    return false;
}

/// 判据本体（分类 / 搜索 / 日期）。`visibleTimelineRows()` 会先算好搜索词的小写与日期边界，
/// 避免逐行重算（20k 行时那两次 `QDateTime` 构造是白花的）；单行查询走下面的公开入口。
bool rowMatchesFilter(const TimelineRow &row, int type, const QString &search,
                      const QString &searchLower, qint64 startSec, qint64 endSec)
{
    if (type != kAllKinds && row.type != type) {
        return false;
    }
    if (!search.isEmpty() && !rowMatchesSearch(row, searchLower)) {
        return false;
    }
    if (startSec > 0 && row.timestamp < startSec) {
        return false;
    }
    if (endSec > 0 && row.timestamp > endSec) {
        return false;
    }
    return true;
}
} // namespace

bool timelineRowMatchesFilter(const TimelineRow &row, const TimelineFilter &filter)
{
    const auto [startSec, endSec] = dateBounds(filter);
    return rowMatchesFilter(row, filter.type, filter.search, filter.search.toLower(), startSec,
                            endSec);
}

QList<int> visibleTimelineIndexes(const QList<TimelineRow> &rows, const TimelineFilter &filter)
{
    const QString searchLower = filter.search.toLower();
    const auto [startSec, endSec] = dateBounds(filter);

    QList<int> visible;
    visible.reserve(rows.size());
    QElapsedTimer probeTimer;
    if (g_searchProbe.active) {
        probeTimer.start();
    }
    for (int i = 0; i < rows.size(); ++i) {
        if (rowMatchesFilter(rows.at(i), filter.type, filter.search, searchLower, startSec, endSec)) {
            visible.append(i);
        }
    }
    if (g_searchProbe.active) {
        const qint64 matchNs = probeTimer.nsecsElapsed();
        ++g_searchProbe.calls;
        g_searchProbe.matchNs += matchNs;
        g_searchProbe.scans += int(rows.size());
        g_searchProbe.hits += int(visible.size());
        quint64 digest = g_searchProbe.hitDigest;
        for (int index : std::as_const(visible)) {
            digest ^= quint64(quint32(index));
            digest *= kProbeFnvPrime;
        }
        g_searchProbe.hitDigest = digest;
    }

    // 只排下标：比较器仍读原始行，所以排序口径（时间戳 + 同一时间戳保持输入顺序）与
    // 直接排整行逐字相同；移动的是 int，不是带着正文/附件的 `TimelineRow`。
    std::stable_sort(visible.begin(), visible.end(),
                     [&rows, descending = filter.descending](int a, int b) {
                         return descending ? rows.at(a).timestamp > rows.at(b).timestamp
                                           : rows.at(a).timestamp < rows.at(b).timestamp;
                     });
    return visible;
}

QList<TimelineRow> visibleTimelineRows(const QList<TimelineRow> &rows, const TimelineFilter &filter)
{
    const QList<int> indexes = visibleTimelineIndexes(rows, filter);
    QList<TimelineRow> visible;
    visible.reserve(indexes.size());
    for (int index : indexes) {
        visible.append(rows.at(index));
    }
    return visible;
}

} // namespace jiwei
