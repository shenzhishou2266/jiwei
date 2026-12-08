// 流式布局：标准 Qt FlowLayout 示例的无信号版。
//
// 它是**几何**模块，不是"缩略图控件"的一部分：谁需要"一排东西按宽度折行"都可以用它。
// 原来与缩略图控件、输入框同住 `windows/timeline_images.h`（已拆开）。分开之后，只用到它的
// 控件（缩略图条、下拉面板）不必把整套缩略图与听写输入框编进来。
//
// 一条要紧的约定：**藏起来的不占位**。判据用 `QLayoutItem::isEmpty()`（隐藏的控件为空），
// 卡片收起时把多余缩略图 `hide()` 掉，靠的就是这一条——藏着的若还占格，卡片上会留下一排空洞。
#pragma once

#include <QLayout>
#include <QList>

namespace jiwei
{

class FlowLayout : public QLayout
{
public:
    explicit FlowLayout(QWidget *parent, int margin = 0, int hSpacing = 8, int vSpacing = 8);
    ~FlowLayout() override;

    void addItem(QLayoutItem *item) override;

    /// 在指定位置插入一个控件（候选 05b：缩略图排增量插入，已挂着的项不动）。
    /// 越界时钳到两端；等价于 `addWidget()` 的定位版本。
    void insertWidget(int index, QWidget *widget);

    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int width) const override;

    int count() const override;
    QLayoutItem *itemAt(int index) const override;
    QLayoutItem *takeAt(int index) override;

    void setGeometry(const QRect &rect) override;
    QSize sizeHint() const override;
    QSize minimumSize() const override;

private:
    int doLayout(const QRect &rect, bool testOnly) const;

    QList<QLayoutItem *> m_items;
    int m_hSpace = 8;
    int m_vSpace = 8;
};

} // namespace jiwei
