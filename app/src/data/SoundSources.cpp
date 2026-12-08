#include "data/SoundSources.h"

namespace jiwei
{
namespace
{
/// 一个槽位的"身份 + 覆盖"——**纯口径，不碰磁盘**（这一层曾经叫 `resolveSound()`，公开在头文件上）。
struct Identity
{
    QString presetName; ///< 这个声音是谁（空 = 该槽/该预设没有出厂音）
    QString fileName;   ///< 覆盖它的那个文件（可空）
};

/// 解析 `槽位,值` 项（`\n` 连接，空行忽略；FFI 把磁盘上的**数组**档按这个形状交过来）。
///
/// 值的写法：缺项 / `default` = 内置默认音、`none` = 无声音、**裸文件名** = 音频目录下的这个文件、
/// 其余一切（含 ADR-0019~0021 写的 `file:` 与 `preset:`）→ 内置默认音——宁可回落到"响"，
/// 也别把能读的设置读成静音。
///
/// **只认四个状态槽**：`timer` 项与不认识的槽位名整项忽略（手写 `timer,none` 能静音计时音、
/// 而界面仍勾着"音效二"，那是个看得见却说不通的静默不一致）。
QMap<SoundSlot, SoundSource> parseSlots(const QString &text)
{
    QMap<SoundSlot, SoundSource> sources;
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        // 值是**最后一个**字段，所以从第一个逗号处切开、余下的整段都算值。
        const int comma = line.indexOf(QLatin1Char(','));
        if (comma <= 0) {
            continue; // 没有槽位名：忽略
        }
        SoundSlot slot = SoundSlot::Timer;
        if (!soundSlotFromKey(line.left(comma), slot)) {
            continue; // 不认识的槽位（别的版本写的、以及不参与本字段的 timer）
        }

        const QString value = line.mid(comma + 1).trimmed();
        SoundSource parsed;
        if (value == QLatin1String("none")) {
            parsed.kind = SoundSource::Kind::None;
        } else if (isPlayableSoundFileName(value)) {
            parsed.kind = SoundSource::Kind::File;
            parsed.fileName = value;
        } else {
            // 其余一切 → 内置默认音（`default`、空值、以及任何不认识的值）
            parsed.kind = SoundSource::Kind::Default;
        }
        sources.insert(slot, parsed);
    }
    return sources;
}

/// 解析**三个预设各自指向哪个文件**（ADR-0023）：同一个文本里的 `音效一,my-bell.aac` 这种项。
///
/// 键只认 `notificationSoundNames()` 那三条（界面按钮上的名字）；值只认合法**裸文件名**。
/// 不认识的键、不合法的值一律忽略——忽略 = 该预设继续用**出厂文件**，所以"配错了"的表现是
/// "还是原来那个音"，不是静音。
QMap<QString, QString> parsePresetFiles(const QString &text)
{
    QMap<QString, QString> files;
    const QStringList lines = text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const int comma = line.indexOf(QLatin1Char(','));
        if (comma <= 0) {
            continue;
        }
        const QString key = line.left(comma);
        // `音效四` 不是可选项（它是完成槽的内置默认音），所以它不在这里认
        if (!notificationSoundNames().contains(key)) {
            continue;
        }
        const QString value = line.mid(comma + 1).trimmed();
        if (isPlayableSoundFileName(value)) {
            files.insert(key, value);
        }
    }
    return files;
}

/// 合成"身份 + 覆盖"：计时槽的身份是**选中的预设**（不是槽位的内置默认音——
/// 那个混淆曾让"选中音效二却听到音效一"，见 ADR-0024）；状态槽的身份是它的内置默认音。
Identity identityFor(SoundSlot slot, const QMap<SoundSlot, SoundSource> &sources,
                     const QMap<QString, QString> &presetFiles, const QString &timerPresetName)
{
    Identity identity;
    if (slot == SoundSlot::Timer) {
        identity.presetName = normalizedSoundPresetName(timerPresetName);
        identity.fileName = presetFiles.value(identity.presetName);
        return identity;
    }
    const SoundSource source = sources.value(slot); // 缺项 = 默认构造 = Kind::Default
    if (source.kind == SoundSource::Kind::None) {
        return identity; // 明确静音：两个字段都空
    }
    identity.presetName = builtInSoundName(slot);
    if (source.kind == SoundSource::Kind::File) {
        identity.fileName = source.fileName;
    }
    return identity;
}
} // namespace

SoundSources SoundSources::fromText(const QString &soundSourcesText, const QString &timerPresetName,
                              std::function<bool(const QString &)> fileExists)
{
    SoundSources plan;
    plan.m_written = parseSlots(soundSourcesText);
    plan.m_mapped = parsePresetFiles(soundSourcesText);
    plan.m_timerPresetName = normalizedSoundPresetName(timerPresetName);
    plan.m_fileExists = std::move(fileExists);
    return plan;
}

SoundTarget SoundSources::resolveIdentity(const QString &presetName,
                                          const QString &fileName) const
{
    SoundTarget target;
    target.presetName = presetName;

    // 全覆盖的文件在（或没有"文件不存在"这个判据）→ 就用它
    if (!fileName.isEmpty() && (m_fileExists == nullptr || m_fileExists(fileName))) {
        target.fileName = fileName;
        return target;
    }
    // 没有覆盖，或覆盖的文件不在 → 用**身份那个预设**的出厂文件（身份为空 = 这个槽位不响）。
    // 这里曾经拿槽位重算内置默认音，于是选中"音效二"却听到"音效一"（ADR-0024）。
    target.fileName = presetName.isEmpty() ? QString() : factorySoundFile(presetName);
    return target;
}

SoundTarget SoundSources::target(SoundSlot slot) const
{
    const Identity identity = identityFor(slot, m_written, m_mapped, m_timerPresetName);
    return resolveIdentity(identity.presetName, identity.fileName);
}

SoundTarget SoundSources::targetForPreset(const QString &presetName) const
{
    const QString normalized = normalizedSoundPresetName(presetName);
    return resolveIdentity(normalized, m_mapped.value(normalized));
}

SoundSource SoundSources::written(SoundSlot slot) const
{
    return m_written.value(slot);
}

QString SoundSources::mappedFile(const QString &presetName) const
{
    return m_mapped.value(presetName);
}

} // namespace jiwei
