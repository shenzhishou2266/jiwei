// 目标管理页：目标页。状态 tab / 搜索 / 排序 / 卡片列表 / 增删改。
#pragma once

#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QVector>
#include <QWidget>

#include "appcontext.h"
#include "controls/RefreshGate.h"
#include "controls/RowHost.h"
#include "controls/SearchDebounce.h"
#include "data/GoalStatusAction.h"
#include "session/SessionRegistry.h"
#include "goalrow.h"
#include "pages/GoalCardPool.h"
#include "pages/goals_dialogs.h" // GoalDetailDialog（详情单实例表的 QPointer 需要完整类型）

class QEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace jiwei
{

class GoalCard;
class GoalMutationFlow;
class GoalSelectionMenu;
class HoverCardFrame;

namespace probes
{
class GoalsProbes; // 目标页的探针面（ADR-0038 的形状，见 probes/GoalsProbes.h）
} // namespace probes

class GoalsPage : public QWidget
{
    Q_OBJECT

    /// 探针面是 friend（**一条声明换整册搬家**，见 ADR-0038）：它要读本页的卡片池、
    /// tab 按钮、上下文与写入口，这些都不必为探针新开公共接口。
    friend class probes::GoalsProbes;

public:
    explicit GoalsPage(const AppContext &context, SessionRegistry &sessions,
                       QWidget *parent = nullptr);
    ~GoalsPage() override;

    /// 启动后的空闲预热：在隐藏状态下查一次快照并建好卡片池，不改变可见性。
    /// 成功时把 `RefreshGate` 置净，首次 show 只做布局/绘制；隐藏期间数据变了仍记脏。
    /// 返回这次实际耗时（µs）；闸门本来就干净时返回 0。
    qint64 prewarm();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    /// 数据变化槽：可见时重建，不可见只置脏（见 `controls/RefreshGate`、ADR-0065）。
    void onDataChanged();
    /// 显式刷新（tab/搜索/排序/写入后的同一条路径）；成功时把闸门清干净。
    void refresh();
    void onTabClicked(int tabIndex);
    void onAddGoal();
    void onChangeStatus(const QString &goalId, GoalStatusAction action);
    void onRecurringOnce(const QString &goalId);
    void onOpenDetail(const QString &goalId);
    void onAddSubgoal(const QString &parentGoalId);
    void onOpenTimeline(const QString &goalId);
    void onOpenBoard(const QString &goalId);
    void onRemove(const QString &goalId);
    void onSetTopLevel(const QString &goalId);
    void onSetParent(const QString &goalId, const QString &newParentId);
    void onExpandToggled(const QString &goalId, bool expanded);

private:
    /// 在指定目标下新建子目标；若该目标正是计时器/番茄钟当前目标则一并切换过去。
    QString addSubgoal(const QString &parentGoalId, const QString &title,
                       const QString &description, int type);
    void buildHeader(QVBoxLayout *layout);
    bool rebuildCards();
    /// 池的建卡工厂：装好右键菜单构建器与全部卡片信号。
    GoalCard *createCardForPool(const GoalRow &row, const QString &parentTitle);
    /// 池的顶层挂载点：插到卡片列表尾部 stretch 之前（顺序由池按 DFS 序给出）。
    void mountTopLevelCard(GoalCard *card);
    void updateSortButtons();
    void updateTabStyles();
    void updateStatusTitle();
    int currentOrder() const; // 当前排序键记住的方向（0=升序 1=降序）
    /// 八个写入口共用的流程：一次写、失败提示一次、动作后果、刷新一次
    /// （`pages/GoalMutationFlow.h`）。副作用在这里装成端口，页面不再按槽复写。
    GoalMutationFlow mutationFlow();
    void addParentGoalMenuItems(
        GoalSelectionMenu &target, const GoalRow &forRow,
        const std::function<void(const QString &)> &onPick) const;

    const AppContext &m_context;
    SessionRegistry &m_sessions;
    int m_tab = 0; // 0=进行中 1=已完成 2=已失败 3=已搁置 -1=全部
    /// 探针**不**住在这个类里：流程与仪表都在 `probes/GoalsProbes`（friend）。这里只留一个
    /// 指针 + 几行 `if (m_probes)`——它们标的是"事实发生"的位置（首次显示、刷新落定、
    /// 重建、watcher 回声跳过、建卡），见 ADR-0038。
    probes::GoalsProbes *m_probes = nullptr;
    QString m_search;
    /// 搜索框单次去抖（ADR-0066）：连续击键只刷一次；任何显式刷新会先停掉挂起的搜索。
    SearchDebounce m_searchDebounce{[this]() {
        // 页面不可见时只记脏：搜索词已经变了，显示时由 showEvent 用最新词补一次，
        // 不在隐藏页做整份解析/建卡（ADR-0065 同一条）。
        if (!isVisible()) {
            m_refreshGate.markDirty();
            return;
        }
        refresh();
    }};
    int m_sortBy = 0;            // 0=更新时间 1=创建时间
    int m_updatedAtOrder = 1;    // 各排序键独立记忆方向（两个排序方向字段）
    int m_createdAtOrder = 1;    // 0=升序 1=降序
    /// 卡片池：id → 卡片、挂载关系、展开记忆与退役规则都在这里（`pages/GoalCardPool.h`）。
    /// 页面只把这一轮查询结果交给它，不再同时维护身份 / 挂载 / 父子 / 展开四本账。
    GoalCardPool<GoalCard> m_cardPool;
    /// 每个目标**当前那一个**时间线窗（P1-6）：再点同一个目标只 `raise`，不再新建
    /// ——每个窗口各带三份附件/媒体备忘，开两份就是同一批文件读两遍、缓存也留两份。
    /// 存 `QPointer<QWidget>` 而不是 `TimelineWindow*`：关窗即空，不必反注册；
    /// 这里只要"还能不能抬起来"，不需要它的具体类型（`GoalsPage.h` 因此不必拖进窗口头）。
    QHash<QString, QPointer<QWidget>> m_timelineWindows;
    /// 每个目标**当前那一个**分析板窗：再点只抬起来，不再新建（与时间线窗同一条规矩）。
    QHash<QString, QPointer<QWidget>> m_boardWindows;
    /// 每个目标**当前那一个**详情窗（ADR-0164）：再点只抬起来，不再新建。
    /// `QPointer` 在关窗时自动置空；`finished` 里把表项删掉，下一次打开就是新的一扇
    /// （而不是复用一扇已经 close、等着 deleteLater 的旧窗）。
    QHash<QString, QPointer<GoalDetailDialog>> m_detailWindows;
    std::function<void(GoalSelectionMenu &, const GoalRow &,
                       const std::function<void(const QString &)> &)>
        m_parentMenuBuilder; // "修改父目标"子菜单惰性构建器
    /// 隐藏页刷新闸门：首次显示为脏（构造时不建卡），隐藏期间只记脏。
    RefreshGate m_refreshGate;
    /// **最近一次成功渲染所用的 `m_context.goalsStamp`**（空 = 还没有带指纹的渲染）。
    /// 候选 06：写动作后的显式 refresh() 已经把这一代画出来了；约 100ms 后 Watcher 把
    /// 同一次自写报回来时，比较这份 stamp 就能跳过发起页自己的重复刷新。外部写入会推进
    /// `goalsStamp`，两者不同，照旧刷新；隐藏页/统计/时间线仍各自收到 `dataChangedPaths`。
    QByteArray m_renderedGoalsStamp;
    QLabel *m_statusTitle = nullptr;
    QPushButton *m_tabButtons[5] = {};
    QPushButton *m_sortUpdatedButton = nullptr;
    QPushButton *m_sortCreatedButton = nullptr;
    HoverCardFrame *m_searchCard = nullptr;   // 搜索框卡片
    QLineEdit *m_searchEdit = nullptr;
    QPushButton *m_clearSearchButton = nullptr; // 有搜索词才显示
    QScrollArea *m_scrollArea = nullptr;
    /// 滚动内容列：构造期先**不挂进**滚动区（`QScrollArea::setWidget` 会 show 内容，
    /// 第一次显示 emoji 时那笔彩色字体回退会落在构造路径上）。首次显示 / 空闲预热时
    /// 才由 `ensureContentAttached()` 挂上，启动首帧因此不等它（见 controls/GlyphWarmup.h）。
    QWidget *m_content = nullptr;
    bool m_contentAttached = false;
    void ensureContentAttached();
    QVBoxLayout *m_cardsLayout = nullptr;
    QLabel *m_emptyHint = nullptr; // 空态提示：仅搜索无结果时显示（页面本就为空时不提示）
};

} // namespace jiwei
