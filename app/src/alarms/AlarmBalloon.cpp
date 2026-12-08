#include "alarms/AlarmBalloon.h"

#include <QStringList>

namespace
{

constexpr int kTitleLimit = 63;  // NOTIFYICONDATAW::szInfoTitle 64（含结尾 NUL）
constexpr int kBodyLimit = 255;  // NOTIFYICONDATAW::szInfo 256（含结尾 NUL）

QString trimmedOr(const QString &text, const QString &fallback)
{
    const QString trimmed = text.trimmed();
    return trimmed.isEmpty() ? fallback : trimmed;
}

QString truncate(const QString &text, int limit)
{
    if (limit <= 0) {
        return QString();
    }
    if (text.size() <= limit) {
        return text;
    }
    if (limit == 1) {
        return QStringLiteral("…");
    }
    QString cut = text.left(limit - 1);
    // 不要把一个代理对劈成两半（emoji 标签截断时会出现半个字符）。
    if (!cut.isEmpty() && cut.back().isHighSurrogate()) {
        cut.chop(1);
    }
    return cut + QStringLiteral("…");
}

} // namespace

namespace jiwei
{

AlarmBalloonText alarmBalloonText(const AlarmRing &ring)
{
    AlarmBalloonText text;
    if (ring.items.isEmpty()) {
        text.title = QStringLiteral("闹钟");
        return text;
    }

    const AlarmRingItem &first = ring.items.first();
    const QString label = trimmedOr(first.label, QStringLiteral("未命名闹钟"));
    // 标题就是提醒文本：系统气泡对标题加粗、略大，正好突出「起床」。
    text.title = truncate(
        ring.items.size() == 1
            ? label
            : QStringLiteral("%1 等 %2 条").arg(label).arg(ring.items.size()),
        kTitleLimit);

    // 正文只留时间；同一分钟的多条只写一次，跨分钟的按去重顺序列出。
    QStringList times;
    for (const AlarmRingItem &item : ring.items) {
        const QString time = item.dueTime.toString(QStringLiteral("HH:mm"));
        if (!times.contains(time)) {
            times.append(time);
        }
    }
    text.body = truncate(times.join(QStringLiteral("、")), kBodyLimit);
    return text;
}

} // namespace jiwei
