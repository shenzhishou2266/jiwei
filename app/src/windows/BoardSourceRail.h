// 分析板左来源栏：时间线 / 附件 / 子目标三 tab + 搜索 + 拖放（ADR-0103）。
//
// 它只回答“板上能钉哪些来源、这一行长什么样、同一来源是不是已经在板上”。
// 行不再是一条一个 QWidget：`BoardSourceModel` 只回答“第 i 行是什么”，
// `BoardSourceDelegate` 只画视口里的那几行——时间线多长，内存都不跟它走。
#pragma once

#include <QSet>
#include <QString>
#include <QWidget>

#include "controls/SearchDebounce.h"
#include "data/GoalRepository.h"
#include "pages/goalrow.h"
#include "windows/BoardSource.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QFrame;

namespace jiwei
{

class BoardSourceList;
class BoardSourceModel;

class BoardSourceRail : public QWidget
{
    Q_OBJECT

public:
    explicit BoardSourceRail(QWidget *parent = nullptr);

    /// 板窗读到的一份来源（时间线条目 + 整棵目标树）。`goalId` 是这一块板所属的目标。
    void setSources(const QVector<TimelineEntrySnapshot> &entries,
                    const QVector<GoalRow> &goals, const QString &goalId);
    /// 板上已有的来源（`boardSourceKey`）：行上显示“已在板上”，再点只定位。
    void setOnBoardKeys(const QSet<QString> &keys);
    /// 来源读不到时的提示（空 = 正常）。只影响提示，不清掉上次那批来源。
    void setNotice(const QString &notice);

    void setActiveTab(int index);
    int activeTab() const { return m_activeTab; }
    /// 时间线 tab 的次级分类（-1 = 全部，其余是 TimelineKind 的磁盘编号）。
    void setTimelineKindFilter(int kind);
    int timelineKindFilter() const { return m_kindFilter; }
    int visibleRowCount() const;

signals:
    void sourceActivated(const BoardSourceRef &ref);
    /// 标题旁的小柄被点了：窗口负责把整栏收起（栏自己不知道布局）。
    void collapseRequested();

private:
    void buildUi();
    void applySearch();
    void applyCurrentSearch();
    void updateTabTexts();
    void updateEmptyState();
    void activateAt(int row);

    QVector<QPushButton *> m_tabs;
    QVector<QPushButton *> m_kindTabs;
    QFrame *m_kindTrack = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QLabel *m_noticeLabel = nullptr;
    QLabel *m_emptyLabel = nullptr;
    BoardSourceList *m_list = nullptr;
    BoardSourceModel *m_model = nullptr;

    QString m_notice;
    int m_activeTab = 0; // 0=时间线 1=附件 2=子目标
    int m_kindFilter = -1; // -1 = 全部（kAllKinds）
    SearchDebounce m_searchDebounce{[this]() { applySearch(); }};
};

} // namespace jiwei
