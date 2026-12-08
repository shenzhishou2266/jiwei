// 分析板来源栏的模型（ADR-0103）：只回答「第 i 行是什么」，不建任何行控件。
//
// 时间线 / 附件 / 子目标三个 tab 都收在这里：`setSources` 一次建三份下标表，
// `setTab` 只换一份，`setSearch` 只重算过滤后的下标；标题/元信息等到 `data()`
// 被问到时才算——QListView 只会问视口里那几行。
//
// 它不碰 Widgets、不读磁盘；`QTEST_APPLESS` 可直接测。
#pragma once

#include <QAbstractListModel>
#include <QSet>
#include <QString>
#include <QVector>

#include "data/GoalRepository.h"
#include "pages/goalrow.h"
#include "windows/BoardSource.h"

namespace jiwei
{

class BoardSourceModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role
    {
        TitleRole = Qt::UserRole + 1,
        MetaRole,
        OnBoardRole,
    };

    enum Tab
    {
        TimelineTab = 0,
        AttachmentTab = 1,
        GoalTab = 2,
    };

    explicit BoardSourceModel(QObject *parent = nullptr);

    /// 一份来源快照。三份下标表在这里一次建好，之后切 tab 不再扫来源。
    void setSources(const QVector<TimelineEntrySnapshot> &entries,
                    const QVector<GoalRow> &goals, const QString &goalId);
    void setTab(int tab);
    /// 时间线 tab 的次级分类（`kAllKinds` = 全部，否则是 TimelineKind 的磁盘编号）。
    /// 只影响时间线 tab；附件 / 子目标不受影响，切回来时选择还在。
    void setEntryKindFilter(int kind);
    void setSearch(const QString &search);
    /// 返回 true 表示 key 集合真的变了（行高可能跟着变，视图需要重排）。
    bool setOnBoardKeys(const QSet<QString> &keys);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    Qt::DropActions supportedDragActions() const override;

    /// 当前过滤后的第 `row` 行对应的来源引用。
    BoardSourceRef refAt(int row) const;
    /// 某个 tab 的完整行数（不受搜索与分类筛选影响），给 tab 标题用。
    int tabCount(int tab) const;
    int activeTab() const { return m_tab; }
    int entryKindFilter() const { return m_entryKind; }
    QString search() const { return m_search; }

private:
    struct RowRef
    {
        int entry = -1;
        int attachment = -1;
        int goal = -1;
        /// 这一行的来源 key（`boardSourceKey`）：建索引时算一次，`data()` 与
        /// 「已在板上」增量都直接读它，不再每次拼字符串。
        QString key;
        /// 这一行的可搜文本（大小写折叠）：第一次真正搜索时才拼，之后连续输入只做 contains。
        /// `setSources` 会重建 RowRef，缓存随来源快照一起失效。
        mutable QString searchText;
        mutable bool searchTextReady = false;
    };

    const QVector<RowRef> &tabRows() const;
    BoardSourceRef refFor(const RowRef &row) const;
    QString titleFor(const RowRef &row) const;
    QString metaFor(const RowRef &row) const;
    const QString &searchTextFor(const RowRef &row) const;
    QString keyFor(const RowRef &row) const;
    void rebuildIndexes();
    void rebuildFilter();

    QVector<TimelineEntrySnapshot> m_entries;
    QVector<GoalRow> m_goals;
    QString m_goalId;
    int m_tab = TimelineTab;
    /// `kAllKinds`（-1）或 TimelineKind 的磁盘编号；只在时间线 tab 参与过滤。
    int m_entryKind = -1;
    QString m_search;
    /// `m_search` 的大小写折叠形态：过滤时与行缓存同一口径。
    QString m_searchFolded;
    QSet<QString> m_onBoardKeys;

    QVector<RowRef> m_timelineRows;
    QVector<RowRef> m_attachmentRows;
    QVector<RowRef> m_goalRows;
    QVector<int> m_filtered;
    int m_counts[3] = {0, 0, 0};
};

} // namespace jiwei
