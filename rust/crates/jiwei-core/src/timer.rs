//! 计时状态机：番茄钟与秒表/倒计时。逻辑与早期实现番茄钟服务 / 计时服务一致，
//! 时间推进由宿主每秒调用 [`PomodoroTimer::tick`] / [`GeneralTimer::tick`] 驱动。

use crate::model::{SessionType, TimerSessionType};

// ---- 番茄钟 ----

/// 番茄钟自然完成的信息：刚结束的会话类型与完整时长。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PomodoroCompletion
{
    /// true = 刚结束的是工作会话（对应 TimerSessionType::PomodoroFocus）
    pub was_work: bool,
    /// 该会话的完整时长（秒）
    pub duration_seconds: i32,
}

/// 番茄钟状态机。
#[derive(Debug, Clone)]
pub struct PomodoroTimer
{
    work_duration_min: i32,
    break_duration_min: i32,
    long_break_duration_min: i32,
    sessions_before_long_break: i32,

    minutes: i32,
    seconds: i32,
    is_active: bool,
    is_work_session: bool,
    /// 当前休息是否为长休息（决定进度分母与会话记录时长；长休息应单独计时）
    break_is_long: bool,
    completed_sessions: i32,

    /// 会话已进行秒数快照（用于手动停止时计算实际完成时长）
    session_started: bool,
    session_start_seconds: i32,

    /// 待处理的自然完成事件（take_completion 取走）
    pending_completion: Option<PomodoroCompletion>,

    /// 会话进行中（含暂停）时收到的时长变更：本段时长在开始时就已经定好了，改动只对
    /// **下一段**生效，所以先挂在这里，等本段结束（reset / 自然完成）时套用。
    pending_settings: Option<(i32, i32, i32, i32)>,
}

impl PomodoroTimer
{
    pub fn new(work_min: i32, break_min: i32, long_break_min: i32, sessions_before_long_break: i32) -> Self
    {
        let mut timer = Self {
            work_duration_min: work_min.max(1),
            break_duration_min: break_min.max(1),
            long_break_duration_min: long_break_min.max(1),
            sessions_before_long_break: sessions_before_long_break.max(1),
            minutes: 0,
            seconds: 0,
            is_active: false,
            is_work_session: true,
            break_is_long: false,
            completed_sessions: 0,
            session_started: false,
            session_start_seconds: 0,
            pending_completion: None,
            pending_settings: None,
        };
        timer.reset();
        timer
    }

    fn apply_durations(&mut self, durations: (i32, i32, i32, i32))
    {
        self.work_duration_min = durations.0;
        self.break_duration_min = durations.1;
        self.long_break_duration_min = durations.2;
        self.sessions_before_long_break = durations.3;
    }

    fn current_durations(&self) -> (i32, i32, i32, i32)
    {
        (self.work_duration_min, self.break_duration_min, self.long_break_duration_min,
         self.sessions_before_long_break)
    }

    /// 套用挂起的时长变更（只在"当前没有会话在进行"的时机调用）。
    fn flush_pending_durations(&mut self)
    {
        if let Some(pending) = self.pending_settings.take() {
            self.apply_durations(pending);
        }
    }

    fn session_total_seconds(&self) -> i32
    {
        let minutes = if self.is_work_session {
            self.work_duration_min
        } else if self.break_is_long {
            self.long_break_duration_min
        } else {
            self.break_duration_min
        };
        minutes * 60
    }

    /// 每秒调用；仅在活跃时推进。自然完成时内部完成切换并挂起完成事件。
    pub fn tick(&mut self)
    {
        if !self.is_active {
            return;
        }
        if self.seconds == 0 {
            if self.minutes == 0 {
                // 自然完成
                self.is_active = false;
                let was_work = self.is_work_session;
                let duration = self.session_total_seconds();
                self.pending_completion = Some(PomodoroCompletion {
                    was_work,
                    duration_seconds: duration,
                });

                // 本段已按旧时长算完记录：现在可以套用挂起的时长变更，下一段用新值
                self.flush_pending_durations();

                if was_work {
                    self.completed_sessions += 1;
                    self.break_is_long = self.completed_sessions % self.sessions_before_long_break == 0;
                    self.minutes = if self.break_is_long {
                        self.long_break_duration_min
                    } else {
                        self.break_duration_min
                    };
                    self.is_work_session = false;
                } else {
                    self.minutes = self.work_duration_min;
                    self.is_work_session = true;
                    self.break_is_long = false;
                }
                self.session_started = false;
                self.session_start_seconds = 0;
                self.seconds = 0;
                return;
            }
            self.minutes -= 1;
            self.seconds = 59;
        } else {
            self.seconds -= 1;
        }
    }

    /// 取走自然完成事件（存在即表示上一个 tick 完成了一个会话）。
    pub fn take_completion(&mut self) -> Option<PomodoroCompletion>
    {
        self.pending_completion.take()
    }

    pub fn is_active(&self) -> bool
    {
        self.is_active
    }

    pub fn is_work_session(&self) -> bool
    {
        self.is_work_session
    }

    pub fn completed_sessions(&self) -> i32
    {
        self.completed_sessions
    }

    pub fn minutes(&self) -> i32
    {
        self.minutes
    }

    pub fn seconds(&self) -> i32
    {
        self.seconds
    }

    /// 会话进度 0.0-1.0。
    pub fn progress(&self) -> f64
    {
        let total = self.session_total_seconds();
        if total <= 0 {
            return 0.0;
        }
        let remaining = self.minutes * 60 + self.seconds;
        ((total - remaining) as f64 / total as f64).clamp(0.0, 1.0)
    }

    /// MM:SS 显示。
    pub fn time_display(&self) -> String
    {
        format!("{:02}:{:02}", self.minutes, self.seconds)
    }

    pub fn toggle_play_pause(&mut self)
    {
        if self.is_active {
            self.stop();
        } else {
            self.start();
        }
    }

    pub fn start(&mut self)
    {
        if !self.is_active {
            if !self.session_started {
                // 会话开始快照：已进行秒数
                self.session_start_seconds = self.session_total_seconds() - (self.minutes * 60 + self.seconds);
                self.session_started = true;
            }
            self.is_active = true;
        }
    }

    pub fn stop(&mut self)
    {
        self.is_active = false;
    }

    /// 手动停止并返回实际完成秒数（<=0 时返回 None，无需记录）。
    /// 停止计时并记录（不含记录本身，记录由调用方执行）。
    pub fn take_stop_elapsed(&mut self) -> Option<(i32, bool)>
    {
        if !self.session_started && !self.is_active {
            return None;
        }
        let total = self.session_total_seconds();
        let mut actual = total - (self.minutes * 60 + self.seconds);
        if self.session_started {
            actual -= self.session_start_seconds;
        }
        self.stop();
        self.session_started = false;
        self.session_start_seconds = 0;
        (actual > 0).then_some((actual, self.is_work_session))
    }

    /// 重置为当前会话类型的默认时长。
    ///
    /// 重置会结束"当前这一档"会话：长休息重置后回到**普通休息**。`break_is_long` 必须
    /// 一并清掉，否则显示取的是普通休息时长、`session_total_seconds()`（进度分母与
    /// 停止/自然完成的记录时长）仍按长休息算——手动停止会多记一截，自然完成会记满
    /// 长休息时长。
    pub fn reset(&mut self)
    {
        // 本段结束：把进行中收到的时长变更套用上（下一段用新值）
        self.flush_pending_durations();
        self.stop();
        self.session_started = false;
        self.session_start_seconds = 0;
        if self.is_work_session {
            self.minutes = self.work_duration_min;
        } else {
            self.break_is_long = false;
            self.minutes = self.break_duration_min;
        }
        self.seconds = 0;
    }

    /// 切到专注。
    ///
    /// **已经在专注、且会话进行中或暂停中时什么都不做**：页面上"专注"按钮是可勾选的，
    /// 点已选中的那一颗仍会触发 `clicked`；若无条件 stop + reset，跑到一半的番茄钟会被
    /// 清掉。空闲时保持原行为（重置为专注默认时长）——"空闲点一下重新开始"的手感不变。
    ///
    /// 工作/休息之间的**自然完成切换在 `tick` 内部完成**，不走这个入口，因此这条守卫
    /// 不影响自动切换；`WidgetWindow` 的模式按钮也只在"当前是另一侧"时才调这里。
    pub fn switch_to_work(&mut self)
    {
        if self.is_work_session && (self.is_active || self.session_started) {
            return;
        }
        self.stop();
        self.session_started = false;
        self.session_start_seconds = 0;
        self.is_work_session = true;
        self.break_is_long = false;
        self.reset();
    }

    /// 切到休息（语义同 [`Self::switch_to_work`]：已在休息且会话进行中/暂停中时 no-op）。
    pub fn switch_to_break(&mut self)
    {
        if !self.is_work_session && (self.is_active || self.session_started) {
            return;
        }
        self.stop();
        self.session_started = false;
        self.session_start_seconds = 0;
        self.is_work_session = false;
        self.break_is_long = false; // 手动切换为普通休息
        self.reset();
    }

    /// 应用设置里的番茄钟时长。
    ///
    /// 语义（用户确认过的行为）：
    /// - 与时长无关的设置变更（音量/白噪音/主题/存储路径…）不该动计时器——各设置项只影响
    ///   自己控制的部分，所以值没变时直接返回，连 `reset()` 都不做（否则暂停中的会话会被
    ///   重置，进度白丢）。
    /// - 有时长变更、但当前有会话在进行（**进行中或暂停都算**）：本段时长在开始时就已经
    ///   定好了（进度分母与实际完成时长都按它算），改动只挂起，等本段结束再生效。
    /// - 空闲：立即套用并重置显示（新时长对下一段生效）。
    pub fn update_settings(&mut self, work_min: i32, break_min: i32, long_break_min: i32, sessions_before_long_break: i32)
    {
        let requested = (work_min.max(1), break_min.max(1), long_break_min.max(1),
                         sessions_before_long_break.max(1));
        if requested == self.current_durations() {
            self.pending_settings = None;
            return;
        }
        if self.is_active || self.session_started {
            self.pending_settings = Some(requested);
            return;
        }
        self.apply_durations(requested);
        self.reset();
    }
}

// ---- 秒表 / 倒计时 ----

/// 倒计时自然完成的信息。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct GeneralCompletion
{
    /// 完成的秒数（等于会话开始时的总时长）
    pub elapsed_seconds: i32,
}

type Part = i32;

/// 秒表/倒计时状态机。
#[derive(Debug, Clone)]
pub struct GeneralTimer
{
    /// 倒计时设定时长：手动拨动表盘会更新。
    /// 与设置默认值分离：空闲重置会从设置重载默认值并覆盖本字段（从设置读取倒计时）。
    countdown_duration: (Part, Part, Part, Part),
    /// 设置里的倒计时默认值。
    countdown_settings: (Part, Part, Part, Part),
    display: (Part, Part, Part, Part),
    is_active: bool,
    is_stopwatch_mode: bool,
    session_started: bool,
    /// 本次 start 时的显示快照
    start_snapshot: (Part, Part, Part, Part),
    /// 会话开始时的显示快照（用于计算完成时长）
    session_start: (Part, Part, Part, Part),
    pending_completion: Option<GeneralCompletion>,
}

fn to_total(parts: (Part, Part, Part, Part)) -> i32
{
    parts.0 * 86400 + parts.1 * 3600 + parts.2 * 60 + parts.3
}

fn from_total(total: i32) -> (Part, Part, Part, Part)
{
    (total / 86400, total % 86400 / 3600, total % 3600 / 60, total % 60)
}

impl GeneralTimer
{
    pub fn new(countdown_days: Part, countdown_hours: Part, countdown_minutes: Part, countdown_seconds: Part) -> Self
    {
        let mut timer = Self {
            countdown_duration: (countdown_days, countdown_hours, countdown_minutes, countdown_seconds),
            countdown_settings: (countdown_days, countdown_hours, countdown_minutes, countdown_seconds),
            display: (0, 0, 0, 0),
            is_active: false,
            is_stopwatch_mode: true,
            session_started: false,
            start_snapshot: (0, 0, 0, 0),
            session_start: (0, 0, 0, 0),
            pending_completion: None,
        };
        timer.switch_to_stopwatch(None);
        timer
    }

    /// 每秒调用；仅在活跃时推进。
    pub fn tick(&mut self)
    {
        if !self.is_active {
            return;
        }
        if self.is_stopwatch_mode {
            let (mut days, mut hours, mut minutes, mut seconds) = self.display;
            seconds += 1;
            if seconds == 60 {
                seconds = 0;
                minutes += 1;
            }
            if minutes == 60 {
                minutes = 0;
                hours += 1;
            }
            if hours == 24 {
                hours = 0;
                days += 1;
            }
            self.display = (days, hours, minutes, seconds);
        } else {
            let (d, h, m, s) = self.display;
            if d == 0 && h == 0 && m == 0 && s == 0 {
                // 倒计时自然完成
                self.is_active = false;
                let elapsed = to_total(self.session_start);
                self.pending_completion = Some(GeneralCompletion { elapsed_seconds: elapsed });
                self.session_started = false;
                self.session_start = (0, 0, 0, 0);
                return;
            }
            let total = to_total(self.display) - 1;
            self.display = from_total(total);
        }
    }

    /// 取走倒计时自然完成事件。
    pub fn take_completion(&mut self) -> Option<GeneralCompletion>
    {
        self.pending_completion.take()
    }

    pub fn is_active(&self) -> bool
    {
        self.is_active
    }

    /// 是否存在进行中的会话（暂停也算）。
    pub fn is_session_started(&self) -> bool
    {
        self.session_started
    }

    pub fn is_stopwatch_mode(&self) -> bool
    {
        self.is_stopwatch_mode
    }

    pub fn time_parts(&self) -> (Part, Part, Part, Part)
    {
        self.display
    }

    pub fn total_seconds(&self) -> i32
    {
        to_total(self.display)
    }

    pub fn toggle_play_pause(&mut self)
    {
        if self.is_active {
            self.stop();
        } else {
            self.start();
        }
    }

    pub fn start(&mut self)
    {
        if !self.is_active {
            self.start_snapshot = self.display;
            if !self.session_started {
                self.session_start = self.display;
                self.session_started = true;
            }
            self.is_active = true;
        }
    }

    pub fn stop(&mut self)
    {
        self.is_active = false;
    }

    /// 手动停止并返回 (实际完成秒数, TimerSessionType)；无需记录时返回 None。
    /// 停止计时并记录。
    pub fn take_stop_elapsed(&mut self) -> Option<(i32, TimerSessionType)>
    {
        if !self.session_started && !self.is_active {
            return None;
        }
        let timer_type = if self.is_stopwatch_mode {
            TimerSessionType::Stopwatch
        } else {
            TimerSessionType::Countdown
        };
        let elapsed = if self.is_stopwatch_mode {
            to_total(self.display) - to_total(self.session_start)
        } else {
            to_total(self.session_start) - to_total(self.display)
        };
        self.stop();
        self.session_started = false;
        (elapsed > 0).then_some((elapsed, timer_type))
    }

    /// 重置（语义按当前设计：会话中回到会话起点，空闲时回到初始值）。
    pub fn reset(&mut self)
    {
        let had_active_session = self.session_started;
        let saved_start = self.session_start;
        self.stop();
        self.session_started = false;
        self.session_start = (0, 0, 0, 0);
        if self.is_stopwatch_mode {
            self.display = if had_active_session { saved_start } else { (0, 0, 0, 0) };
        } else if had_active_session {
            // 会话进行中：回到手动调整的倒计时值
            self.display = self.countdown_duration;
        } else {
            // 空闲：从设置重载默认值并覆盖手动调整值
            self.countdown_duration = self.countdown_settings;
            self.display = self.countdown_settings;
        }
    }

    /// 切换到秒表模式；秒表可从目标的累计时长起步（全局目标传 None）。
    ///
    /// **已经处于秒表模式时什么都不做**：页面上"计时"按钮是可勾选的，点已选中的那一个
    /// 仍会触发 `clicked`；若无条件 stop + 重置显示，跑到一半的会话会被清掉。
    pub fn switch_to_stopwatch(&mut self, seed_seconds: Option<i32>)
    {
        if self.is_stopwatch_mode {
            return;
        }
        self.stop();
        self.session_started = false;
        self.session_start = (0, 0, 0, 0);
        self.is_stopwatch_mode = true;
        self.display = from_total(seed_seconds.unwrap_or(0));
    }

    /// 切换到倒计时模式（已经处于倒计时模式时什么都不做，理由同上）。
    pub fn switch_to_countdown(&mut self)
    {
        if !self.is_stopwatch_mode {
            return;
        }
        self.stop();
        self.session_started = false;
        self.session_start = (0, 0, 0, 0);
        self.is_stopwatch_mode = false;
        // 从设置里的默认倒计时时长起算：这样"倒计时暂停期间改了默认值 → 切到秒表再切回
        // 倒计时"拿到的也是新值。拨号只在倒计时模式下写 countdown_duration（见
        // TimerPage::applyScrollerValues），秒表模式不会改它，所以不会覆盖用户的手动调整。
        self.countdown_duration = self.countdown_settings;
        self.display = self.countdown_duration;
    }

    /// 设置倒计时默认值；非秒表且空闲时同步显示。
    pub fn set_countdown_time(&mut self, days: Part, hours: Part, minutes: Part, seconds: Part)
    {
        self.countdown_duration = (days, hours, minutes, seconds);
        if !self.is_stopwatch_mode && !self.is_active {
            self.display = self.countdown_duration;
        }
    }

    /// 设置页保存后应用倒计时默认值。
    ///
    /// 语义与番茄钟一致：
    /// - 默认值没变（音量/白噪音/主题之类的变更）→ 直接返回，不动计时器；
    /// - 倒计时模式且有会话在进行（**进行中或暂停都算**）→ 本段时长与剩余时间保持不变，
    ///   新默认值挂在 countdown_settings 上，等本段结束（reset 的空闲分支）或下次切到
    ///   倒计时时生效；
    /// - 其余情况（空闲倒计时 / 秒表模式）→ 立即同步默认值，切到倒计时或重置即用新值。
    pub fn update_countdown_settings(&mut self, days: Part, hours: Part, minutes: Part, seconds: Part)
    {
        let requested = (days, hours, minutes, seconds);
        if requested == self.countdown_settings {
            return;
        }
        self.countdown_settings = requested;
        if !self.is_stopwatch_mode && (self.is_active || self.session_started) {
            return;
        }
        self.countdown_duration = self.countdown_settings;
        if !self.is_stopwatch_mode {
            self.display = self.countdown_settings;
        }
    }

    /// 设置当前显示时间（仅空闲时生效）。
    ///
    /// "空闲"指**没有进行中的会话**：暂停中的 `is_active` 为 false，但 `session_start`
    /// 仍是本段的起点，这时改显示会让停止/恢复算出的 elapsed 对不上（可能为负而被丢弃）。
    pub fn set_current_time(&mut self, days: Part, hours: Part, minutes: Part, seconds: Part)
    {
        if !self.is_active && !self.session_started {
            self.display = (days, hours, minutes, seconds);
        }
    }

    /// 选定目标时把秒表显示设为目标累计时长（当前目标赋值时的秒表分支）。
    ///
    /// 只在该显示**没有进行中的会话**时生效：暂停中换目标若重新播种，`session_start`
    /// 仍是旧目标那一段的起点，恢复/停止时的 elapsed 会算成负数而被丢掉。
    pub fn seed_from_total_seconds(&mut self, total: i32)
    {
        if !self.is_active && !self.session_started && self.is_stopwatch_mode {
            self.display = from_total(total);
        }
    }
}

/// 会话对应的 SessionType（休息会话 → Break，其余 → Focus）。
pub fn session_type_of(timer_type: TimerSessionType) -> SessionType
{
    if timer_type == TimerSessionType::PomodoroBreak {
        SessionType::Break
    } else {
        SessionType::Focus
    }
}

#[cfg(test)]
mod tests
{
    use super::*;

    #[test]
    fn pomodoro_counts_down_and_completes()
    {
        let mut timer = PomodoroTimer::new(1, 1, 1, 1); // 全部 1 分钟，便于测试
        assert_eq!(timer.time_display(), "01:00");
        timer.start();
        // 语义：显示到 00:00 后的下一个 tick 才触发完成
        for _ in 0..61 {
            timer.tick();
        }
        assert!(!timer.is_active());
        let completion = timer.take_completion().expect("应产生完成事件");
        assert!(completion.was_work);
        assert_eq!(completion.duration_seconds, 60);
        // 自动切换到休息
        assert!(!timer.is_work_session());
        assert_eq!(timer.time_display(), "01:00");
        assert_eq!(timer.completed_sessions(), 1);
    }

    #[test]
    fn pomodoro_long_break_every_n_sessions()
    {
        let mut timer = PomodoroTimer::new(1, 1, 5, 2); // 每 2 个番茄 → 长休息 5 分钟
        timer.start();
        for _ in 0..61 {
            timer.tick();
        }
        let _ = timer.take_completion();
        assert!(!timer.is_work_session());
        assert_eq!(timer.minutes(), 1); // 第 1 个之后是普通休息

        // 切回工作并完成第 2 个 → 长休息
        timer.switch_to_work();
        timer.start();
        for _ in 0..61 {
            timer.tick();
        }
        let _ = timer.take_completion();
        assert_eq!(timer.minutes(), 5); // 长休息
        assert_eq!(timer.completed_sessions(), 2);

        // 长休息自然完成：记录完整的长休息时长（5 分钟，而非普通休息的 1 分钟）
        timer.start();
        for _ in 0..301 {
            timer.tick();
        }
        let completion = timer.take_completion().expect("长休息应自然完成");
        assert!(!completion.was_work);
        assert_eq!(completion.duration_seconds, 5 * 60);
    }

    /// `PomodoroPage` 的"专注/休息"按钮：点已选中的那一颗不能重置进行中/暂停中的会话；
    /// 空闲时仍保持原行为（点一下回到该模式默认时长，即"空闲点一下重新开始"的手感）。
    #[test]
    fn pomodoro_current_mode_switch_keeps_live_session()
    {
        // 专注：运行中点"专注"→ 不停表、不重置
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.start();
        for _ in 0..60 {
            timer.tick();
        }
        timer.switch_to_work();
        assert!(timer.is_active(), "运行中点当前模式不应停表");
        assert_eq!(timer.time_display(), "24:00", "进度不被重置");

        // 暂停中点"专注"→ 仍保持暂停与原读数
        timer.toggle_play_pause();
        timer.switch_to_work();
        assert!(!timer.is_active());
        assert_eq!(timer.time_display(), "24:00");

        // 本段结束（空闲）点"专注"→ 回到默认时长
        timer.take_stop_elapsed();
        timer.switch_to_work();
        assert_eq!(timer.time_display(), "25:00");

        // 休息：运行/暂停中点"休息"同样不重置
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.switch_to_break();
        timer.start();
        for _ in 0..60 {
            timer.tick();
        }
        timer.switch_to_break();
        assert!(timer.is_active(), "运行中点当前模式不应停表");
        assert_eq!(timer.time_display(), "04:00", "进度不被重置");

        timer.toggle_play_pause();
        timer.switch_to_break();
        assert!(!timer.is_active());
        assert_eq!(timer.time_display(), "04:00");

        // 空闲点"休息"→ 回到普通休息默认时长
        timer.take_stop_elapsed();
        timer.switch_to_break();
        assert_eq!(timer.time_display(), "05:00");
    }

    #[test]
    fn update_settings_applies_when_idle_only()
    {
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.update_settings(30, 6, 20, 3);
        assert_eq!(timer.minutes(), 30); // 空闲：立即应用并重置显示
        timer.start();
        for _ in 0..60 {
            timer.tick();
        }
        let before = (timer.minutes(), timer.seconds());
        timer.update_settings(50, 6, 20, 3); // 运行中：忽略
        assert_eq!((timer.minutes(), timer.seconds()), before);
        // 运行中不改变时长：实际完成时长仍按旧分母计算
        let (elapsed, _) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 60);
        // 停止后再次应用生效
        timer.update_settings(50, 6, 20, 3);
        assert_eq!(timer.minutes(), 50);
    }

    #[test]
    fn long_break_partial_stop_records_against_long_duration()
    {
        let mut timer = PomodoroTimer::new(1, 1, 5, 1); // 第 1 个番茄后就是长休息
        timer.start();
        for _ in 0..61 {
            timer.tick();
        }
        let _ = timer.take_completion();
        assert_eq!(timer.minutes(), 5);

        timer.start();
        for _ in 0..120 {
            timer.tick(); // 已进行 2 分钟
        }
        let (elapsed, was_work) = timer.take_stop_elapsed().expect("应记录");
        assert!(!was_work);
        assert_eq!(elapsed, 120);
    }

    /// 长休息重置 = 结束"这一档"：回到普通休息，显示、进度分母与记录时长必须同源。
    /// 此前 reset 只把 minutes 改成普通休息时长、没清 break_is_long，走 2 分钟再停止
    /// 会按 10 分钟的长休息记（自然完成也会记满长休息时长）。
    #[test]
    fn long_break_reset_returns_to_short_break()
    {
        let mut timer = PomodoroTimer::new(1, 2, 10, 1); // 第 1 个番茄后是 10 分钟长休息
        timer.start();
        for _ in 0..61 {
            timer.tick();
        }
        let _ = timer.take_completion();
        assert_eq!(timer.minutes(), 10, "自然完成后进入长休息");

        timer.reset();
        assert_eq!(timer.time_display(), "02:00", "重置结束这一档长休息");
        assert!(!timer.break_is_long);
        assert!((timer.progress() - 0.0).abs() < 1e-6);

        // 手动停止：只记实际走过的 2 分钟
        timer.start();
        for _ in 0..120 {
            timer.tick();
        }
        let (elapsed, was_work) = timer.take_stop_elapsed().expect("应记录");
        assert!(!was_work);
        assert_eq!(elapsed, 120);
    }

    /// 长休息重置后的"自然完成"也只记普通休息时长。
    #[test]
    fn long_break_reset_natural_completion_records_short_break()
    {
        let mut timer = PomodoroTimer::new(1, 2, 10, 1);
        timer.start();
        for _ in 0..61 {
            timer.tick();
        }
        let _ = timer.take_completion();
        timer.reset();

        timer.start();
        for _ in 0..121 {
            timer.tick();
        }
        let completion = timer.take_completion().expect("普通休息应自然完成");
        assert!(!completion.was_work);
        assert_eq!(completion.duration_seconds, 2 * 60);
    }

    #[test]
    fn pomodoro_stop_elapsed_accounts_for_snapshot()
    {
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.start();
        for _ in 0..600 {
            timer.tick();
        } // 已进行 10 分钟
        timer.stop();
        timer.start(); // 暂停后再继续
        for _ in 0..60 {
            timer.tick();
        } // 又 1 分钟
        let (elapsed, was_work) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 11 * 60);
        assert!(was_work);
    }

    #[test]
    fn stopwatch_ticks_and_records_elapsed()
    {
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.start();
        for _ in 0..90 {
            timer.tick();
        }
        assert_eq!(timer.time_parts(), (0, 0, 1, 30));
        let (elapsed, timer_type) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 90);
        assert_eq!(timer_type, TimerSessionType::Stopwatch);
    }

    #[test]
    fn stopwatch_seeds_from_goal_elapsed()
    {
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.seed_from_total_seconds(3661);
        assert_eq!(timer.time_parts(), (0, 1, 1, 1));
    }

    /// 点已选中的模式按钮（`TimerPage` 两个 checkable 按钮）不该停表、清显示：
    /// 已经处于目标模式时 `switch_to_*` 是 no-op。此前无条件 stop + 重置显示，
    /// 倒计时走到 20 分钟点一下已选中的"倒计时"就归零且不记录。
    #[test]
    fn switching_to_current_mode_keeps_running_countdown()
    {
        let mut timer = GeneralTimer::new(0, 0, 30, 0);
        timer.switch_to_countdown();
        timer.start();
        for _ in 0..1200 {
            timer.tick(); // 走到 10:00
        }
        timer.switch_to_countdown(); // 点一下已选中的"倒计时"
        assert!(timer.is_active(), "仍应在跑");
        assert_eq!(timer.time_parts(), (0, 0, 10, 0), "进度不被归零");
        let (elapsed, timer_type) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 1200);
        assert_eq!(timer_type, TimerSessionType::Countdown);
    }

    /// 暂停中的秒表点已选中的"计时"同样是 no-op：暂停区间不能被清掉。
    #[test]
    fn switching_to_current_mode_keeps_paused_stopwatch()
    {
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.start();
        for _ in 0..90 {
            timer.tick();
        }
        timer.toggle_play_pause(); // 暂停在 1:30
        timer.switch_to_stopwatch(Some(3600)); // 点一下已选中的"计时"
        assert!(!timer.is_active(), "仍应暂停");
        assert_eq!(timer.time_parts(), (0, 0, 1, 30), "暂停中的读数不被重播种");
        let (elapsed, timer_type) = timer.take_stop_elapsed().expect("暂停区间应保留");
        assert_eq!(elapsed, 90);
        assert_eq!(timer_type, TimerSessionType::Stopwatch);
    }

    /// 暂停中换目标：不重新播种，旧 `session_start` 与显示保持一致，
    /// 恢复/停止时的 elapsed 不会变负而被丢弃。
    #[test]
    fn paused_stopwatch_ignores_goal_seed()
    {
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.seed_from_total_seconds(3600); // 从目标累计 1 小时起步
        timer.start();
        for _ in 0..90 {
            timer.tick();
        }
        timer.toggle_play_pause();
        timer.seed_from_total_seconds(1800); // 换到累计 30 分钟的目标：旧实现会把显示压低
        assert_eq!(timer.time_parts(), (0, 1, 1, 30), "暂停中不重播种");

        timer.toggle_play_pause();
        for _ in 0..30 {
            timer.tick();
        }
        let (elapsed, _) = timer.take_stop_elapsed().expect("暂停区间应保留");
        assert_eq!(elapsed, 120);
    }

    /// `set_current_time` 与 `seed_from_total_seconds` 同一档：暂停中也不是"空闲"。
    #[test]
    fn paused_stopwatch_rejects_direct_time_set()
    {
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.start();
        for _ in 0..30 {
            timer.tick();
        }
        timer.toggle_play_pause();
        timer.set_current_time(0, 0, 0, 5);
        assert_eq!(timer.time_parts(), (0, 0, 0, 30));

        timer.toggle_play_pause();
        for _ in 0..30 {
            timer.tick();
        }
        let (elapsed, _) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 60);
    }

    #[test]
    fn countdown_completes_and_reports_session_start_total()
    {
        let mut timer = GeneralTimer::new(0, 0, 0, 3);
        timer.switch_to_countdown();
        timer.start();
        for _ in 0..4 {
            timer.tick();
        }
        let completion = timer.take_completion().expect("倒计时应完成");
        assert_eq!(completion.elapsed_seconds, 3);
        assert!(!timer.is_active());
        // 完成后暂停中再 stop 不应重复记录
        assert!(timer.take_stop_elapsed().is_none());
    }

    #[test]
    fn countdown_partial_stop_records_elapsed()
    {
        let mut timer = GeneralTimer::new(0, 0, 10, 0);
        timer.switch_to_countdown();
        timer.start();
        for _ in 0..120 {
            timer.tick();
        } // 剩 8 分钟
        let (elapsed, timer_type) = timer.take_stop_elapsed().expect("应记录");
        assert_eq!(elapsed, 120);
        assert_eq!(timer_type, TimerSessionType::Countdown);
    }

    #[test]
    fn reset_semantics_are_stable()
    {
        // 秒表：会话中重置回会话起点，空闲重置为 0
        let mut timer = GeneralTimer::new(0, 0, 5, 0);
        timer.seed_from_total_seconds(600);
        timer.start();
        for _ in 0..30 {
            timer.tick();
        }
        timer.reset();
        assert_eq!(timer.total_seconds(), 600); // 回到会话起点
        timer.reset();
        assert_eq!(timer.total_seconds(), 0); // 空闲重置为 0

        // 倒计时：重置回默认值
        let mut cd = GeneralTimer::new(0, 0, 10, 0);
        cd.switch_to_countdown();
        cd.start();
        for _ in 0..30 {
            cd.tick();
        }
        cd.reset();
        assert_eq!(cd.total_seconds(), 600);
    }

    /// 与时长无关的设置变更（音量/白噪音/主题…）不该动计时器：值没变时连暂停中的会话
    /// 都不能被重置（此前 update_settings 无条件 reset，暂停中的进度会被设置页的任意
    /// 一次保存清掉）。
    #[test]
    fn unrelated_settings_change_keeps_paused_pomodoro_intact()
    {
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.start();
        for _ in 0..60 {
            timer.tick(); // 走 1 分钟
        }
        timer.toggle_play_pause(); // 暂停（is_active=false，会话仍在进行）
        assert_eq!(timer.minutes(), 24);

        timer.update_settings(25, 5, 15, 4); // 各值都没变 = 音量之类的变更

        assert_eq!(timer.minutes(), 24, "暂停中的会话不应被重置");
        assert_eq!(timer.seconds(), 0);
        // 恢复后仍能接上，且进度分母还是本段开始时的 25 分钟
        timer.toggle_play_pause();
        for _ in 0..60 {
            timer.tick();
        }
        assert_eq!(timer.minutes(), 23);
        assert!((timer.progress() - 120.0 / (25.0 * 60.0)).abs() < 1e-6);
    }

    /// 时长变更只对下一段生效：进行中/暂停中的本段保持原时长（分母与实际完成时长都按它算）。
    #[test]
    fn duration_change_applies_to_next_pomodoro_session()
    {
        let mut timer = PomodoroTimer::new(25, 5, 15, 4);
        timer.start();
        for _ in 0..60 {
            timer.tick();
        }
        timer.toggle_play_pause(); // 暂停在 24:00

        timer.update_settings(30, 6, 20, 3); // 改时长

        assert_eq!(timer.minutes(), 24, "本段剩余时间不受影响");
        assert!((timer.progress() - 60.0 / (25.0 * 60.0)).abs() < 1e-6, "本段分母仍是 25 分钟");

        // 本段结束（重置）后，新时长生效
        timer.reset();
        assert_eq!(timer.time_display(), "30:00");
        timer.start();
        for _ in 0..60 {
            timer.tick();
        }
        assert!((timer.progress() - 60.0 / (30.0 * 60.0)).abs() < 1e-6);
    }

    /// 自然完成之后同样要套用挂起的时长变更（下一段用新值），且完成事件的时长必须是
    /// 本段旧时长。
    #[test]
    fn pending_duration_applies_after_natural_completion()
    {
        let mut timer = PomodoroTimer::new(1, 1, 1, 1);
        timer.start();
        timer.update_settings(2, 3, 4, 5); // 会话进行中改时长 → 挂起（间隔 5 避免长休息）
        for _ in 0..61 {
            timer.tick();
        }
        let completion = timer.take_completion().expect("应产生完成事件");
        assert_eq!(completion.duration_seconds, 60, "完成记录用本段旧时长");
        assert_eq!(timer.time_display(), "03:00", "接下来的休息用新时长");
    }

    /// 倒计时：默认值变化不影响进行中/暂停中的本段，本段结束后新默认值生效。
    #[test]
    fn countdown_default_change_applies_to_next_session()
    {
        let mut cd = GeneralTimer::new(0, 0, 15, 0);
        cd.switch_to_countdown();
        cd.start();
        for _ in 0..60 {
            cd.tick(); // 走到 14:00
        }
        cd.toggle_play_pause(); // 暂停
        assert_eq!(cd.total_seconds(), 14 * 60);

        cd.update_countdown_settings(0, 1, 30, 0); // 改成 1 小时 30 分
        assert_eq!(cd.total_seconds(), 14 * 60, "暂停中的倒计时保持自己的剩余时间");

        // 本段结束（停止 → 空闲重置）后，新默认值生效
        cd.take_stop_elapsed();
        cd.reset();
        assert_eq!(cd.total_seconds(), 90 * 60, "新默认值在下一段生效");

        // 另一种到达方式：切到秒表再切回倒计时，也应当是新默认值
        cd.switch_to_stopwatch(None);
        cd.switch_to_countdown();
        assert_eq!(cd.total_seconds(), 90 * 60);

        // 与本项无关的设置变更（默认值没变）不打扰正在跑的倒计时
        cd.start();
        for _ in 0..60 {
            cd.tick();
        }
        cd.update_countdown_settings(0, 1, 30, 0);
        assert_eq!(cd.total_seconds(), 89 * 60);
        assert!(cd.is_active());
    }

    /// 秒表模式下改倒计时默认值：可以立即同步（秒表这一段本来就不受倒计时默认值影响）。
    #[test]
    fn countdown_default_change_applies_immediately_in_stopwatch_mode()
    {
        let mut timer = GeneralTimer::new(0, 0, 15, 0);
        assert!(timer.is_stopwatch_mode());
        timer.start();
        timer.update_countdown_settings(0, 2, 0, 0);
        assert_eq!(timer.total_seconds(), 0, "秒表显示不受倒计时默认值影响");
        timer.switch_to_countdown();
        assert_eq!(timer.total_seconds(), 2 * 3600);
    }
}
