// "随内容长高的输入框"共用的光标跟随逻辑。
//
// 这类输入框（goals_dialogs.h 的 GoalMultilineEdit、controls/TimelineTextEdit.h 的 TimelineTextEdit）
// 都是：不显示自己的滚动条 + 按排版高度 setFixedHeight，让**外层** QScrollArea 把内容列
// 撑高来滚动。
//
// 这么做的副作用是：Qt 那条"光标移动 → 滚动容器把它带进视野"的内建逻辑挂在控件自己的
// 滚动条上，而这个控件根本没有滚动条，于是没有任何一方去滚外层——连着输入时，光标行跑到
// 视口下方，滚动条却停在原处，后面敲的字看不见（用户反馈的"视角一直在前面"）。
// 修法是在定高之后显式把光标行滚进视野，也就是下面这个函数。
#pragma once

#include <QLayout>
#include <QPoint>
#include <QRect>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <QWidget>

namespace jiwei
{

/// 找到包住 widget 的外层滚动区（没有则返回 nullptr：这类输入框自己不带滚动条，
/// 外层也没有滚动区时——比如快速记录窗——由 QTextEdit 自己滚动，不需要也不该干预）。
inline QScrollArea *enclosingScrollArea(QWidget *widget)
{
    for (QWidget *parent = widget != nullptr ? widget->parentWidget() : nullptr;
         parent != nullptr; parent = parent->parentWidget()) {
        if (auto *area = qobject_cast<QScrollArea *>(parent)) {
            return area;
        }
    }
    return nullptr;
}

/// 按当前排版高度重新定高，并在长高之后把光标带进视野（滚动到可见）。
///
/// 两件事必须按顺序做，缺一个都会出问题：
///  1) `updateGeometry()` + `layout()->activate()`——内容列高度归 QScrollArea 管，而它只在
///     收到内容控件的 LayoutRequest 时才重算。不 activate 就用旧几何算光标位置（实测只滚到
///     所需位置的一半）。
///  2) 位置**直接按内容控件坐标系**算，不要用 QScrollArea::ensureVisible：后者期望的是
///     "内容控件坐标系的矩形"，而光标矩形是相对本控件视口的，换算一错就是半个视口的偏差。
///
/// 判定与目标值都要算上**光标行自身高度**（只算 caret.bottom() 会正好差一行）。已经落在
/// 视口内时直接返回，所以内容没超出视口、或用户往上翻看时不会被无故拽动。
template <typename Edit>
void ensureCaretVisibleInScrollArea(Edit *edit)
{
    if (edit == nullptr) {
        return;
    }
    QScrollArea *area = enclosingScrollArea(edit);
    if (area == nullptr || area->widget() == nullptr || area->verticalScrollBar() == nullptr) {
        return;
    }
    // 先让内容列的布局算完，否则下面量到的是长高之前的旧位置
    area->widget()->updateGeometry();
    if (QLayout *layout = area->widget()->layout()) {
        layout->activate();
    }
    const QRect caret = edit->cursorRect(); // 相对本控件的视口
    if (!caret.isValid()) {
        return;
    }
    QWidget *content = area->widget();
    const int caretBottom = edit->mapTo(content, QPoint(0, 0)).y() + caret.bottom() + 1
                            + caret.height();
    const int viewportHeight = area->viewport()->height();
    QScrollBar *bar = area->verticalScrollBar();
    // 已经完整落在视口内（留 4px 余量，不要贴着下沿）就不动
    if (caretBottom + 4 <= bar->value() + viewportHeight) {
        return;
    }
    bar->setValue(qBound(bar->minimum(), caretBottom + 4 - viewportHeight, bar->maximum()));
}

} // namespace jiwei
