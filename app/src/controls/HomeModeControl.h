// 首页右上角的 macOS 三点式模式控件（48×16）。
//
// 三个 16×16 可点区；选中点拉成 14×6 的 accent pill，未选中是 6px 圆点、悬停 8px。
// 无文字、无外框，逐点 tooltip「番茄钟 / 计时器 / 闹钟」。控件本身不知道页面，
// 只发 modeRequested(HomeMode)——模式切换仍由 HomePage 落栈。
#pragma once

#include <QWidget>

#include "pages/HomeMode.h"

class QMouseEvent;

namespace jiwei
{

class HomeModeControl : public QWidget
{
    Q_OBJECT

public:
    explicit HomeModeControl(QWidget *parent = nullptr);

    HomeMode mode() const { return m_mode; }
    void setMode(HomeMode mode);

signals:
    void modeRequested(jiwei::HomeMode mode);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    bool event(QEvent *event) override;

private:
    /// 点在哪个 16×16 段里；越界返回 -1。
    int indexAt(const QPoint &point) const;
    static QString tooltipFor(int index);

    HomeMode m_mode = HomeMode::Pomodoro;
    int m_hoverIndex = -1;
};

} // namespace jiwei
