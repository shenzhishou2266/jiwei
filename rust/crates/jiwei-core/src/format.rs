//! 时长展示文案：三种口径共用一套 y/d/h/m/s 分解。
//! 以前同样的分解逻辑在 GoalCard（短）、GoalDetailWindow（长）、SessionRecorder（中文）
//! 各写一份；现在口径只在本模块声明，测试钉在底部，视图（C++/Qt）只做前缀与配色。

const SECONDS_PER_YEAR: i32 = 31_536_000; // 按 365 天，按当前设计
const SECONDS_PER_DAY: i32 = 86_400;

/// y/d/h/m/s 分解。
struct Parts
{
    years: i32,
    days: i32,
    hours: i32,
    minutes: i32,
    seconds: i32,
}

fn decompose(total_seconds: i32) -> Parts
{
    let years = total_seconds / SECONDS_PER_YEAR;
    let after_years = total_seconds % SECONDS_PER_YEAR;
    Parts {
        years,
        days: after_years / SECONDS_PER_DAY,
        hours: (after_years % SECONDS_PER_DAY) / 3_600,
        minutes: (after_years % 3_600) / 60,
        seconds: after_years % 60,
    }
}

/// 卡片短文案（按当前设计）：取最高的一或两个非零段。
/// `total_seconds <= 0` 返回空串（卡片不显示时长）；"⏱ " 前缀由视图拼接。
pub fn format_duration_short(total_seconds: i32) -> String
{
    if total_seconds <= 0 {
        return String::new();
    }
    let p = decompose(total_seconds);
    if p.years > 0 {
        format!("{}y {}d", p.years, p.days)
    } else if p.days > 0 {
        format!("{}d {}h", p.days, p.hours)
    } else if p.hours > 0 {
        format!("{}h {}m", p.hours, p.minutes)
    } else if p.minutes > 0 {
        format!("{}m", p.minutes)
    } else {
        format!("{}s", total_seconds)
    }
}

/// 详情窗长文案（按当前设计）：非零段逐级拼接，
/// 全零为 "0s"。
pub fn format_duration_long(total_seconds: i32) -> String
{
    if total_seconds <= 0 {
        return "0s".to_string();
    }
    let p = decompose(total_seconds);
    let mut segments: Vec<String> = Vec::new();
    if p.years > 0 {
        segments.push(format!("{}y", p.years));
    }
    if p.days > 0 {
        segments.push(format!("{}d", p.days));
    }
    if p.hours > 0 {
        segments.push(format!("{}h", p.hours));
    }
    if p.minutes > 0 {
        segments.push(format!("{}m", p.minutes));
    }
    if p.seconds > 0 || segments.is_empty() {
        segments.push(format!("{}s", p.seconds));
    }
    segments.join(" ")
}

/// 会话记录中文文案（按当前设计）：
/// 天/小时/分钟/秒——**不做年分解**（400 天就是 "400天"）；全零为 "0秒"。
pub fn format_duration_chinese(total_seconds: i32) -> String
{
    let days = total_seconds / SECONDS_PER_DAY;
    let hours = (total_seconds % SECONDS_PER_DAY) / 3_600;
    let minutes = (total_seconds % 3_600) / 60;
    let seconds = total_seconds % 60;

    let mut result = String::new();
    if days > 0 {
        result += &format!("{}天", days);
    }
    if hours > 0 {
        result += &format!("{}小时", hours);
    }
    if minutes > 0 {
        result += &format!("{}分钟", minutes);
    }
    if seconds > 0 || result.is_empty() {
        result += &format!("{}秒", seconds);
    }
    result
}

#[cfg(test)]
mod tests
{
    use super::*;

    #[test]
    fn short_picks_top_two_nonzero_units()
    {
        assert_eq!(format_duration_short(31_536_000 + 2 * 86_400), "1y 2d");
        assert_eq!(format_duration_short(86_400 + 7_200), "1d 2h");
        assert_eq!(format_duration_short(3_600 + 60), "1h 1m");
        assert_eq!(format_duration_short(120), "2m");
        assert_eq!(format_duration_short(59), "59s");
        assert_eq!(format_duration_short(0), "");
        assert_eq!(format_duration_short(-5), "");
    }

    #[test]
    fn long_skips_zero_segments_and_never_empty()
    {
        assert_eq!(format_duration_long(3_661), "1h 1m 1s");
        assert_eq!(format_duration_long(31_536_000), "1y");
        assert_eq!(format_duration_long(60), "1m");
        assert_eq!(format_duration_long(0), "0s");
        assert_eq!(format_duration_long(-1), "0s");
    }

    #[test]
    fn chinese_has_no_year_segment()
    {
        assert_eq!(format_duration_chinese(90_061), "1天1小时1分钟1秒");
        // 超过年也按天累计（按当前设计）
        assert_eq!(format_duration_chinese(400 * 86_400), "400天");
        assert_eq!(format_duration_chinese(0), "0秒");
    }
}
