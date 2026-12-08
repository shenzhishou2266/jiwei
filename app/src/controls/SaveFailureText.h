// 保存失败那一句的**唯一一份写法**（时间线两窗的"保存记录"与设置页的"保存设置"共用）。
//
// 此前三处各写一份同形文案（架构审查的候选 2 把第三份点到了设置页）：
//   - 时间线窗 / 快速记录窗："这条记录没能保存，请稍后重试。" / "…：<原因>"
//   - 设置页："设置没能保存，请稍后重试。" / "…：<原因>"
// 标题（"保存失败" / "设置没能保存"）仍由各调用点给——那是各自的语境；这里只管正文那一句：
// **有原因就把原因说出来，没有就让用户稍后重试**。
#pragma once

#include <QString>

namespace jiwei
{

/// 保存失败那一句的正文。`what` 是主语（"这条记录没能保存" / "设置没能保存" / …）。
inline QString saveFailureText(const QString &what, const QString &reason)
{
    return reason.isEmpty() ? QStringLiteral("%1，请稍后重试。").arg(what)
                            : QStringLiteral("%1：%2").arg(what, reason);
}

/// 时间线条目保存没能成功（两个窗口读同一句；主语只有这一份）。
inline QString timelineEntrySaveFailureText(const QString &reason)
{
    return saveFailureText(QStringLiteral("这条记录没能保存"), reason);
}

} // namespace jiwei
