#include "probes/GoalsProbes.h"

#include "pages/GoalCard.h"
#include "pages/GoalsPage.h"
#include "probes/ProcessMemory.h" // --debug-goals-tab 的 private / WS 与时间线探针同口径

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace jiwei
{
namespace probes
{

GoalsProbes::GoalsProbes(GoalsPage &page)
    : m_page(page)
{
    m_page.m_probes = this;
    // 页面重绘计数（原来住在 `GoalsPage::paintEvent` 里）：装在页面上数 `QEvent::Paint`。
    // 与原来一样，`m_cardPaintProbe` 没打开时只走一趟判断、不计数。
    m_page.installEventFilter(this);
}

GoalsProbes::~GoalsProbes()
{
    if (m_page.m_probes == this)
    {
        m_page.m_probes = nullptr;
    }
}

/// 进程里每个页面一个（探针流程会挂定时器、把 `this` 当连接上下文，对象必须活过函数
/// 返回；探针进程做完就退，故意不回收——与流程里那些 `new QStringList` 同一条做法）。
GoalsProbes &forGoalsPage(GoalsPage &page)
{
    static QHash<GoalsPage *, GoalsProbes *> instances;
    auto found = instances.find(&page);
    if (found == instances.end())
    {
        found = instances.insert(&page, new GoalsProbes(page));
    }
    return **found;
}

void GoalsProbes::noteShowRefresh(qint64 micros)
{
    m_lastShowRefreshMicros = micros;
}

void GoalsProbes::notePrewarm(qint64 micros)
{
    m_lastPrewarmMicros = micros;
}

void GoalsProbes::noteRefresh(qint64 micros, bool rendered)
{
    // 与原来的 `refresh()` 同一取样点：耗时每次都记，成功刷新的次数只在 rendered 时 +1。
    m_lastRefreshMicros = micros;
    if (rendered)
    {
        ++m_refreshCount;
    }
}

void GoalsProbes::noteWatcherEchoSkip()
{
    ++m_watcherEchoSkips;
}

void GoalsProbes::noteCardsRebuilt()
{
    if (m_cardPaintProbe)
    {
        attachCardPaintCounters();
    }
}

void GoalsProbes::noteCardCreated(GoalCard *card)
{
    if (!m_cardPaintProbe || card == nullptr)
    {
        return;
    }
    card->setProperty("jiweiCardPaints", 0);
    card->installEventFilter(this);
}

bool GoalsProbes::eventFilter(QObject *watched, QEvent *event)
{
    // 页面重绘计数（原来住在 `GoalsPage::paintEvent` 里）。
    if (watched == &m_page)
    {
        if (m_cardPaintProbe && event->type() == QEvent::Paint)
        {
            ++m_renderCount;
        }
        return QObject::eventFilter(watched, event);
    }
    // 卡片重绘计数（只服务 --debug-goals-tab：与时间线那边的口径完全一致）。
    if (m_cardPaintProbe && event->type() == QEvent::Paint)
    {
        const QVariant count = watched->property("jiweiCardPaints");
        if (count.isValid())
        {
            watched->setProperty("jiweiCardPaints", count.toInt() + 1);
        }
    }
    return QObject::eventFilter(watched, event);
}

void GoalsProbes::attachCardPaintCounters()
{
    // 只给**还没有计数器的卡**装：复用的卡不重复 installEventFilter，重复调也安全。
    for (GoalCard *card : m_page.m_cardPool.cards())
    {
        if (!card->property("jiweiCardPaints").isValid())
        {
            card->setProperty("jiweiCardPaints", 0);
            card->installEventFilter(this);
        }
    }
}

int GoalsProbes::sumCardPaints() const
{
    int total = 0;
    for (GoalCard *card : m_page.m_cardPool.cards())
    {
        const QVariant count = card->property("jiweiCardPaints");
        if (count.isValid())
        {
            total += count.toInt();
        }
    }
    return total;
}

int GoalsProbes::maxCardPaints() const
{
    int worst = 0;
    for (GoalCard *card : m_page.m_cardPool.cards())
    {
        const QVariant count = card->property("jiweiCardPaints");
        if (count.isValid())
        {
            worst = qMax(worst, count.toInt());
        }
    }
    return worst;
}

void GoalsProbes::debugTabProbe(const QString &file, const QString &writeAction)
{
    // 与 `probes/TimelineProbes::debugFilterProbe` 用同一套字段，好让两边的报告能直接对着看。
    // 候选 07 起每一步再报进程 private / WS（与 `--debug-timeline-mem` 同口径），
    // 并在五个 tab 之后**切回「进行中」**再报一拍——只量"全部"看不出切回来时池子有没有留下。
    //
    // 候选 06：可选最后一步走一次真实写动作（`completeOnce` / `changeStatus`），
    // 然后等过 Watcher 的去抖 + 一轮回落轮询，报 `refreshCount` / `watcherEchoSkips`。
    // 改前同一夹具是 2 次 refresh（显式一次 + 自写回声一次），改后应为 1 + 1 skip。
    auto *lines = new QStringList;
    auto *index = new int(0);
    constexpr int kTabs = 5;                // 进行中/完成/失败/搁置/全部
    constexpr int kTailSteps = 5;           // 切回进行中 + 展开/收起一张 + 全部展开/收起
    constexpr int kBaseSteps = kTabs + kTailSteps;
    const bool writeProbe = !writeAction.isEmpty();
    const int kSteps = kBaseSteps + (writeProbe ? 1 : 0);
    // 交互步骤要一张真的顶层卡：取本轮查询里的第一个顶层行（顺序与页面一致）。
    QString firstRootId;
    for (int index : m_page.m_cardPool.tree().topLevelIndexes())
    {
        if (const GoalQueryRow *item = m_page.m_cardPool.tree().at(index))
        {
            firstRootId = item->row.id;
            break;
        }
    }
    // 写动作那一步的现场（只服务报告最后一行）。
    auto *actionMicros = new qint64(0);
    auto *writeGoalId = new QString;
    auto *writeGoalType = new int(-1);
    auto *writeGoalStatus = new int(-1);

    auto *timer = new QTimer(this);
    timer->setInterval(700);
    // 候选 06：计数仪表只在**这条探针**里装。先打开开关并给池里已有的卡补挂，
    // 此后 `rebuildCards()` 新建/复用的卡也按同一个开关挂。
    m_cardPaintProbe = true;
    attachCardPaintCounters();
    connect(timer, &QTimer::timeout, this,
            [this, timer, lines, index, file, firstRootId, writeAction, kSteps, kBaseSteps,
             actionMicros, writeGoalId, writeGoalType, writeGoalStatus]() {
        const int step = *index;
        if (step >= kSteps)
        {
            timer->stop();
            if (!writeAction.isEmpty())
            {
                // 这一行是候选 06 的主判据：动作后真实发生的 refresh 次数与自写回声
                // 被跳过的次数。改前是 refreshCount=2 / watcherEchoSkips=0，
                // 改后应为 refreshCount=1 / watcherEchoSkips=1。
                lines->append(QStringLiteral("writeSettled action=%1 goal=%2 refreshCount=%3 "
                                             "watcherEchoSkips=%4 refreshMicros=%5 "
                                             "actionMicros=%6")
                                  .arg(writeAction, writeGoalId->isEmpty()
                                                        ? QStringLiteral("<none>")
                                                        : *writeGoalId)
                                  .arg(m_refreshCount)
                                  .arg(m_watcherEchoSkips)
                                  .arg(m_lastRefreshMicros)
                                  .arg(*actionMicros));
            }
            QFile out(file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text))
            {
                out.write(lines->join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QApplication::quit();
            return;
        }
        if (step >= kBaseSteps)
        {
            // ---- 写动作 + 等自写回声（候选 06） ----
            // 目标从当前查询里挑：`completeOnce` 要重复目标；`changeStatus` 要一个
            // 仍在进行中的目标（tab 0 的查询结果里都是这一类）。
            GoalStatusAction action = GoalStatusAction::Complete;
            for (const GoalQueryRow &item : m_page.m_cardPool.tree().rows())
            {
                const GoalRow &row = item.row;
                if (row.id == QStringLiteral("global-goal"))
                {
                    continue;
                }
                if (writeAction == QStringLiteral("completeOnce") && row.goalType == 2)
                {
                    *writeGoalId = row.id;
                    *writeGoalType = row.goalType;
                    *writeGoalStatus = row.status;
                    break;
                }
                if (writeAction == QStringLiteral("changeStatus") && row.status == 0)
                {
                    *writeGoalId = row.id;
                    *writeGoalType = row.goalType;
                    *writeGoalStatus = row.status;
                    break;
                }
            }
            // 只看这一次动作之后：显式 refresh 一次、自写回声应被跳过一次。
            m_refreshCount = 0;
            m_watcherEchoSkips = 0;
            m_lastRefreshMicros = 0;
            QElapsedTimer actionTimer;
            actionTimer.start();
            if (!writeGoalId->isEmpty())
            {
                if (writeAction == QStringLiteral("completeOnce"))
                {
                    m_page.onRecurringOnce(*writeGoalId);
                }
                else if (writeAction == QStringLiteral("changeStatus"))
                {
                    m_page.onChangeStatus(*writeGoalId, action);
                }
            }
            *actionMicros = actionTimer.nsecsElapsed() / 1000;
            lines->append(QStringLiteral("writeAction=%1 goal=%2 type=%3 statusBefore=%4 "
                                         "actionMicros=%5 refreshImmediate=%6 "
                                         "watcherEchoSkipsImmediate=%7")
                              .arg(writeAction, writeGoalId->isEmpty()
                                                    ? QStringLiteral("<none>")
                                                    : *writeGoalId)
                              .arg(*writeGoalType)
                              .arg(*writeGoalStatus)
                              .arg(*actionMicros)
                              .arg(m_refreshCount)
                              .arg(m_watcherEchoSkips));
            // 100ms 去抖 + 一轮异步哈希；回落到 1s 轮询时也要能等到一拍。
            timer->setInterval(1800);
            ++(*index);
            return;
        }

        const int rendersBefore = m_renderCount;
        const int cardPaintsBefore = sumCardPaints();
        const int worstBefore = maxCardPaints();

        QString label;
        if (step < kTabs)
        {
            m_page.m_tabButtons[step]->click();
            label = QStringLiteral("tab[%1]=%2").arg(step).arg(m_page.m_tabButtons[step]->text());
        }
        else if (step == kTabs)
        {
            m_page.m_tabButtons[0]->click();
            label = QStringLiteral("backTo0=%1").arg(m_page.m_tabButtons[0]->text());
        }
        else if (step == kTabs + 1)
        {
            label = QStringLiteral("toggleExpand=%1").arg(firstRootId);
            debugToggleExpand(firstRootId);
        }
        else if (step == kTabs + 2)
        {
            label = QStringLiteral("toggleCollapse=%1").arg(firstRootId);
            debugToggleExpand(firstRootId);
        }
        else if (step == kTabs + 3)
        {
            label = QStringLiteral("expandAll");
            debugExpandAll();
        }
        else
        {
            label = QStringLiteral("collapseAll");
            debugCollapseAll();
            // 收起后子树卡走的是 deleteLater：探针在这里把它们跑完，内存那一格才是
            // "退役之后"而不是"还没轮到事件循环"。
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }

        // 布局请求是异步的：不先算一遍，contentH 会报上一个 tab 的高度。
        // 只跑布局请求并激活布局、不重绘，不影响 rendersDuringSwitch / cardPaints 的口径。
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::Resize);
        if (QWidget *content = m_page.m_scrollArea->widget();
            content != nullptr && content->layout() != nullptr)
        {
            content->layout()->activate();
        }

        QString line = QStringLiteral("%1 rendersDuringSwitch=%2 cardPaints=%3 "
                                      "worstCardPaintsDelta=%4 refreshCount=%5 "
                                      "watcherEchoSkips=%6")
                           .arg(label)
                           .arg(m_renderCount - rendersBefore)
                           .arg(sumCardPaints() - cardPaintsBefore)
                           .arg(maxCardPaints() - worstBefore)
                           .arg(m_refreshCount)
                           .arg(m_watcherEchoSkips);

        int visible = 0;
        for (GoalCard *card : m_page.m_cardPool.cards())
        {
            if (!card->isHidden())
            {
                ++visible;
            }
        }
        const QString memory =
            probes::processMemoryFields(probes::processMemorySnapshot()).join(QLatin1Char(' '));
        line += QStringLiteral(" visibleCards=%1 poolSize=%2 contentH=%3 %4")
                    .arg(visible)
                    .arg(m_page.m_cardPool.size())
                    .arg(m_page.m_scrollArea->widget() != nullptr
                             ? m_page.m_scrollArea->widget()->height()
                             : -1)
                    .arg(memory);
        lines->append(line);
        ++(*index);
    });
    timer->start();
}

void GoalsProbes::debugExpandAll()
{
    // 展开全部目标（--expand-goals 截图/调试用）
    QSet<QString> ids;
    for (const GoalRow &row : m_page.m_context.goals->snapshot().flattenRows())
    {
        ids.insert(row.id);
    }
    m_page.m_cardPool.setExpandedIds(ids);
    m_page.refresh();
}

void GoalsProbes::debugCollapseAll()
{
    // 与逐个点收起等价的状态口径：清空记忆再按当前 tab/搜索重建一次。
    // 折叠子树里的卡由池的 `setRows()` 维护退役（不再只是 hide）。
    m_page.m_cardPool.setExpandedIds({});
    m_page.refresh();
}

void GoalsProbes::debugToggleExpand(const QString &goalId)
{
    // 走用户同一条路径：点卡片上的展开按钮（▲/▼），而不是直接调 setExpanded。
    // `onExpandToggled` 因此会真的执行"展开时当场补建子卡 / 收起时退役子树"。
    GoalCard *card = m_page.m_cardPool.cardFor(goalId);
    if (card == nullptr)
    {
        return;
    }
    const QList<QPushButton *> buttons = card->findChildren<QPushButton *>();
    for (QPushButton *button : buttons)
    {
        if (button->text() == QStringLiteral("▲") || button->text() == QStringLiteral("▼"))
        {
            button->click();
            return;
        }
    }
}

void GoalsProbes::debugAddSubgoal(const QString &parentGoalId, const QString &title)
{
    m_page.addSubgoal(parentGoalId, title, QString(), 1);
}

void GoalsProbes::debugOpenTimeline(const QString &goalId)
{
    m_page.onOpenTimeline(goalId);
}

void GoalsProbes::openGoalDetail(const QString &goalId)
{
    // 调试/截图入口（--show detail）：走与右键"详情"完全相同的一段代码。
    m_page.onOpenDetail(goalId);
}

GoalCard *GoalsProbes::debugCard(const QString &goalId) const
{
    return m_page.m_cardPool.cardFor(goalId);
}

} // namespace probes
} // namespace jiwei
