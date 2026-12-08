// 统计页：统计页。今日卡片/活动热力图/本周趋势/数据汇总 + 报表入口。
#pragma once

#include <QDate>
#include <QHash>
#include <QVector>
#include <QWidget>

#include "appcontext.h"
#include "controls/HoverEffects.h"
#include "controls/RefreshGate.h"

class QLabel;
class QPushButton;
class QVariantAnimation;

namespace jiwei
{

// 活动热力图（12 周 × 7 天，番茄橙/碎片青绿混合着色，活动日历）。
class HeatmapWidget : public QWidget
{
    Q_OBJECT

public:
    struct Cell
    {
        QDate date;
        int focusSessions = 0;
        int focusSeconds = 0;
        int fragmentSessions = 0;
        int fragmentSeconds = 0;
        int completedGoals = 0;
    };

    explicit HeatmapWidget(QWidget *parent = nullptr);
    void setCells(const QVector<Cell> &cells); // 84 格，从最早周的周日开始按日期升序
    QSize sizeHint() const override;

    /// 调试（`--debug-stats-hover`）：真正构建过 tooltip 文案的次数。同格内移动不应增长。
    int tooltipTextBuilds() const { return m_tooltipTextBuilds; }
    /// 调试：第 index 格中心（控件内坐标），用于合成 mouseMove。
    QPoint cellCenter(int index) const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    int cellIndexAt(const QPointF &pos) const;
    void setHoveredIndex(int index);
    QRectF cellRect(int col, int row) const;
    // 悬停放大 1.2 / 收缩回 1.0 的独立动画（每个日历格的进入/退出动画）
    void animateCell(int index, qreal target);

    QVector<Cell> m_cells;
    QHash<int, qreal> m_cellScales;
    QHash<int, QVariantAnimation *> m_cellAnimations;
    int m_hoveredIndex = -1;
    int m_tooltipTextBuilds = 0;
    // 同格早退的前提是"文案只取决于 index"；数据换了一代就必须让下一拍重拼。
    int m_cellsRevision = 0;
    int m_tooltipRevision = -1;
    HoverTooltip *m_tooltip = nullptr;
};

// 本周趋势柱状图（青绿碎片在上/橙色番茄在下）。
class WeeklyBarsWidget : public QWidget
{
    Q_OBJECT

public:
    struct DayBar
    {
        int pomSeconds = 0;
        int fragmentSeconds = 0;
    };

    explicit WeeklyBarsWidget(QWidget *parent = nullptr);
    void setBars(const QVector<DayBar> &bars); // 7 天，0=周日
    QSize sizeHint() const override;

    /// 调试（`--debug-stats-hover`）：真正构建过 tooltip 文案的次数。同柱内移动不应增长。
    int tooltipTextBuilds() const { return m_tooltipTextBuilds; }
    /// 调试：第 index 根柱身中心（控件内坐标），用于合成 mouseMove。
    QPoint barCenter(int index) const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    int barTop(int index) const;                 // 柱顶 y（无数据返回 -1）
    int barIndexAt(const QPointF &pos) const;    // 柱身命中测试（只在柱上挂提示）
    void setHoveredIndex(int index);

    QVector<DayBar> m_bars;
    int m_hoveredIndex = -1;
    int m_tooltipTextBuilds = 0;
    // 与热力图同一条：柱数据换了一代，同柱内也不能再沿用上一次的文案。
    int m_barsRevision = 0;
    int m_tooltipRevision = -1;
    HoverTooltip *m_tooltip = nullptr;
};

class StatsPage : public QWidget
{
    Q_OBJECT

public:
    explicit StatsPage(const AppContext &context, QWidget *parent = nullptr);

    // 离屏渲染完整页面内容（含滚动区未显示部分），供截图脚本使用。
    QPixmap grabFull() const;

    /// 调试（`--debug-page-timing`）：最近一次 showEvent 里 `loadData()` 的耗时（µs）。
    /// 没刷新（闸门干净）时为 0，首页这类没有取数的页面不提供这个口径。
    qint64 lastShowLoadMicros() const { return m_lastShowLoadMicros; }

    /// 启动后的空闲预热：只取数并落到控件，不改变可见性。成功时把 `RefreshGate`
    /// 置净，首次 show 不再解析 sessions/goals；隐藏期间数据变了仍由闸门记脏。
    /// 返回这次实际耗时（µs）；闸门本来就干净（例如用户已经先点开过）时返回 0。
    qint64 prewarm();

    /// 调试（`--debug-page-timing`）：最近一次 `prewarm()` 的耗时（µs）。
    qint64 lastPrewarmMicros() const { return m_lastPrewarmMicros; }

    /// 调试（`--debug-stats-hover`）：两块悬停图表的只读入口（不改变可见性）。
    HeatmapWidget *debugHeatmap() const { return m_heatmap; }
    WeeklyBarsWidget *debugWeeklyBars() const { return m_weeklyBars; }

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    /// 数据变化槽：可见时重算，不可见只置脏（见 `controls/RefreshGate`、ADR-0065）。
    void onDataChanged();
    /// 真正的取数 + 落到控件。由 `onDataChanged()` 与 `showEvent` 共用。
    void loadData();

private:
    void buildUi();

    const AppContext &m_context;
    /// 隐藏页刷新闸门：首次显示为脏（构造时不预载），隐藏期间只记脏。
    RefreshGate m_refreshGate;
    qint64 m_lastShowLoadMicros = 0; // --debug-page-timing：showEvent 里取数那一段
    qint64 m_lastPrewarmMicros = 0;  // --debug-page-timing：空闲预热那一段

    // 今日卡片
    QLabel *m_todayPomodoros = nullptr;
    QLabel *m_todayPomodorosChange = nullptr;
    QLabel *m_todayHours = nullptr;
    QLabel *m_todayHoursChange = nullptr;
    QLabel *m_todayFragments = nullptr;
    QLabel *m_todayFragmentsChange = nullptr;
    QLabel *m_todayFragmentHours = nullptr;
    QLabel *m_todayFragmentHoursChange = nullptr;
    QLabel *m_streakDays = nullptr;
    QLabel *m_activeGoals = nullptr;
    QLabel *m_activeGoalsSub = nullptr;

    // 数据汇总
    QLabel *m_monthlyHours = nullptr;
    QLabel *m_monthlyHoursSub = nullptr;
    QLabel *m_totalHours = nullptr;
    QLabel *m_totalHoursSub = nullptr;
    QLabel *m_totalSessions = nullptr;
    QLabel *m_totalSessionsSub = nullptr;
    QLabel *m_avgDailyHours = nullptr;
    QLabel *m_avgDailyHoursSub = nullptr;

    QLabel *m_dateLabel = nullptr;
    HeatmapWidget *m_heatmap = nullptr;
    WeeklyBarsWidget *m_weeklyBars = nullptr;
    QWidget *m_content = nullptr;
};

} // namespace jiwei
