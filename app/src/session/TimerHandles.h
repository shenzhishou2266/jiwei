// 全局共享的计时器句柄（单例番茄钟服务/计时服务）：
// 主页番茄钟页、计时器页与小组件窗读写同一组句柄，避免多窗状态分叉。
//
// 从 `appcontext.h` 抽出来，是为了让 `jiwei_session`（控制器与注册表）只依赖
// "计时句柄 + 四个接缝"，不再为了一个结构体包含整个 AppContext。
#pragma once

#include "data/Settings.h"

namespace jiwei
{

struct TimerHandles
{
    jiwei_pomodoro_handle *pomodoro = nullptr;
    jiwei_timer_handle *timer = nullptr;

    TimerHandles() = default;
    TimerHandles(const TimerHandles &) = delete;
    TimerHandles &operator=(const TimerHandles &) = delete;

    // 按当前设置创建（应用启动时调用一次）。
    void load() { reload(); }

    ~TimerHandles()
    {
        if (pomodoro != nullptr) {
            jiwei_pomodoro_free(pomodoro);
            pomodoro = nullptr;
        }
        if (timer != nullptr) {
            jiwei_timer_free(timer);
            timer = nullptr;
        }
    }

    // 设置变更后原地应用新设置。句柄地址不变，
    // 页面/小组件持有的指针始终有效：早期实现会在设置变更时 free + new 重建句柄，
    // 导致页面上缓存的指针悬空（页面重建时崩溃）。
    void reloadIfIdle() { reload(); }

private:
    void reload()
    {
        const AppSettings &settings = Settings::instance().current();
        if (pomodoro != nullptr) {
            jiwei_pomodoro_update_settings(pomodoro, settings.workDuration, settings.breakDuration,
                                           settings.longBreakDuration,
                                           settings.sessionsBeforeLongBreak);
        } else {
            pomodoro = jiwei_pomodoro_new(settings.workDuration, settings.breakDuration,
                                          settings.longBreakDuration,
                                          settings.sessionsBeforeLongBreak);
        }
        if (timer != nullptr) {
            jiwei_timer_update_settings(timer, settings.countdownDefaultDays,
                                        settings.countdownDefaultHours,
                                        settings.countdownDefaultMinutes,
                                        settings.countdownDefaultSeconds);
        } else {
            timer = jiwei_timer_new(settings.countdownDefaultDays, settings.countdownDefaultHours,
                                    settings.countdownDefaultMinutes,
                                    settings.countdownDefaultSeconds);
        }
    }
};

} // namespace jiwei
