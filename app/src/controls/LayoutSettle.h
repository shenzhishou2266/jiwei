// 「展开 / 收起这类**改变高度**的一下」要的两件事：**冻住重绘** + **当场把布局算完**。
//
// 为什么要收成一份：这两件事各写一遍必然分家，而分家是静默的——表现成"目标卡片展开不闪、
// 时间线卡片展开闪一下"，靠人眼一个个点才发现。用户报过的那两次（目标卡片的展开、时间线卡片
// 的「展开全文」）是同一个毛病，修法也只有这一份。
//
// 毛病是什么（实测，判据见 `--card-toggle-paints` 与 `build/tools/test-card-toggle.py`）：
//   按钮的槽里先把控件标脏（`update()`），而**布局要等好几轮事件循环**才把它撑高。
//   两件事因此落在不同的帧里：第一帧画的是"新内容挤在旧的矮盒子里"，
//   后面的帧才落到新高度——用户看到的就是闪一下。
//   实测：自绘正文控件 `CardText` 在一次「展开全文」里画了**两次**，
//   第一次时它自己还只有 96 高（收起时的高度），第二次才是 114（展开后的高度）。
//
// 所以：**在改可见性 / 高度之前把重绘冻住，改完把挂起的布局请求全部处理干净，再放开**。
// 放开时 Qt 把整棵子树标脏、一次性画出最终那一帧。
#pragma once

#include <QAbstractScrollArea>
#include <QCoreApplication>
#include <QEvent>
#include <QPointer>
#include <QWidget>

namespace jiwei
{
namespace layout_settle
{

/// 收敛判据：**连续这么多轮都没变化**才认为布局真的安定下来了。
///
/// 这个数不能小。布局请求一轮只把变化向上传播**一层**（控件 → 父面板 → 父控件 → 祖父面板
/// → …），而且**中间那几轮常常不改变任何高度**：高度是链条走完那一刻才落下来的。
/// 早先写 3（"三轮不变就收工"），时间线这条链（正文 → 卡片 → 行 → 列表 → 滚动区内容控件
/// → 滚动区）在第 3 轮时高度还停在收起时的 96，于是提前收工、放开重绘，接着就画出那一帧
/// 中间状态。实测这条链要 8 轮左右才到位，取 12 留一档余量；每轮只是 `sendPostedEvents`
/// 一次，代价以微秒计。
inline constexpr int kStablePasses = 12;

/// 冻哪一块：**最近的滚动区视口**（滚动时真正被重画的是它），没有滚动区就退回顶层窗口。
///
/// 不冻"这个控件自己"是实测出来的：可见性 / 高度的变化会把"腾空的区域 + 位移的兄弟"
/// 分别标脏、各自成一次重绘，多层嵌套时中间那片区域会被分帧刷出来（看着就是闪）；
/// 冻在共同的祖先上，放开时 Qt 把整个区域一次原子更新。
inline QWidget *repaintHost(const QWidget *widget)
{
    for (QWidget *w = widget != nullptr ? widget->parentWidget() : nullptr; w != nullptr;
         w = w->parentWidget()) {
        if (auto *area = qobject_cast<QAbstractScrollArea *>(w)) {
            return area->viewport();
        }
        if (w->isWindow()) {
            return w;
        }
    }
    return nullptr;
}

/// 把挂起的**布局请求**当场处理到几何不再变化为止（上限只是防呆）。
///
/// 只抽 `LayoutRequest` 就够（实测：时间线那条链也是这一种事件走完的，不必放整个事件队列，
/// 于是也不会顺带把 `deleteLater` 放掉）。
inline void settleNow(const QPointer<QWidget> &widget)
{
    if (widget == nullptr) {
        return;
    }
    const auto signature = [widget]() {
        int sum = 0;
        for (const QWidget *w = widget.data(); w != nullptr; w = w->parentWidget()) {
            sum = sum * 131 + w->height();
        }
        return sum;
    };
    int current = signature();
    int stable = 0;
    for (int pass = 0; pass < 64; ++pass) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        if (widget == nullptr) {
            return; // 这一轮里它被换掉了（`deleteLater` 被放掉）：没什么可等的了
        }
        const int next = signature();
        stable = (next == current) ? stable + 1 : 0;
        current = next;
        if (stable >= kStablePasses) {
            break;
        }
    }
}

/// 「冻住 → 改 → 算完 → 放开」这一整套（调用方只给"改哪儿"）。
///
/// 已经冻着的宿主不再动它（重入时——比如整块重建自己就冻着——不能替别人解冻）。
/// 目标按 `QPointer` 拿：放挂起事件时控件可能被换掉。
template <typename Mutate>
void withoutIntermediateFrame(QWidget *widget, Mutate &&mutate)
{
    QPointer<QWidget> target = widget;
    QPointer<QWidget> host = repaintHost(widget);
    const bool hostUpdates = host != nullptr && host->updatesEnabled();
    if (host != nullptr) {
        host->setUpdatesEnabled(false);
    }
    mutate();
    settleNow(target);
    if (host != nullptr) {
        host->setUpdatesEnabled(hostUpdates); // 置回 true 时触发一次整块重绘
    }
}

} // namespace layout_settle
} // namespace jiwei
