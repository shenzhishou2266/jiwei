#include "controls/FlowLayout.h"

#include <QLayoutItem>
#include <QRect>
#include <QWidget>

#include <utility>

namespace jiwei
{

FlowLayout::FlowLayout(QWidget *parent, int margin, int hSpacing, int vSpacing)
    : QLayout(parent)
    , m_hSpace(hSpacing)
    , m_vSpace(vSpacing)
{
    setContentsMargins(margin, margin, margin, margin);
}

FlowLayout::~FlowLayout()
{
    while (!m_items.isEmpty()) {
        delete m_items.takeFirst();
    }
}

void FlowLayout::addItem(QLayoutItem *item)
{
    m_items.append(item);
}

void FlowLayout::insertWidget(int index, QWidget *widget)
{
    if (widget == nullptr) {
        return;
    }
    addChildWidget(widget);
    m_items.insert(qBound(0, index, int(m_items.size())), new QWidgetItem(widget));
    invalidate();
}

Qt::Orientations FlowLayout::expandingDirections() const
{
    return {};
}

bool FlowLayout::hasHeightForWidth() const
{
    return true;
}

int FlowLayout::heightForWidth(int width) const
{
    return doLayout(QRect(0, 0, width, 0), true);
}

int FlowLayout::count() const
{
    return m_items.count();
}

QLayoutItem *FlowLayout::itemAt(int index) const
{
    return index >= 0 && index < m_items.count() ? m_items.at(index) : nullptr;
}

QLayoutItem *FlowLayout::takeAt(int index)
{
    return index >= 0 && index < m_items.count() ? m_items.takeAt(index) : nullptr;
}

void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    doLayout(rect, false);
}

QSize FlowLayout::sizeHint() const
{
    return minimumSize();
}

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (QLayoutItem *item : std::as_const(m_items)) {
        if (item->isEmpty()) {
            continue; // 藏起来的不诉求尺寸（见 doLayout 里那一条）
        }
        size = size.expandedTo(item->minimumSize());
    }
    const QMargins margins = contentsMargins();
    size += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    return size;
}

int FlowLayout::doLayout(const QRect &rect, bool testOnly) const
{
    int x = rect.x();
    int y = rect.y();
    int lineHeight = 0;

    for (QLayoutItem *item : std::as_const(m_items)) {
        // **藏起来的不占位**：卡片收起时把多余的缩略图 `hide()` 掉，靠的就是这一条
        // （藏着的控件若还占格，卡片上会留下一排空洞）。判据用 `isEmpty()`——它正是
        // Qt 判"这个项现在算不算数"的口径（隐藏的控件为空），与官方 FlowLayout 示例一致。
        if (item->isEmpty()) {
            continue;
        }
        const QSize itemSize = item->sizeHint();
        int nextX = x + itemSize.width() + m_hSpace;
        if (nextX - m_hSpace > rect.right() && lineHeight > 0) {
            x = rect.x();
            y = y + lineHeight + m_vSpace;
            nextX = x + itemSize.width() + m_hSpace;
            lineHeight = 0;
        }
        if (!testOnly) {
            item->setGeometry(QRect(QPoint(x, y), itemSize));
        }
        x = nextX;
        lineHeight = qMax(lineHeight, itemSize.height());
    }
    // 末尾不再加行间距：行间距只出现在两行之间，多算一个会让容器偏高一个间距
    // （预览项自身的 Margin 0,0,8,8 已经提供了下边距）。
    return y + lineHeight - rect.y();
}

} // namespace jiwei
