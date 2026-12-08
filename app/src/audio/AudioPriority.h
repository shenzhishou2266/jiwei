// 音频优先级（决定票 05）：响铃期间自动提示音让路，试听 / 白噪音 / 闹钟本身照常。
//
// 这里只有**判据**，不碰 QtMultimedia：`AudioService` 用同一份判定决定要不要把声音
// 交给播放器，`AlarmRingTest` 直接钉住四种请求在"响 / 不响"两态下的答案。
//
// 关键口径：判据看的是**响铃状态**（控制器进入 Ringing），不是"音频后端有没有真的出声"。
// 总开关关、文件缺失、设备失败时后端可能一声不响，但这一轮仍然是响铃，自动提示音
// 不该借机插进来。
#pragma once

namespace jiwei
{

/// 一次声音请求的来源。试听是用户此刻的明确意图，白噪音是另一路氛围声，都与
/// 自动提示音不同。
enum class SoundRequest
{
    Automatic, ///< 计时槽 / 目标状态槽（自然完成、状态变化）
    Preview,   ///< 设置页试听
    Noise,     ///< 白噪音
    Alarm      ///< 闹钟自己的播放器
};

/// 这次请求是否允许。唯一会因响铃被丢弃的是自动提示音；其余一律照常。
inline bool soundRequestAllowed(SoundRequest request, bool alarmRinging)
{
    if (request == SoundRequest::Automatic) {
        return !alarmRinging;
    }
    return true;
}

/// 全局提示音音量：**一个值**同时作用于提示音与闹钟两路（两个输出各自设同一个值）。
///
/// `live` 表示用户正在拖音量条（`setNotificationVolume` 已经作用到正在播放的输出）。
/// 新建播放器时用它，避免"拖到 30、还没落盘就来了新提示音"又用回旧设置里的 80。
struct AudioLevels
{
    int volume = 80;
    bool live = false;

    void setVolume(int value)
    {
        volume = value < 0 ? 0 : (value > 100 ? 100 : value);
        live = true;
    }
};

} // namespace jiwei
