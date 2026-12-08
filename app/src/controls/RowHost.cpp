#include "controls/RowHost.h"

#include <QScrollArea>
#include <QScrollBar>

namespace jiwei
{

RowHost::RowHost(QLayout *layout) : m_layout(layout) {}

void RowHost::setLayout(QLayout *layout)
{
    m_layout = layout;
}

int RowHost::scrollValueOf(QWidget *anywhere)
{
    // 一路向上找最近的外层滚动区：行容器与布局之间可能还夹着内容控件
    // （例如目标页的卡片在 content 里，content 才是滚动区的 widget）。
    for (QWidget *walk = anywhere; walk != nullptr; walk = walk->parentWidget()) {
        if (QScrollArea *area = qobject_cast<QScrollArea *>(walk->parentWidget())) {
            if (area->verticalScrollBar() != nullptr) {
                return area->verticalScrollBar()->value();
            }
        }
    }
    return 0;
}

void RowHost::setScrollValueOf(QWidget *anywhere, int value)
{
    for (QWidget *walk = anywhere; walk != nullptr; walk = walk->parentWidget()) {
        if (QScrollArea *area = qobject_cast<QScrollArea *>(walk->parentWidget())) {
            if (area->verticalScrollBar() != nullptr) {
                area->verticalScrollBar()->setValue(value);
                return;
            }
        }
    }
}

void RowHost::retire(QWidget *row)
{
    if (row == nullptr) {
        return;
    }
    if (m_layout != nullptr) {
        m_layout->removeWidget(row);
    }
    // 先 hide() 再脱离父级：只 removeWidget 的话控件仍是父控件的子控件；setParent(nullptr)
    // 会让它变成**顶层窗口**，而 deleteLater() 要等事件循环才真的销毁——中间这段时间旧行
    // 会作为独立小窗在屏幕上闪一下（时间线实测过：点"重置"时闪出 3 个 200x93 的顶层窗）。
    row->hide();
    row->setParent(nullptr);
    row->deleteLater();
}

void RowHost::retireNow(QWidget *row)
{
    if (row == nullptr) {
        return;
    }
    // 先从账上摘掉（池里指向它的那个主键），再退役。
    const QStringList keys = m_pool.keys();
    for (const QString &key : keys) {
        if (m_pool.value(key) == row) {
            m_pool.remove(key);
            m_claimed.remove(key);
        }
    }
    retire(row);
}

void RowHost::hideUnclaimed()
{
    const QStringList keys = m_pool.keys();
    for (const QString &key : keys) {
        if (m_claimed.contains(key)) {
            continue;
        }
        if (QWidget *row = m_pool.value(key)) {
            row->hide();
        }
    }
}

void RowHost::clear()
{
    const QStringList keys = m_pool.keys();
    for (const QString &key : keys) {
        retire(m_pool.take(key));
    }
    m_claimed.clear();
}

} // namespace jiwei
