// 滚动数字控件：NumberScroll。竖排 0..max 数字条 + 动画滚动 + 滚轮换值。
#pragma once

#include <QWidget>

class QPropertyAnimation;

namespace jiwei
{

enum class ScrollDirection
{
    Auto,
    Up,
    Down,
};

class NumberScroll : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal scrollOffset READ scrollOffset WRITE setScrollOffset)

public:
    explicit NumberScroll(int maxValue = 9, QWidget *parent = nullptr);

    int value() const { return m_value; }
    int maxValue() const { return m_maxValue; }

    /// 设置数值；animate=false 直接定位（对应 SetValueWithoutAnimation）。
    /// direction：滚动方向。Auto=按本位数值增减自行判断（滚轮/点按场景）；
    /// 计时走动时应传入按"两次总时间增减"判定的统一方向——整体增加所有位向上、
    /// 整体减少所有位向下；本位数值与方向相反（进位 9→0 / 借位 0→9）时经额外数字绕行。
    void setValue(int value, bool animate,
                  ScrollDirection direction = ScrollDirection::Auto);
    void setMaxValue(int maxValue);
    /// 可编辑性变化时立即重绘（运行中箭头按钮随之隐藏/显示）。
    void setEditable(bool editable)
    {
        if (m_editable != editable) {
            m_editable = editable;
            update();
        }
    }

signals:
    void valueChanged(int value);

protected:
    void paintEvent(QPaintEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    qreal scrollOffset() const { return m_offset; }
    void setScrollOffset(qreal offset) { m_offset = offset; update(); }
    /// 数字盒高（数字高=50，固定值不随字体度量变化）
    static constexpr int kDigitWidth = 40;  // 数字宽
    static constexpr int kDigitHeight = 50; // 数字高
    /// 上下箭头区高度（增加按钮/减少按钮高=20，仅可编辑时绘制）
    static constexpr int kArrowHeight = 20;
    /// 点按增减（按钮点击/按钮点击的循环语义）
    void step(int delta);

    int m_value = 0;
    int m_maxValue = 9;
    bool m_editable = true;
    qreal m_offset = 0.0;
    QPropertyAnimation *m_animation = nullptr;
};

} // namespace jiwei
