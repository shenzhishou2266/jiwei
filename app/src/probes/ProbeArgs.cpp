#include "probes/ProbeArgs.h"

namespace jiwei
{
namespace probes
{

ProbeArgs::ProbeArgs(const QStringList &arguments)
    : m_arguments(arguments)
{
    m_positions.reserve(m_arguments.size());
    for (int i = 0; i < m_arguments.size(); ++i) {
        const QString &argument = m_arguments.at(i);
        if (!argument.startsWith(QLatin1String("--"))) {
            continue;
        }
        // 同名 flag 取第一次出现的位置：与 `QStringList::indexOf` 的语义一致。
        if (!m_positions.contains(argument)) {
            m_positions.insert(argument, i);
        }
    }
}

bool ProbeArgs::has(const QString &flag) const
{
    return m_positions.contains(flag);
}

int ProbeArgs::indexOf(const QString &flag) const
{
    return m_positions.value(flag, -1);
}

QString ProbeArgs::value(const QString &flag) const
{
    const int index = indexOf(flag);
    if (index < 0 || index + 1 >= m_arguments.size()) {
        return QString();
    }
    const QString &next = m_arguments.at(index + 1);
    if (next.startsWith(QLatin1String("--"))) {
        return QString();
    }
    return next;
}

} // namespace probes
} // namespace jiwei
