// **最多 N 行、超出的在它自己那块里滚**的容器（用户点名的那条规矩，几处共用这一份）。
//
// 用它的地方：待存附件的预览区（缩略图排 + 附件行那一块）、行内编辑卡的两块、卡片正文下面
// 那两块。四处各写一遍"算多高、什么时候出滚动条"必然会分家，而分家是静默的
// （表现成"这一处能滚、那一处把内容裁掉"）。
//
// 规矩（内容 ≤ 上限时与**裸控件一模一样**）：
//   - 内容高度由调用方的 `prepare(width)` 给：它顺便把内容自己的高度按这个宽度钉好，
//     并返回"钉完有多高"（缩略图排按宽度算行数、附件行那一块按布局的最小高度算）；
//   - 容器高度 = `min(内容高度, 上限)`，上限 = 行数 × 行高；
//   - 只有真的超出时才出竖直滚动条（与列表同一根 `ThinScrollBar`）。
//
// **一次算准、不留反馈回路**：滚动条一出现视口就变窄、行数可能变多；按"当前视口宽度"反复重算
// 会在"有滚动条 / 没滚动条"之间来回抖（第一版这么写直接栈溢出 `0xC00000FD`）。所以这里按
// **两种宽度**各算一次、取较高的那个（保守一侧），再据此一次性定下"滚不滚 + 用哪个宽度"。
#pragma once

#include "controls/HoverEffects.h" // ThinScrollBar（与时间线列表同一根）
#include "theme/Theme.h"

#include <QScrollArea>
#include <QScrollBar>

#include <functional>

namespace jiwei
{

class CappedScrollArea : public QScrollArea
{
public:
    explicit CappedScrollArea(QWidget *parent = nullptr) : QScrollArea(parent)
    {
        setObjectName(QStringLiteral("jiweiCappedScrollArea"));
        setFrameShape(QFrame::NoFrame);
        // `widgetResizable(true)`：把内容拉到视口那么宽（流式布局才知道一行放几个）；
        // 内容自己的高度是**固定**的（由 `prepare` 钉），所以超出视口时滚动条就出来了。
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, this));
        setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
        Theme::setTransparentBackground(viewport());
        setVisible(false);
    }

    /// `content` 由调用方持有（这里只 `setWidget` 接管父子关系）。
    /// `prepare(width)`：按这个宽度把内容的高度钉好，并返回"内容有多高"。
    void setContent(QWidget *content, std::function<int(int)> prepare)
    {
        m_prepare = std::move(prepare);
        setWidget(content);
        refresh();
    }

    /// 内容退役：把当前内容**交回**调用方（不在这里 delete——调用方可能正从内容里某个控件的
    /// 槽里进来，得自己 `hide()` + `deleteLater()`），并把"没有内容"那一档摆好。
    QWidget *takeContent()
    {
        QWidget *content = takeWidget();
        m_prepare = nullptr;
        m_contentHeight = 0;
        setFixedHeight(0);
        setVisible(false);
        return content;
    }

    /// 最多显示几行 + 一行多高。
    void setMaxRows(int rows, int rowHeight)
    {
        m_maxRows = qMax(1, rows);
        m_rowHeight = qMax(1, rowHeight);
        refresh();
    }

    /// 内容变了、宽度变了都调它（重算高度与滚动条）。
    void refresh()
    {
        if (m_syncing || m_prepare == nullptr) {
            return;
        }
        m_syncing = true;
        const int wideWidth = qMax(1, viewport()->width());
        const int scrollBarWidth = verticalScrollBar() != nullptr
                                       ? verticalScrollBar()->sizeHint().width()
                                       : 0;
        const int narrowWidth = qMax(1, wideWidth - scrollBarWidth);
        const int neededWide = m_prepare(wideWidth);
        const int neededNarrow = m_prepare(narrowWidth);
        const bool scrolling = qMax(neededWide, neededNarrow) > maxHeight();
        m_contentHeight = m_prepare(scrolling ? narrowWidth : wideWidth);
        setFixedHeight(qMin(m_contentHeight, maxHeight()));
        setVisible(m_contentHeight > 0);
        m_syncing = false;
    }

    int maxHeight() const { return m_maxRows * m_rowHeight; }
    /// 探针：内容本身多高（> 上限就是"滚起来了"）。
    int contentHeight() const { return m_contentHeight; }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        refresh();
    }

private:
    std::function<int(int)> m_prepare;
    int m_maxRows = 3;
    int m_rowHeight = 88;
    int m_contentHeight = 0;
    bool m_syncing = false;
};

} // namespace jiwei
