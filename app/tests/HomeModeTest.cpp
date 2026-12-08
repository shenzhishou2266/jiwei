// 首页三态（01）：模式状态与两条切换口径的纯测试。
//
// 不建窗口：页面（HomePage）只把 HomeModeState 的结果落到 QStackedWidget；小组件
// 打开路径也只问 homeModeForWidgetOpen() 该显式切到哪一态。这里钉住的三条正是
// 07 的 Answer 里最容易写回布尔判断的地方。
#include "pages/HomeMode.h"

#include <QTest>

using namespace jiwei;

class HomeModeTest : public QObject
{
    Q_OBJECT

private slots:
    void threeModesExist()
    {
        QCOMPARE(homeModeName(HomeMode::Pomodoro), QStringLiteral("pomodoro"));
        QCOMPARE(homeModeName(HomeMode::Timer), QStringLiteral("timer"));
        QCOMPARE(homeModeName(HomeMode::Alarm), QStringLiteral("alarm"));
    }

    void setModeChangesToEveryMode()
    {
        HomeModeState state;
        QCOMPARE(state.mode(), HomeMode::Pomodoro);
        state.setMode(HomeMode::Timer);
        QCOMPARE(state.mode(), HomeMode::Timer);
        state.setMode(HomeMode::Alarm);
        QCOMPARE(state.mode(), HomeMode::Alarm);
        state.setMode(HomeMode::Pomodoro);
        QCOMPARE(state.mode(), HomeMode::Pomodoro);
    }

    void switchTimerModeTogglesOnlyTheTwoTimerModes()
    {
        HomeModeState state;
        state.setMode(HomeMode::Pomodoro);
        state.switchTimerMode();
        QCOMPARE(state.mode(), HomeMode::Timer);
        state.switchTimerMode();
        QCOMPARE(state.mode(), HomeMode::Pomodoro);
    }

    void switchTimerModeFromAlarmEntersPomodoro()
    {
        HomeModeState state;
        state.setMode(HomeMode::Alarm);
        state.switchTimerMode();
        QCOMPARE(state.mode(), HomeMode::Pomodoro);
    }

    void showHomeTimerModeSetsExplicitMode()
    {
        // 小组件的两种模式 → 主页必须**显式**落到对应那一态，而不是比较当前态。
        QCOMPARE(homeModeForWidgetOpen(true), HomeMode::Pomodoro);
        QCOMPARE(homeModeForWidgetOpen(false), HomeMode::Timer);

        // 主页原本在闹钟页：小组件选计时器仍然回到计时器（07 的真问题）。
        HomeModeState state;
        state.setMode(HomeMode::Alarm);
        state.setMode(homeModeForWidgetOpen(false));
        QCOMPARE(state.mode(), HomeMode::Timer);

        // 反向：小组件选番茄钟，即使主页刚才不是计时器也要落到番茄钟。
        state.setMode(HomeMode::Timer);
        state.setMode(homeModeForWidgetOpen(true));
        QCOMPARE(state.mode(), HomeMode::Pomodoro);
    }
};

QTEST_APPLESS_MAIN(HomeModeTest)
#include "HomeModeTest.moc"
