// 目标页的**探针面**（照 ADR-0038 的形状）：原来长在 `GoalsPage` 上的
// 一整册 `--debug-*` 流程（状态 tab 重绘量、展开/收起、添加子目标、打开时间线/详情）
// 与它所用的仪表（重绘计数、刷新计数、watcher 自写回声跳过数、页面计时数字）。
//
// 为什么单独一册：这些流程只在探针里走，却和真正的那一半（取数、建池、写流程、排序/搜索）
// 挤在同一个类、同一个头文件里；`GoalsPage.cpp` 里约 185 行的 `debugTabProbe` 与它专用的
// 成员，让改卡片池的人每次都要穿过一屏探针方法。ADR-0006 把"收编窗口 debug 面"记成了
// "后续独立一步"，ADR-0038 在时间线窗上走完了这一步；这一册照同一形状收编目标页。
//
// 接缝怎么走：
//   - `GoalsProbes` 是 `GoalsPage` 的 **friend**（一条声明换整册搬家）：流程要读页面的
//     卡片池、tab 按钮、上下文与写入口，这些都不必为探针新开公共接口；
//   - **生产代码里只留挂载点**：仪表（重绘/刷新/回声/页面计时）由本册持有，页面在
//     "事实发生"的几处各调一行 `if (m_probes)`（见 `GoalsPage.cpp`）；页面自己的
//     `paintEvent` 因此整段删除，重绘计数改由本册装的事件过滤器数 `QEvent::Paint`；
//   - **报告逐字不变**：流程体是从页面里原样搬来的，字段名、取样点、阈值一个没动——
//     脚本按稳定名字断言（`--debug-goals-tab` 的 `rendersDuringSwitch` / `cardPaints` /
//     `refreshCount` / `watcherEchoSkips` / `visibleCards` / `poolSize` / `contentH`）。
//
// 生命周期：`forGoalsPage()` 每个页面一个——流程里挂定时器、把 `this` 当连接上下文，对象
// **必须活过函数返回**；探针进程做完就退，对象故意不回收（与流程里那些 `new QStringList`
// 同一条做法）。
#pragma once

#include <QObject>
#include <QString>
#include <QtGlobal>

class QEvent;

namespace jiwei
{
class GoalCard;
class GoalsPage;

namespace probes
{

class GoalsProbes : public QObject
{
    // 生产代码（`GoalsPage`）在"事实发生"的几处调下面那几个 `note*` 挂载点——
    // 方向是"页面 → 探针"，所以页面也是本类的 friend（另一方向见 `GoalsPage` 里的声明）。
    friend class jiwei::GoalsPage;

public:
    /// 挂到页面上（只由 `forGoalsPage` 建）：接管仪表、装重绘过滤器。
    explicit GoalsProbes(GoalsPage &page);
    ~GoalsProbes() override;

    // ---- ProbeRunner 驱动的流程（原来的 `GoalsPage::debug*`）----

    /// 调试（--debug-goals-tab <文件> [completeOnce|changeStatus]）：依次点一遍状态 tab，
    /// 记录切换时的重绘次数与几何；给了第三个参数时，在最后再走一次真实的写动作，
    /// 报 `refreshCount` / `watcherEchoSkips`（候选 06：自写回声不应再整份刷新）。
    ///
    /// 存在的理由：时间线切筛选会闪、本页切 tab 不会，两边的实现要能**对着量**才说得清差异。
    /// 判据与 `probes/TimelineProbes::debugFilterProbe` 完全一致（同样的字段名）。
    void debugTabProbe(const QString &file, const QString &writeAction = QString());

    /// 展开全部目标（--expand-goals 截图/调试用，验证子目标缩进与间距）。
    void debugExpandAll();
    /// 收起全部目标（--debug-goals-tab 的量池子步骤：收起后折叠子树里的卡应当退役）。
    void debugCollapseAll();
    /// 点一次某张卡的展开按钮（与用户点击同一条路径：setExpanded + expandToggled）。
    void debugToggleExpand(const QString &goalId);

    /// 调试辅助（--debug-goals-add-child）：跳过对话框，直接走"添加子目标"的同一段逻辑。
    void debugAddSubgoal(const QString &parentGoalId, const QString &title);

    /// 调试（`--debug-timeline-single-window`）：与用户点"时间线"走**同一条**入口
    /// （`onOpenTimeline`），用来量"同一个目标点两次应当只留一个窗口"。探针不另写开窗逻辑。
    void debugOpenTimeline(const QString &goalId);

    /// 打开目标详情对话框（--show detail 调试/截图入口，走右键"详情"的同一段逻辑）。
    void openGoalDetail(const QString &goalId);

    /// 调试辅助：按 id 取已建好的卡片（探针用卡片本体投递右键事件，复现"右键→详情"流程）。
    GoalCard *debugCard(const QString &goalId) const;

    /// 调试（`--debug-page-timing`）：最近一次 showEvent 里 `refresh()` 的耗时（µs）。
    /// 闸门干净（没有重建）时为 0。
    qint64 lastShowRefreshMicros() const { return m_lastShowRefreshMicros; }

    /// 调试（`--debug-page-timing`）：最近一次 `prewarm()` 的耗时（µs）。
    qint64 lastPrewarmMicros() const { return m_lastPrewarmMicros; }

private:
    // ---- 探针仪表挂载点（页面在"事实发生"处各调一行）----
    void noteShowRefresh(qint64 micros);
    void notePrewarm(qint64 micros);
    /// 一次 `refresh()`：`rendered` 为真才计一次成功刷新（与原页面同一取样点）。
    void noteRefresh(qint64 micros, bool rendered);
    void noteWatcherEchoSkip();
    /// `rebuildCards()` 落定：探针开着卡片重绘计数时，给池里已有的卡补挂。
    void noteCardsRebuilt();
    /// 池里新建了一张卡（探针开着时按需装重绘计数）。
    void noteCardCreated(GoalCard *card);

    /// 给池里每张卡装上重绘计数器（幂等；只在 `m_cardPaintProbe` 为真时调用）。
    void attachCardPaintCounters();

    /// 调试：卡片累计重绘次数（与时间线的 `sumRowPaints` 同一口径）。
    int sumCardPaints() const;
    /// 调试：单张卡片最多的重绘次数（>1 说明某张卡被重复画过）。
    int maxCardPaints() const;

    bool eventFilter(QObject *watched, QEvent *event) override;

    GoalsPage &m_page;

    // ---- 仪表（原来的页面成员）----
    /// 调试：真实重绘次数（`--debug-goals-tab` 用，与时间线同名同义）。
    /// 只有 `debugTabProbe()` 把 `m_cardPaintProbe` 打开之后才数（架构审查候选 06）。
    int m_renderCount = 0;
    /// 卡片重绘计数只在 `--debug-goals-tab` 这条探针里装：生产不装 eventFilter、不写属性，
    /// 也不为每一次页面重绘读一次 `jiweiCardPaints`。
    bool m_cardPaintProbe = false;
    /// 探针计数（`--debug-goals-tab` 的写动作步骤用；生产里只是两个整数自增）。
    quint64 m_refreshCount = 0;
    quint64 m_watcherEchoSkips = 0;
    qint64 m_lastRefreshMicros = 0; // 最近一次 rebuildCards() 的耗时（µs）
    qint64 m_lastShowRefreshMicros = 0; // --debug-page-timing：showEvent 里建卡那一段
    qint64 m_lastPrewarmMicros = 0;     // --debug-page-timing：空闲预热那一段
};

/// 进程里每个页面一个（原因见文件头）。ProbeRunner 的调用点都用它。
GoalsProbes &forGoalsPage(GoalsPage &page);

} // namespace probes
} // namespace jiwei
