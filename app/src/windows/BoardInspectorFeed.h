// 分析板右栏的**唯一一份**筛选/分组结果（ADR-0120）。
//
// 窗口每拍把「整份卡表 + 这一拍真正变了的卡 + 筛选条件」交进来：
//   - 条件没变、也没有卡变化 → 什么都不做；
//   - 只变了几张卡 → 只重算这几张，按文档序插回/移出对应角色组；
//   - 打开板 / 换模板 / 改搜索条件 → 整份扫一遍（一次，不是每个组各扫一遍）。
//
// 它只存**下标**（`BoardCard` 在 `m_document.cards` 里的位置）与可见性集合，
// 不复制卡表；右栏真正要为某个展开组挂行时才 `groupCards()` 取这一组的副本。
// 这样“什么都没变”的刷新不再复制 500 张卡、也不再按 5 个角色各扫 500 张。
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

struct BoardInspectorFilter
{
    QString search;
    /// 0 = 全部；非 0 只留这些角色的便签（引用卡随之隐藏）。
    BoardRoleMask roleMask = 0;

    bool operator==(const BoardInspectorFilter &other) const
    {
        return roleMask == other.roleMask && search == other.search;
    }
    bool operator!=(const BoardInspectorFilter &other) const { return !(*this == other); }
};

/// 画布那一侧的计数：右栏底部那行「显示 x / y」或「n 张卡 · m 条连线」。
struct BoardInspectorCounts
{
    int visibleCards = 0;
    int totalCards = 0;
    int links = 0;
};

class BoardInspectorFeed
{
public:
    /// 探针：这一轮扫了几张卡、复制了几张卡、建了几次内容。
    struct DebugStats
    {
        qint64 scanCards = 0;
        qint64 cardsCopied = 0;
        qint64 contentBuilds = 0;
        /// 可搜文本拼了几次 / 直接命中缓存几次（连续输入时第二键起应全是命中）。
        qint64 searchTextBuilds = 0;
        qint64 searchTextHits = 0;
    };

    void clear();

    /// 交进这一拍的事实。返回 true = 分组内容有变化，右栏需要重排标题/行。
    /// `full` = 整份重算（打开板、换模板、换数据目录）；筛选条件变了也会整份重算。
    bool update(const QVector<BoardCard> &cards, const BoardInspectorFilter &filter,
                const QSet<QString> &changedCardIds, bool full);

    bool initialized() const { return m_cards != nullptr; }
    const BoardInspectorFilter &filter() const { return m_filter; }
    const BoardInspectorCounts &counts() const { return m_counts; }
    bool cardVisible(const QString &id) const { return m_visibleIds.contains(id); }

    /// 某个角色组里命中的便签序号（文档序，升序）；不复制卡片。
    const QVector<int> &groupIndices(BoardCardRole role) const;
    int groupCount(BoardCardRole role) const { return groupIndices(role).size(); }
    /// 命中筛选的便签总数（右栏空态用，不再扫整份卡表）。
    int noteCount() const;
    bool groupDirty(BoardCardRole role) const;
    quint64 revision() const { return m_revision; }
    /// 右栏已经按脏标记重建过行；清掉，下一拍没有新变化就不再重排。
    void clearDirty() { m_dirtyMask = 0; }

    /// 真正要挂行时才取：只复制这一组的卡，不复制整份卡表。
    QVector<BoardCard> groupCards(BoardCardRole role) const;

    void debugResetStats();
    DebugStats debugStats() const;

private:
    static int roleIndex(BoardCardRole role);
    static quint32 roleBit(BoardCardRole role);
    bool rebuildAll(const QVector<BoardCard> &cards, const BoardInspectorFilter &filter);
    void updateOne(const QVector<BoardCard> &cards, int index);
    void removeIndex(int role, int index);
    void insertIndex(int role, int index);
    /// 每张卡的可搜文本（大小写折叠）只拼一次；卡的内容指纹变了才重建。
    QString searchTextFor(const BoardCard &card);

    const QVector<BoardCard> *m_cards = nullptr;
    BoardInspectorFilter m_filter;
    BoardInspectorCounts m_counts;
    QSet<QString> m_visibleIds;
    QHash<QString, int> m_indexById;
    QHash<QString, int> m_noteGroup; // 命中的便签 → 角色组
    /// 每张便签上一次进右栏的内容指纹：位置/几何变化不弄脏整组。
    QHash<QString, quint64> m_cardFingerprints;
    /// 可搜文本的大小写折叠缓存：按卡 id 存文本，指纹随卡的内容字段失效。
    QHash<QString, QString> m_searchTexts;
    QHash<QString, quint64> m_searchTextKeys;
    QVector<int> m_groups[5];
    quint32 m_dirtyMask = 0;
    quint64 m_revision = 0;
    DebugStats mutable m_debugStats;
};

} // namespace jiwei
