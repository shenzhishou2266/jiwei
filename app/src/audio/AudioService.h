// 音频服务：提示音与白噪音播放。
// 音频文件随 exe 部署在 Resources/audio 下（构建时复制）。
#pragma once

#include <QMediaPlayer>
#include <QObject>
#include <QString>
#include <QVector>

#include "audio/AudioPriority.h"
#include "data/SettingsText.h"

class QAudioOutput;

namespace jiwei
{

class SoundSources;

/// 音频服务：提示音与白噪音播放。
///
/// **是 QObject 只为一条信号**：白噪音有没有在放，从前是计时页/小组件在
/// `updateDisplay` 里每秒轮询 `isWhiteNoisePlaying()`；时钟按需启停之后空闲时没有
/// 那一拍，所以状态一变必须由它自己说（ADR-0077）。提示音仍是"播完就完"，不需要信号。
class AudioService : public QObject
{
    Q_OBJECT

public:
    struct NoiseDefinition
    {
        QString name;
        QString fileName;
        int coverIndex;
    };

    // 白噪音状态用它持久化的那个类型（`data/SettingsText.h`）：`名称,启用,音量` 一行。
    // 此前这里另有一个字段完全相同的 `NoiseState`，与设置页的解析各写一份。
    using NoiseState = WhiteNoiseState;

    static AudioService &instance();

    AudioService(const AudioService &) = delete;
    AudioService &operator=(const AudioService &) = delete;

    // ---- 提示音（按**槽位**播，不再按"传一个名字"播）----
    //
    // 槽位 → 到底播哪个文件，由 `data/SoundSources` 那个 module 一处合成（ADR-0025）；
    // 这里只负责"拼音频目录路径、受开关管、把结果放到播放器上"。设置经 Settings 模块读取。

    /// 计时槽：番茄钟 / 倒计时**自然完成**时调用。受「启用提示音」开关限制。
    void playTimerSound();

    /// 目标状态槽：`action` 是**具名**的动作（`GoalStatusAction`，值 = FFI 契约）。
    /// "完成一次"也走 `Complete`（与"完成"同一槽）。
    ///
    /// **受「启用提示音」开关限制**——这是对**有意偏离**（目标页完成音绕过开关），
    /// 见 ADR-0019 第 5 节：关掉开关就该整个应用不出声。
    void playGoalStatusSound(GoalStatusAction action);

    /// 试听一个槽位当前会响什么（设置页点预设按钮后调用；**不受**开关限制，
    /// 因为"我现在就要听一下这个音"是用户此刻的明确意图）。
    ///
    /// 收的是**槽位**而不是"已解析的声音"（ADR-0024）：试听必须与真正播放走同一条
    /// "最终会响哪个文件"的判定，否则两边会分叉。
    void playSoundPreview(SoundSlot slot, int volume);

    /// 闹钟专用播放器：循环到 `stopAlarm()`（手动关 / 10 秒）。预设名 → 文件走
    /// `data/SoundSources` 同一条判定；受「启用提示音」总开关与全局音量管。
    /// 与提示音播放器分开，番茄钟完成音 / 试听不会把正在响的闹钟掐掉。
    void playAlarm(const QString &soundName);
    void stopAlarm();
    /// 闹钟预设名最终会响的绝对路径（探针 / 诊断；空 = 没有出厂文件）。
    QString alarmFilePath(const QString &soundName) const;

    /// 响铃状态（由 `AlarmRingController::ringingChanged` 喂）。与"后端有没有真的出声"
    /// 无关：总开关关 / 文件缺失时仍是响铃，自动提示音照旧让路（决定票 05）。
    void setAlarmRinging(bool ringing);
    bool alarmRinging() const { return m_alarmRinging; }

    /// 音量条拖动时实时调整正在播放的提示音与闹钟音量。
    void setNotificationVolume(int volume);

    // 诊断计数（只服务 `--debug-alarm-ring` 的音频让路段）：这次进程里自动提示音被
    // 响铃丢弃 / 真正播放、试听播放了几次。生产路径不读。
    qint64 automaticSlotDrops() const { return m_automaticSlotDrops; }
    qint64 automaticSlotPlays() const { return m_automaticSlotPlays; }
    qint64 previewPlays() const { return m_previewPlays; }
    /// 当前实际输出音量（百分比；没有输出对象时 -1）。探针用它证明两路一起变。
    int notificationVolume() const;
    int alarmVolume() const;

    /// `Resources/audio` 下那个文件名对应的**绝对路径**（**全仓唯一拼这个路径的地方**）。
    /// 公开是为了 `--probe-sound-slots`：那个设置没有界面，"我写的名字落在哪儿"只能靠它看。
    /// "会响哪个文件"由 `data/SoundSources` 一处决定（ADR-0025），本类只管拼路径与交给播放器。
    QString audioFilePath(const QString &fileName) const;

    // 白噪音状态（来自 WhiteNoiseStates）。
    void applyWhiteNoiseStates(const QVector<NoiseState> &states);
    bool isWhiteNoisePlaying() const { return m_whiteNoisePlaying; }
    void playWhiteNoise(); // 播放所有启用项
    void stopWhiteNoise();
    // 单项状态变更（设置页/小组件调用）；正在播放时即时生效。
    void updateWhiteNoiseState(const NoiseState &state);

    const QVector<NoiseDefinition> &whiteNoises() const { return m_noiseDefinitions; }

signals:
    /// 白噪音"在放 / 不在放"变了（只在真的变化时发一次）。
    void whiteNoisePlayingChanged(bool playing);

private:
    AudioService() = default;

    /// 一个槽位"最后会响哪个文件"——播放与试听共用的唯一判定（ADR-0024/0025）。
    /// 它把 `data/SoundSources` 与真正的音频目录接起来（磁盘事实在这儿注入）。
    SoundTarget targetFor(SoundSlot slot) const;
    /// 当前设置下的声音计划（播放、试听、闹钟预设共用）。
    SoundSources soundSources() const;
    /// 把"最终决定"放到复用的播放器上（不响 = 什么都不做）。
    void playTarget(const SoundTarget &target, int volume);
    /// 读设置 → 解析该槽 → 看响铃 / 开关 → 播放。计时槽与状态槽唯一的差别就是槽位本身。
    void playSlot(SoundSlot slot);
    void playNoiseLocked(const QString &name, int volume);
    void stopNoiseLocked(const QString &name);

    QVector<NoiseDefinition> m_noiseDefinitions;
    // 提示音播放器（单例复用）：连续试听时后一个顶掉前一个
    QMediaPlayer *m_notificationPlayer = nullptr;
    QAudioOutput *m_notificationOutput = nullptr;
    // 闹钟播放器（懒创建、独立一路）：循环到手动关 / 10 秒，不被提示音顶掉。
    QMediaPlayer *m_alarmPlayer = nullptr;
    QAudioOutput *m_alarmOutput = nullptr;
    // 白噪音播放器（懒创建）：名称 → 播放器
    struct NoisePlayer
    {
        QMediaPlayer *player = nullptr;
        QAudioOutput *output = nullptr;
        bool enabled = false;
        int volume = 50;
    };
    QVector<NoisePlayer> m_noisePlayers; // 与 m_noiseDefinitions 一一对应
    bool m_whiteNoisePlaying = false;
    // 响铃状态与音频后端解耦：总开关关 / 文件缺失时也算响铃，自动提示音仍让路。
    bool m_alarmRinging = false;
    // 全局音量：同一份值同时给提示音与闹钟；live = 用户正在拖音量条，新播放器也用它。
    AudioLevels m_levels;
    qint64 m_automaticSlotDrops = 0;
    qint64 m_automaticSlotPlays = 0;
    qint64 m_previewPlays = 0;
};

} // namespace jiwei
