// 探针目录：一个 flag 一行（名字 + 一句话），可以打印出来、也被测试盯着。
//
// 为什么需要它：`ProbeRunner::runProbes()` 里有 60 多个 `--flag`，而**没有任何地方给出
// 完整清单**——只能靠翻那个 1200 行的分发函数，或者读 README 里零散的引用。实测 README
// 提到 65 个 flag 里的 48 个，剩下 17 个（含当时刚加的 `--debug-session-conflict`）谁也
// 不知道存在。
//
// 用法：
//   jiwei.exe --probe-list          # 打印目录并退出（人读；也是文档表格的来源）
//   ProbeCatalogTest                   # 盯住"代码里的 flag 都在目录里"（反之亦然）
//
// 加新探针时只要在下面那张表里加一行：漏了测试会失败，加了不存在的 flag 也会失败。
// **flag 的完整清单以本文件为准**，README 只讲重点几个的用法与实测数字。
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace jiwei::probes
{

struct ProbeEntry
{
    QString flag;        // 形如 "--debug-widget-sync"
    QString description; // 一句话：它做什么、产出什么
};

/// 全部探针 flag（按名字排序，与 `--probe-list` 的输出一致）。
QVector<ProbeEntry> probeCatalog();

/// `--probe-list` 的输出：每个 flag 一行（名字对齐 + 描述）。
QStringList formatProbeCatalog();

} // namespace jiwei::probes
