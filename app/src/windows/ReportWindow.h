// 报表一览窗：报表窗。日报/周报/月报/年报/自定义五种类型，
// 总览 8 指标 + 按目标统计（搜索/排序/状态徽章）。
#pragma once

#include <QDate>
#include <QDateTime>
#include <QVector>
#include <QWidget>

#include "controls/SearchDebounce.h"
#include "data/ReportQuery.h"
#include "data/ReportReader.h"
#include "windows/ReportRender.h"
#include "windows/ReportRows.h"

class QLabel;
class QLineEdit;
class QComboBox;
class QFrame;
class QPushButton;
class QVBoxLayout;

namespace jiwei
{

namespace probes
{
class PagePerfProbe;
}

class CalendarDatePicker;
class HoverCardFrame;
class GoalItemCard;

class ReportWindow : public QWidget
{
    Q_OBJECT

public:
    explicit ReportWindow(ReportReader &reader, QWidget *parent = nullptr);
    ~ReportWindow() override;

protected:
    void showEvent(QShowEvent *event) override;

private:
    friend class probes::PagePerfProbe;
    enum class Type
    {
        Daily = 0,
        Weekly,
        Monthly,
        Yearly,
        Custom
    };

    // 从 FFI 快照复制的一条目标统计行（排序/搜索在客户端执行）。
    // 显示文案与搜索键在取数时算一次，搜索/排序只读（见 windows/ReportRows.h）。
    using GoalRow = ReportRow;

    void buildUi();
    /// 按当前类型/区间取数并渲染。私有槽：接 `ReportReader::changed()` 与 `showEvent`
    /// ——"数据有没有变"不在本窗口判定（见 data/ReportReader.h）。
    /// 同区间的快照由读门面缓存，本窗口只比较"当前渲染的是哪一份"来避免重复重建。
    void loadReport();
    GoalItemCard *createGoalItem();
    void renderOverview(int pomodoroCount, int pomodoroSeconds, int fragmentCount, int fragmentSeconds,
                        int totalSeconds, int activeGoalCount, int completedGoalCount);
    void rebuildGoalList();
    QDate rangeStart() const;
    QDate rangeEnd() const;
    void updateNavVisibility();
    void updateTypeButtons();
    /// 私有槽：接 `ReportReader::changed()`。忘掉"当前渲染的是哪一份"并重取
    /// （窗口可见时立刻重取，否则等下次显示）。
    void onDataChanged();

    /// 报表读接缝：生产环境下是 `AppContext::reportReader`（包 `StatsRepository`），
    /// 测试里是返回固定快照的 fake。生命周期必须长于本窗口。
    ReportReader &m_reader;
    Type m_type = Type::Daily;
    QDate m_currentDate = QDate::currentDate();
    QDate m_currentEndDate = QDate::currentDate();
    int m_sortIndex = 5; // 默认"番茄钟+碎片"（专注会话数）
    QString m_searchText;
    /// 搜索框单次去抖（ADR-0066）：连续击键只筛一次；任何显式重建会先停掉挂起的搜索，
    /// 免得“数据变化/切排序刚刷完，200ms 到点又用同一个词刷第二遍”。
    SearchDebounce m_searchDebounce{[this]() { rebuildGoalList(); }};
    QVector<GoalRow> m_goalRows;

    // 目标条目控件池（只增不减）：一个条目就是一张自绘卡片（无子控件），建成后
    // 不再销毁，切换类型/翻页只把新数据写进去。此前每条目是一棵约 29 个控件的树
    // （1 卡片 + 3 布局 + 5 单元格 + 12 个文本控件），每次切换都要整树重建并逐个
    // setText（QLabel 走 QTextDocument），Debug 构建下年报页超过 200ms——
    // "点 tab 有加载延迟"即来自这里。
    QVector<GoalItemCard *> m_itemPool;

    // 区间报表的缓存（句柄 + 快照）在 `StatsRepository` 里，本窗口不再自己维护容器、
    // 容量上限与失效标记——只记"当前渲染的是哪一份快照"：查询与数据代都没变才跳过重绘。
    // 切类型/翻页/日期选择器只改 `m_currentDate` / `m_type`，渲染身份随之自然变化，
    // 不再需要每条导航路径手写"忘掉上一次渲染身份"。
    ReportRenderGate m_renderGate;

    QPushButton *m_typeButtons[5] = {};
    QPushButton *m_prevButton = nullptr;
    QPushButton *m_nextButton = nullptr;
    CalendarDatePicker *m_dailyPicker = nullptr;
    CalendarDatePicker *m_customStartPicker = nullptr;
    CalendarDatePicker *m_customEndPicker = nullptr;
    QLabel *m_rangeLabel = nullptr;
    QWidget *m_dailyContainer = nullptr;
    QWidget *m_customContainer = nullptr;
    QFrame *m_goalCard = nullptr;

    QLabel *m_overviewValues[8] = {};
    QLineEdit *m_searchEdit = nullptr;
    QComboBox *m_sortCombo = nullptr;
    QVBoxLayout *m_goalsLayout = nullptr;
    QLabel *m_emptyHint = nullptr;
};

} // namespace jiwei
