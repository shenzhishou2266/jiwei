// 浮在按钮上方的一句提示（听写的识别中 / 空结果 / 失败）：**不参与布局**，绝不改任何尺寸。
//
// 两种用法：
//   - `showAbove()`：一句话显示 4 秒（空结果、失败、前半段保留）；
//   - `showBusy()`：一直显示到 `endBusy()`，文字是「识别中」+ 逐渐增加的省略号（. → .. → ...，
//     循环），这就是识别中的动画——**不再在按钮上转圈**（用户点名）。
//
// 为什么要它：提示原先写在底排听写按钮旁边，文字一长就把整行往右撑——保存/取消跟着挪，
// 用户看到的是"识别失败把界面拉宽了"。这里把提示做成**覆盖层**：自己定位在按钮正上方
// （上方没地方就翻到下方），宽了换行，绝不改任何布局的尺寸。
//
// 它只是一块画字的 QLabel：父级要选**盖得住按钮上方那块区域**的控件（卡片或窗口），
// 不能是按钮所在的那一行——父级会裁剪子控件，放行里就只剩按钮那么高，字会被裁掉。
#pragma once

#include "theme/Theme.h"

#include <QLabel>
#include <QPointer>
#include <QTimer>

namespace jiwei
{

class FloatingHint : public QLabel
{
public:
    explicit FloatingHint(QWidget *parent = nullptr)
        : QLabel(parent)
    {
        setObjectName(QStringLiteral("jiweiFloatingHint"));
        // 不抢鼠标：它盖在哪都不能让下面的控件点不到。
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setWordWrap(true);
        setAlignment(Qt::AlignCenter);
        hide();
        m_timer.setSingleShot(true);
        m_timer.setInterval(4000);
        connect(&m_timer, &QTimer::timeout, this, &QWidget::hide);

        // 识别中的省略号：1 → 2 → 3 循环。间隔比"转一圈"慢，读起来像在等结果。
        m_anim.setInterval(350);
        connect(&m_anim, &QTimer::timeout, this, [this]() {
            if (m_anchor.isNull()) {
                hideNow();
                return;
            }
            m_dots = m_dots % 3 + 1;
            renderAt(m_anchor, m_base + QString(m_dots, QLatin1Char('.')));
        });
    }

    /// 静态提示：显示 4 秒。
    void showAbove(QWidget *anchor, const QString &text)
    {
        if (anchor == nullptr || parentWidget() == nullptr || text.isEmpty()) {
            return;
        }
        m_anim.stop();
        m_mode = Mode::Static;
        renderAt(anchor, text);
        m_timer.start();
    }

    /// 识别中：一直显示，省略号一点一点变多（1 → 2 → 3，循环），直到 `endBusy()`。
    void showBusy(QWidget *anchor, const QString &base)
    {
        if (anchor == nullptr || parentWidget() == nullptr || base.isEmpty()) {
            return;
        }
        m_timer.stop();
        m_mode = Mode::Busy;
        m_anchor = anchor;
        m_base = base;
        m_dots = 1;
        renderAt(anchor, base + QStringLiteral("."));
        m_anim.start();
    }

    /// 识别结束：只收起"识别中"这一档；已经换成静态结果提示的不动（结果紧接着就会显示）。
    void endBusy()
    {
        if (m_mode != Mode::Busy) {
            return;
        }
        m_anim.stop();
        hide();
        m_mode = Mode::Hidden;
    }

    /// 立刻收起（任何一档）。
    void hideNow()
    {
        m_timer.stop();
        m_anim.stop();
        m_mode = Mode::Hidden;
        hide();
    }

private:
    enum class Mode
    {
        Hidden,
        Static,
        Busy,
    };

    /// 摆一次：按当前主题定样式、按内容定宽（超了就换行）、居中在 `anchor` 上方。
    /// 省略号每加一个点都会再走一次（宽度变几个像素也要重新居中）。
    void renderAt(QWidget *anchor, const QString &text)
    {
        if (anchor == nullptr || parentWidget() == nullptr) {
            return;
        }
        // 主题可能刚换过：每次显示按当前主题重新取色（与设置页那几行同一做法）。
        setStyleSheet(QStringLiteral(
            "QLabel { color: %1; background-color: %2; border: 1px solid %3;"
            " border-radius: 8px; padding: 4px 8px; font-size: 11px; }")
                          .arg(Theme::current().textSecondary.name(),
                               Theme::current().cardBackground.name(),
                               Theme::current().borderColor.name()));
        setText(text);
        // 宽度：自然宽度与父级可用宽度取小；换行之后的重算交给 QLabel 的 heightForWidth。
        const int natural = fontMetrics().horizontalAdvance(text) + 24;
        const int maxWidth = qMax(120, parentWidget()->width() - 16);
        setFixedWidth(qMin(natural, maxWidth));
        adjustSize();

        const QPoint anchorTopLeft = anchor->mapTo(parentWidget(), QPoint(0, 0));
        const int centered = anchorTopLeft.x() + (anchor->width() - width()) / 2;
        const int maxX = qMax(0, parentWidget()->width() - width());
        const int x = qBound(0, centered, maxX);
        int y = anchorTopLeft.y() - height() - 6;
        if (y < 0) {
            // 上方被窗口边缘挡住：翻到按钮下方，仍不改布局。
            y = anchorTopLeft.y() + anchor->height() + 6;
        }
        move(x, y);
        show();
        raise();
    }

    Mode m_mode = Mode::Hidden;
    QPointer<QWidget> m_anchor;
    QString m_base;
    int m_dots = 1;
    QTimer m_timer;
    QTimer m_anim;
};

} // namespace jiwei
