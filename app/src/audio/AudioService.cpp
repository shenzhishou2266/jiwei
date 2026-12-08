#include "AudioService.h"

#include "data/Settings.h"
#include "data/SoundSources.h"

#include <QAudioOutput>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QtMath>

namespace jiwei
{
namespace
{
const char *kNoiseFiles[] = {
    "birds-in-spring-scotland.aac",
    "snow-on-umbrella-eq-130214_01.aac",
    "wind-at-door-howling-4.aac",
    "wall-clock-ticking.aac",
    "rbh-thunder-storm.aac",
    "relaxing-mountains-rivers-streams-running-water.aac",
    "undertreeinrain.aac",
    "oceanwavescrushing.aac",
    "crowd-in-a-bar-lcr.aac",
    "space-atmosphere-02-remastered.aac",
};
} // namespace

AudioService &AudioService::instance()
{
    static AudioService service;
    if (service.m_noiseDefinitions.isEmpty()) {
        const char *noiseNames[] = {"春山鸟鸣", "雨落伞面", "北风呼啸", "时钟滴答", "云阗雷动",
                                    "冰破雪融", "雨打芭蕉", "晚潮拍岸", "酒馆人声", "深空独行"};
        for (int i = 0; i < 10; ++i) {
            service.m_noiseDefinitions.append(
                {QString::fromUtf8(noiseNames[i]), QString::fromUtf8(kNoiseFiles[i]), i});
            service.m_noisePlayers.append(NoisePlayer{});
        }
    }
    return service;
}

QString AudioService::audioFilePath(const QString &fileName) const
{
    // 声音只有一个来源：exe 旁的 `Resources/audio`（ADR-0022）。**这是全仓唯一拼这个路径的地方**，
    // 而"哪个文件"由 `data/SoundSources` 那个 module 一处决定（ADR-0025：那张预设表也在那儿）。
    return QCoreApplication::applicationDirPath() + QStringLiteral("/Resources/audio/") + fileName;
}

void AudioService::playTarget(const SoundTarget &target, int volume)
{
    if (target.isSilent()) {
        return;
    }
    // 复用同一个播放器（切换音源会顶掉上一段），
    // 连续试听多个音效时前一个立即停止，不会叠着一起响。
    if (m_notificationPlayer == nullptr) {
        m_notificationPlayer = new QMediaPlayer;
        m_notificationOutput = new QAudioOutput(m_notificationPlayer);
        m_notificationPlayer->setAudioOutput(m_notificationOutput);
    }
    m_notificationOutput->setVolume(qBound(0, volume, 100) / 100.0);
    m_notificationPlayer->stop();
    m_notificationPlayer->setSource(QUrl::fromLocalFile(audioFilePath(target.fileName)));
    m_notificationPlayer->play();
}

SoundSources AudioService::soundSources() const
{
    // 播放与试听**共用**这一个函数（ADR-0024/0025）：它是"这份设置最后会响哪个文件"的唯一答案。
    // 磁盘事实在这里注入——`SoundSources` 不拼路径、也不碰文件系统。
    return SoundSources::fromText(Settings::instance().soundSourcesText(),
                                  Settings::instance().notificationSoundName(),
                                  [this](const QString &fileName) {
                                      return QFileInfo::exists(audioFilePath(fileName));
                                  });
}

SoundTarget AudioService::targetFor(SoundSlot slot) const
{
    return soundSources().target(slot);
}

void AudioService::playSlot(SoundSlot slot)
{
    // 闹钟在响时自动提示音直接丢弃（计时槽 / 目标状态槽）：闹钟是唯一"错过就没了"
    // 的声音，不能被完成音顶掉；试听与白噪音不走这里，照常各响各的。
    //
    // 判据是**响铃状态**，不是 `QMediaPlayer::playbackState()`：总开关关 / 文件缺失 /
    // 设备失败时后端一声不响，这一轮仍然在响，自动提示音不该借机插进来。
    if (!soundRequestAllowed(SoundRequest::Automatic, m_alarmRinging)) {
        ++m_automaticSlotDrops;
        return;
    }
    const AppSettings &settings = Settings::instance().current();
    if (!settings.notificationSoundEnabled) {
        return; // 开关统一管住所有槽位（对有意偏离，ADR-0019 第 5 节）
    }
    ++m_automaticSlotPlays;
    playTarget(targetFor(slot),
               m_levels.live ? m_levels.volume : settings.notificationSoundVolume);
}

QString AudioService::alarmFilePath(const QString &soundName) const
{
    const SoundTarget target = soundSources().targetForPreset(soundName);
    return target.fileName.isEmpty() ? QString() : audioFilePath(target.fileName);
}

void AudioService::setAlarmRinging(bool ringing)
{
    m_alarmRinging = ringing;
}

void AudioService::playAlarm(const QString &soundName)
{
    const AppSettings &settings = Settings::instance().current();
    if (!settings.notificationSoundEnabled) {
        return; // 总开关关着：仍算已响，只是不出声
    }
    const QString file = alarmFilePath(soundName);
    if (file.isEmpty()) {
        return; // 没有出厂文件：不检测、不重试
    }
    if (m_alarmPlayer == nullptr) {
        m_alarmPlayer = new QMediaPlayer;
        m_alarmOutput = new QAudioOutput(m_alarmPlayer);
        m_alarmPlayer->setAudioOutput(m_alarmOutput);
        m_alarmPlayer->setLoops(QMediaPlayer::Infinite);
    }
    m_alarmOutput->setVolume(
        (m_levels.live ? m_levels.volume : settings.notificationSoundVolume) / 100.0);
    m_alarmPlayer->stop();
    m_alarmPlayer->setSource(QUrl::fromLocalFile(file));
    m_alarmPlayer->play();
}

void AudioService::stopAlarm()
{
    // 只停这一路声音；响铃状态由控制器经 `setAlarmRinging()` 维护——总开关中途关掉
    // 时声音停了，但 10 秒与卡片还在，自动提示音仍要让路（决定票 05）。
    if (m_alarmPlayer != nullptr) {
        m_alarmPlayer->stop();
        m_alarmPlayer->setSource(QUrl());
    }
}

void AudioService::playTimerSound()
{
    playSlot(SoundSlot::Timer);
}

void AudioService::playGoalStatusSound(GoalStatusAction action)
{
    SoundSlot slot = SoundSlot::Complete;
    if (!soundSlotForStatusAction(action, slot)) {
        return; // 不认识的动作号：不响，也不猜
    }
    playSlot(slot);
}

void AudioService::playSoundPreview(SoundSlot slot, int volume)
{
    // 试听**不受**「启用提示音」开关限制，也不受响铃让路：用户此刻就是要听一下这个音。
    // 但它与真正播放走**同一个** `targetFor()`（ADR-0024）——此前试听自己拼一遍，
    // 漏了"覆盖的文件不在就回落出厂文件"那一跳，于是同一份设置下试听与真播能给出不同结果。
    ++m_previewPlays;
    playTarget(targetFor(slot), volume);
}

void AudioService::setNotificationVolume(int volume)
{
    // 音量条拖动时实时作用到正在播放的提示音与闹钟（同一全局音量）。
    m_levels.setVolume(volume);
    const qreal level = m_levels.volume / 100.0;
    if (m_notificationOutput != nullptr) {
        m_notificationOutput->setVolume(level);
    }
    if (m_alarmOutput != nullptr) {
        m_alarmOutput->setVolume(level);
    }
}

int AudioService::notificationVolume() const
{
    return m_notificationOutput != nullptr ? qRound(m_notificationOutput->volume() * 100) : -1;
}

int AudioService::alarmVolume() const
{
    return m_alarmOutput != nullptr ? qRound(m_alarmOutput->volume() * 100) : -1;
}

void AudioService::applyWhiteNoiseStates(const QVector<NoiseState> &states)
{
    for (const NoiseState &state : states) {
        updateWhiteNoiseState(state);
    }
}

void AudioService::playWhiteNoise()
{
    // 从设置读取最新状态后播放所有启用项。文本解析归 data/SettingsText
    // （与设置页写的时候同一套口径，此前两处各写一份）。
    const QString statesText = Settings::instance().whiteNoiseStatesText();
    for (const WhiteNoiseState &state : parseWhiteNoiseStates(statesText)) {
        updateWhiteNoiseState(state);
    }
    for (int i = 0; i < m_noisePlayers.size(); ++i) {
        if (m_noisePlayers.at(i).enabled) {
            playNoiseLocked(m_noiseDefinitions.at(i).name, m_noisePlayers.at(i).volume);
        }
    }
    const bool wasPlaying = m_whiteNoisePlaying;
    m_whiteNoisePlaying = true;
    if (!wasPlaying) {
        emit whiteNoisePlayingChanged(true);
    }
}

void AudioService::stopWhiteNoise()
{
    for (int i = 0; i < m_noisePlayers.size(); ++i) {
        stopNoiseLocked(m_noiseDefinitions.at(i).name);
    }
    const bool wasPlaying = m_whiteNoisePlaying;
    m_whiteNoisePlaying = false;
    if (wasPlaying) {
        emit whiteNoisePlayingChanged(false);
    }
}

void AudioService::updateWhiteNoiseState(const NoiseState &state)
{
    for (int i = 0; i < m_noiseDefinitions.size(); ++i) {
        if (m_noiseDefinitions.at(i).name != state.name) {
            continue;
        }
        NoisePlayer &player = m_noisePlayers[i];
        player.enabled = state.enabled;
        player.volume = state.volume;
        if (m_whiteNoisePlaying) {
            if (state.enabled) {
                playNoiseLocked(state.name, state.volume);
            } else {
                stopNoiseLocked(state.name);
            }
        }
        return;
    }
}

void AudioService::playNoiseLocked(const QString &name, int volume)
{
    for (int i = 0; i < m_noiseDefinitions.size(); ++i) {
        if (m_noiseDefinitions.at(i).name != name) {
            continue;
        }
        NoisePlayer &holder = m_noisePlayers[i];
        if (holder.player == nullptr) {
            holder.player = new QMediaPlayer;
            holder.output = new QAudioOutput(holder.player);
            holder.player->setAudioOutput(holder.output);
            holder.player->setLoops(QMediaPlayer::Infinite);
        }
        holder.output->setVolume(qBound(0, volume, 100) / 100.0);
        const QUrl source = QUrl::fromLocalFile(audioFilePath(m_noiseDefinitions.at(i).fileName));
        if (holder.player->source() != source) {
            holder.player->setSource(source);
        }
        holder.player->play();
        return;
    }
}

void AudioService::stopNoiseLocked(const QString &name)
{
    for (int i = 0; i < m_noiseDefinitions.size(); ++i) {
        if (m_noiseDefinitions.at(i).name != name) {
            continue;
        }
        if (m_noisePlayers.at(i).player != nullptr) {
            m_noisePlayers.at(i).player->stop();
            m_noisePlayers.at(i).player->setSource(QUrl());
        }
        return;
    }
}

} // namespace jiwei
