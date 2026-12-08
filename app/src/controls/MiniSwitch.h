// 34×20 的小开关：闹钟页的页总开关 / 单条启用，以及闹钟对话框里的「启用」。
//
// 自绘而不是 QCheckBox：与 06 的版式基线一致（绿色轨道 + 白色滑块），并且不依赖
// 系统样式。`lookDisabled` 只用于"时间无效，先修正时间"那种只读视觉。
#pragma once

#include <QAbstractButton>
#include <QPainter>

#include "theme/Theme.h"

namespace jiwei
{

class MiniSwitch : public QAbstractButton
{
public:
    explicit MiniSwitch(QWidget *parent = nullptr) : QAbstractButton(parent)
    {
        setCheckable(true);
        setFixedSize(34, 20);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(property("lookDisabled").toBool() ? 0.4 : 1.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(isChecked() ? Theme::color(ThemeColor::StatusGreen)
                                     : Theme::color(ThemeColor::BorderColor));
        painter.drawRoundedRect(rect(), 10, 10);
        constexpr qreal kKnob = 16.0;
        const qreal x = isChecked() ? width() - kKnob - 2.0 : 2.0;
        painter.setBrush(Qt::white);
        painter.drawEllipse(QRectF(x, 2.0, kKnob, kKnob));
    }
};

} // namespace jiwei
