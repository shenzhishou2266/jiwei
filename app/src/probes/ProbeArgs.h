// 探针命令行参数的**一次解析**：把 `--flag` 的位置收进一张表，供 `runProbes` 反复查询。
//
// 为什么要有它：`runProbes` 里原先有 119 处 `args.indexOf("--flag")` 与 34 处
// `args.contains("--flag")`，每处都从 argv 头扫到尾。flag 少的时候这不值一提，但它是
// "一个 flag 的知识散在 3,400 行里"的入口：加一个探针要先翻一遍分发函数，再决定
// `indexOf` 该写在哪、后面跟几个参数该由谁检查。
//
// 这一层只回答两个问题：**这个 flag 在不在**、**它后面那个值是什么**。它不执行任何探针，
// 也不碰窗口；真正的分发仍由 `runProbes` 按自己的顺序做（把 142 个处理块搬进表是下一步）。
//
// 语义与 `QStringList` 保持一致：同名 flag 取**第一次**出现的位置（与 `indexOf` 相同）；
// "值"是紧跟在 flag 之后、且本身不以 `--` 开头的那个 token（与现有各处的
// `!args.at(i + 1).startsWith("--")` 判据相同）。
#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace jiwei
{
namespace probes
{

class ProbeArgs
{
public:
    explicit ProbeArgs(const QStringList &arguments);

    /// 这个 flag 在 argv 里吗（等价于原来的 `args.contains(flag)`）。
    bool has(const QString &flag) const;

    /// flag 的位置；不存在时 -1（等价于原来的 `args.indexOf(flag)`）。
    int indexOf(const QString &flag) const;

    /// flag 后面那个值；flag 不在、或后面紧跟另一个 `--flag` 时返回空串。
    QString value(const QString &flag) const;

    /// 原始 argv（调用方仍按位置取多个参数时用）。
    const QStringList &list() const { return m_arguments; }

private:
    QStringList m_arguments;
    QHash<QString, int> m_positions;
};

} // namespace probes
} // namespace jiwei
