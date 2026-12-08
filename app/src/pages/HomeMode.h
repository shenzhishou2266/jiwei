// 首页三种模式：番茄钟 / 计时器 / 闹钟。
//
// 这一层只有模式状态与两条切换口径，不碰控件、不碰会话句柄、不碰闹钟数据：
// 页面（HomePage）只把结果落到 QStackedWidget，小组件打开路径只问
// `homeModeForWidgetOpen()` 该显式切到哪一态。这样 HomeModeTest 可以不建
// 窗口就钉住三条分支（06 / 07 的 Answer）。
#pragma once

#include <QString>

namespace jiwei
{

enum class HomeMode
{
    Pomodoro,
    Timer,
    Alarm,
};

/// 模式名（探针报告与测试失败信息用；产品界面不显示这串）。
inline QString homeModeName(HomeMode mode)
{
    switch (mode) {
    case HomeMode::Pomodoro:
        return QStringLiteral("pomodoro");
    case HomeMode::Timer:
        return QStringLiteral("timer");
    case HomeMode::Alarm:
        return QStringLiteral("alarm");
    }
    return QString();
}

/// 小组件打开主窗时的落点：**显式**回它自己的计时模式。
///
/// 它不能用"当前是不是番茄钟"来比较：主页在闹钟时那个判断为 false，
/// 小组件选计时器会不切换、停在闹钟页（07 的 Answer）。
inline HomeMode homeModeForWidgetOpen(bool pomodoro)
{
    return pomodoro ? HomeMode::Pomodoro : HomeMode::Timer;
}

/// 首页模式状态。`switchTimerMode()` 只在番茄钟 / 计时器之间互换；
/// 从闹钟进入时落到番茄钟（首页那条"切换"入口没有第三种落点）。
class HomeModeState
{
public:
    HomeMode mode() const { return m_mode; }

    void setMode(HomeMode mode) { m_mode = mode; }

    void switchTimerMode()
    {
        m_mode = m_mode == HomeMode::Pomodoro ? HomeMode::Timer : HomeMode::Pomodoro;
    }

private:
    HomeMode m_mode = HomeMode::Pomodoro;
};

} // namespace jiwei
