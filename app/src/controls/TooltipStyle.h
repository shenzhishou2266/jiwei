// 悬停提示（QToolTip）在这套界面里的"黑条"问题的**唯一修法**。
//
// 病因不在颜色：`QTipLabel` 会把**被悬停控件自己的样式表**当成提示泡的样式表父级
// （Qt 的 `_q_stylesheet_parent`）。本仓很多小标签与按钮为了底色/字色写了一句
// `background: transparent; border: none;`——提示泡跟着继承成**透明**，在桌面上就是一条
// 黑条（时间线附件行的文件名标签上实测如此：黑色底 + 深灰字，几乎读不出来）。
//
// 做法：应用级事件过滤器接住 `QEvent::ToolTip`，按 Qt 原本的顺序取文案（从被悬停控件往上找
// **第一个**非空 tooltip），然后**不带 w** 弹提示（`QToolTip::showText(pos, text, nullptr)`）。
// 提示泡因此没有可继承的控件样式表，颜色只由主题那一份调色板决定
// （`QToolTip::setPalette`，见 `theme/Theme.cpp` 的 `Theme::apply`）。
//
// 为什么不是"把带样式表的控件上的 setToolTip 都删掉"：同一类小标签/按钮在四个页面与几个小窗里
// 都有，删一处漏一处就是"某个控件的提示又变黑条"——与 `windows/file_reveal.h` 收拢的
// 是同一类问题：**口径只留一份**。
#pragma once

#include <QApplication>
#include <QEvent>
#include <QHelpEvent>
#include <QObject>
#include <QString>
#include <QToolTip>
#include <QWidget>

namespace jiwei
{
namespace tooltip_style
{

/// 应用级悬停提示过滤器（见文件头）。
///
/// 提示泡的**位置/复用**仍归 `QToolTip`：文案变了就换内容并重新摆位；悬停到没有 tooltip 的
/// 地方时本过滤器返回 false，交给 Qt 默认那条路隐藏上一条。
class TooltipEventFilter : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip) {
            return false;
        }
        QWidget *widget = qobject_cast<QWidget *>(object);
        if (widget == nullptr) {
            return false;
        }
        // Qt 默认的取法：就近、第一个非空的那一句（子控件没有才落到整行那句）。
        QString text;
        for (QWidget *w = widget; w != nullptr; w = w->parentWidget()) {
            if (!w->toolTip().isEmpty()) {
                text = w->toolTip();
                break;
            }
        }
        if (text.isEmpty()) {
            return false; // 没有可弹的：交给默认路径（它会把上一条藏掉）
        }
        const auto *help = static_cast<QHelpEvent *>(event);
        QToolTip::showText(help->globalPos(), text, nullptr);
        return true; // 已处理：不再走"带 w"的默认路径（那条会继承控件样式表）
    }
};

/// 装一次（重复调用是 no-op）。在 `main` 里主题应用之后调用；测试可自己装。
inline void install()
{
    static TooltipEventFilter *filter = nullptr;
    if (filter != nullptr) {
        return;
    }
    filter = new TooltipEventFilter(QApplication::instance());
    QApplication::instance()->installEventFilter(filter);
}

} // namespace tooltip_style
} // namespace jiwei
