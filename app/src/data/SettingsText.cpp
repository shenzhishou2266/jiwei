#include "data/SettingsText.h"

#include <QFileInfo>

namespace jiwei
{

namespace
{
constexpr int kDefaultNoiseVolume = 50;
} // namespace

QVector<WhiteNoiseState> parseWhiteNoiseStates(const QString &text)
{
    QVector<WhiteNoiseState> states;
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    states.reserve(lines.size());
    for (const QString &line : lines) {
        const QStringList parts = line.split(QLatin1Char(','));
        if (parts.size() < 3) {
            continue; // 段数不足：忽略（旧实现同）
        }
        WhiteNoiseState state;
        state.name = parts.at(0);
        state.enabled = parts.at(1) == QStringLiteral("true"); // 只认字面量 true
        state.volume = parts.at(2).toInt();                    // 解析失败当 0（旧实现同）
        states.append(state);
    }
    return states;
}

QString whiteNoiseStatesToText(const QVector<WhiteNoiseState> &states)
{
    QStringList lines;
    lines.reserve(states.size());
    for (const WhiteNoiseState &state : states) {
        if (state.name.isEmpty()) {
            continue;
        }
        lines << QStringLiteral("%1,%2,%3")
                     .arg(state.name,
                          state.enabled ? QStringLiteral("true") : QStringLiteral("false"))
                     .arg(clampVolume(state.volume));
    }
    return lines.join(QLatin1Char('\n'));
}

WhiteNoiseState whiteNoiseStateFor(const QVector<WhiteNoiseState> &states, const QString &name)
{
    for (const WhiteNoiseState &state : states) {
        if (state.name == name) {
            return state;
        }
    }
    WhiteNoiseState missing;
    missing.name = name;
    missing.volume = kDefaultNoiseVolume;
    return missing;
}

// ---- 提示音槽位（ADR-0019 / ADR-0021）----

QVector<SoundSlot> allSoundSlots()
{
    // 固定顺序（解析与测试按它遍历）。Timer 在前：它是唯一由预设名（不是 SoundSources）决定的槽位。
    return {SoundSlot::Timer, SoundSlot::Complete, SoundSlot::Fail, SoundSlot::Pending,
            SoundSlot::Reactivate};
}

QString soundSlotKey(SoundSlot slot)
{
    switch (slot)
    {
    case SoundSlot::Complete:
        return QStringLiteral("complete");
    case SoundSlot::Fail:
        return QStringLiteral("fail");
    case SoundSlot::Pending:
        return QStringLiteral("pending");
    case SoundSlot::Reactivate:
        return QStringLiteral("reactivate");
    case SoundSlot::Timer:
        break; // 不参与 SoundSources：没有名字，手写的 timer 行因此不被认（ADR-0021 第 3 节）
    }
    return QString();
}

bool soundSlotFromKey(const QString &key, SoundSlot &out)
{
    if (key.isEmpty()) {
        return false; // 没有名字的槽位（计时）永远匹配不上，连空行也不例外
    }
    // 局部变量**不能叫 slots**：Qt 把它定义成宏（Q_SLOTS），预处理会把它抹掉
    const QVector<SoundSlot> allSlots = allSoundSlots();
    for (SoundSlot slot : allSlots) {
        if (soundSlotKey(slot) == key) {
            out = slot;
            return true;
        }
    }
    return false;
}

bool soundSlotForStatusAction(GoalStatusAction action, SoundSlot &out)
{
    // "目标怎么变" → "响哪个声音"。两个枚举**刻意不合并**（ADR-0026）：动作号是 FFI/磁盘词汇，
    // 槽位是声音的落点（还多一个 Timer）；合并会让"加一个不发声的动作"变成动声音枚举。
    switch (action) {
    case GoalStatusAction::Complete:
        out = SoundSlot::Complete;
        return true;
    case GoalStatusAction::Fail:
        out = SoundSlot::Fail;
        return true;
    case GoalStatusAction::Pending:
        out = SoundSlot::Pending;
        return true;
    case GoalStatusAction::Reactivate:
        out = SoundSlot::Reactivate;
        return true;
    }
    return false;
}

namespace
{
/// 能播的扩展名（与 ADR-0022 之前那套 SoundLibrary 白名单同一份）：Qt 的 ffmpeg 后端能解码的
/// 那几种。不在白名单 = 当没写过（回落默认音），而不是把任意名字丢给播放器再静默失败。
const QStringList &playableSoundExtensions()
{
    static const QStringList extensions = {QStringLiteral("mp3"), QStringLiteral("wav"),
                                           QStringLiteral("m4a"), QStringLiteral("aac"),
                                           QStringLiteral("wma")};
    return extensions;
}
} // namespace

bool isPlayableSoundFileName(const QString &name)
{
    if (name.isEmpty()) {
        return false;
    }
    // 只允许**裸文件名**：任何路径分隔符或盘符都当没写过（含 `/`、`\`、`:`）
    if (name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QLatin1Char(':'))) {
        return false;
    }
    return playableSoundExtensions().contains(QFileInfo(name).suffix().toLower());
}

QString factorySoundFile(const QString &presetName)
{
    // 预设名 → 出厂文件名。这张表从 `AudioService` 搬到这里（ADR-0024）：
    // 「预设叫什么名字」与「槽位的默认是哪个预设」本来就在这个文件里，文件只是同一份知识的另一半。
    static const QMap<QString, QString> kFactory = {
        {QStringLiteral("音效一"), QStringLiteral("intro-01.aac")},
        {QStringLiteral("音效二"), QStringLiteral("old-church-bell.aac")},
        {QStringLiteral("音效三"), QStringLiteral("achievement_s.aac")},
        // 音效四不是可选项（完成槽的内置默认音），但它是真实存在的"身份"，所以在这张表里
        {QStringLiteral("音效四"), QStringLiteral("achievement.aac")},
    };
    const auto it = kFactory.constFind(presetName);
    if (it != kFactory.constEnd()) {
        return it.value();
    }
    // 不认识的名字 → 音效一（唯一的"宁可响也别哑"兜底；实际到不了这里，见头文件）
    return kFactory.value(defaultNotificationSoundName());
}

QStringList notificationSoundNames()
{
    // 只有三条（ADR-0019）：`音效四` 降级成完成槽的内置默认音，不再是可选项。
    return {QStringLiteral("音效一"), QStringLiteral("音效二"), QStringLiteral("音效三")};
}

QString defaultNotificationSoundName()
{
    return notificationSoundNames().first();
}

QString builtInSoundName(SoundSlot slot)
{
    switch (slot) {
    case SoundSlot::Timer:
        // 计时槽的内置默认音就是它的预设（提示音名）
        return defaultNotificationSoundName();
    case SoundSlot::Complete:
        // 改动前那处硬编码：完成/完成一次响的就是它（`achievement.aac`）
        return QStringLiteral("音效四");
    case SoundSlot::Fail:
    case SoundSlot::Pending:
    case SoundSlot::Reactivate:
        return QString();
    }
    return QString();
}

QString normalizedSoundPresetName(const QString &raw)
{
    const QStringList names = notificationSoundNames();
    if (names.contains(raw)) {
        return raw;
    }
    // 空值，或老数据里的"音效四"（已不是候选）→ 回落默认。**不回写文件**（ADR-0019 第 6 节）。
    return defaultNotificationSoundName();
}

int clampVolume(int volume)
{
    return qBound(0, volume, 100);
}

} // namespace jiwei
