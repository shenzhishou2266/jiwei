// 关闭窗口的两档行为（ADR-0144）。
//
// 这个头只有枚举与两个字符串映射：`data/Settings` 与 `lifecycle/ClosePolicy` 都要用它，
// 但两边不该为了一个枚举互相链接（Settings 在 jiwei_data，策略在 jiwei_lifecycle）。
#pragma once

#include <QString>

namespace jiwei
{

enum class CloseBehavior
{
    Tray, ///< 收进托盘（默认）：✕ 后进程与托盘继续
    Exit, ///< 完全退出：✕ 即结束进程，运行期间不建托盘
};

inline QString closeBehaviorToString(CloseBehavior behavior)
{
    return behavior == CloseBehavior::Exit ? QStringLiteral("Exit") : QStringLiteral("Tray");
}

inline CloseBehavior closeBehaviorFromString(const QString &text)
{
    return text == QStringLiteral("Exit") ? CloseBehavior::Exit : CloseBehavior::Tray;
}

} // namespace jiwei
