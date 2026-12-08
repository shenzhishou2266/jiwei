// 闹钟的**纯值类型**（数据层与页面 / 后续调度器、响铃控制器共用）。
//
// 这里不碰 FFI、不碰 QWidget：一次 `AlarmRepository::snapshot()` 返回的就是这份值，
// 页面只读它渲染，调度器以后也只读它判定。字符串已经是 QString，句柄那些“借用指针、
// 不要释放”的约定止步于仓库层。
#pragma once

#include <QString>
#include <QTime>
#include <QVector>

namespace jiwei
{

/// 与核心同一组上限（界面只提前禁用并给 tooltip；核心仍然再判一次）。
inline constexpr int kMaxAlarmPages = 8;
inline constexpr int kMaxAlarmsPerPage = 20;
inline constexpr int kMaxPageNameChars = 16;
inline constexpr int kMaxAlarmLabelChars = 24;

/// 最后触发标记：应响日 + 应响时分（不是实际响的墙钟时刻）。
struct FiredMark
{
    QString date;
    QString time;

    bool isEmpty() const { return date.isEmpty() && time.isEmpty(); }
};

/// 一次 `markFired` 的一项：哪条闹钟、哪一天的哪个应响时分。
/// 合并响铃可以跨应响分钟，所以每一行都带自己的 date / time。
struct AlarmFiredMark
{
    QString alarmId;
    QString date;
    QString time;
};

/// 一条闹钟。
struct Alarm
{
    QString id;
    QString pageId;
    /// 文件里的原串；合法时是 `HH:mm`，非法时原样保留。
    QString time;
    /// 核心读时校验的结果（非法时页面标红、调度忽略）。
    bool timeValid = false;
    QString label;
    /// 三个预设名之一（核心已把未知值在内存里回落成音效一）。
    QString sound;
    bool enabled = true;
    FiredMark lastFired;
};

/// 一个命名闹钟页。
struct AlarmPage
{
    QString id;
    QString name;
    bool enabled = true;
    QVector<Alarm> alarms;
};

/// 一次读取的完整快照。
struct AlarmsSnapshot
{
    QString selectedPageId;
    QVector<AlarmPage> pages;
    /// 非空 = 文件读不出来 / 版本不支持；原文件未动，`pages` 是内存里的空白「日常」。
    QString loadError;

    const AlarmPage *page(const QString &pageId) const
    {
        for (const AlarmPage &candidate : pages) {
            if (candidate.id == pageId) {
                return &candidate;
            }
        }
        return nullptr;
    }

    const AlarmPage *selectedPage() const
    {
        const AlarmPage *selected = page(selectedPageId);
        return selected != nullptr ? selected : (pages.isEmpty() ? nullptr : &pages.first());
    }

    bool allPagesEmpty() const
    {
        for (const AlarmPage &candidate : pages) {
            if (!candidate.alarms.isEmpty()) {
                return false;
            }
        }
        return true;
    }
};

/// 空文本在界面上显示成「未命名闹钟」（落库仍是空串）。
inline QString alarmDisplayLabel(const Alarm &alarm)
{
    return alarm.label.trimmed().isEmpty() ? QStringLiteral("未命名闹钟") : alarm.label;
}

/// 新增页的预填名「新页 N」：N = 最小未用正整数（页名精确比较）。
inline QString defaultNewPageName(const AlarmsSnapshot &snapshot)
{
    const auto used = [&snapshot](int number) {
        const QString candidate = QStringLiteral("新页 %1").arg(number);
        for (const AlarmPage &page : snapshot.pages) {
            if (page.name == candidate) {
                return true;
            }
        }
        return false;
    };
    int number = 1;
    while (used(number)) {
        ++number;
    }
    return QStringLiteral("新页 %1").arg(number);
}

/// 新增闹钟的默认时刻：00:00（不跟当前时间走）。
inline QString alarmDefaultTime()
{
    return QStringLiteral("00:00");
}

/// 删除页的确认正文：**用仓库里存着的原页名**（不是对话框里改过的名字），
/// 所以「改名后点删除」提示的是真正要删的那一页。
inline QString alarmPageDeletePrompt(const QString &storedName, int alarmCount)
{
    return QStringLiteral("删除页「%1」？页内 %2 条闹钟会一起删除，不能撤销。")
        .arg(storedName)
        .arg(alarmCount);
}

} // namespace jiwei
