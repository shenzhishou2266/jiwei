// 报表渲染身份（纯口径）：同一份快照不重绘，新数据代才重绘，取数失败保留旧画面。
//
// 这段判定原先埋在 `ReportWindow::loadReport()` 里，靠窗口的三个成员
// （`m_renderedQuery` / `m_renderedGeneration` / `m_hasRenderedSnapshot`）表达。
// 抽出来之后单测不用建 `ReportWindow`，也不会因为报表窗在 app 目标里而测不到。
//
// 语义（ADR-0010 后续的 `ReportSnapshot{query,generation}`）：
//   - `nullopt`：失败，**不动**已渲染身份，窗口保留旧画面；
//   - `query` 与 `generation` 都和上一次渲染的相同：跳过重绘；
//   - 任一变化：重绘，并把新身份记下来。
#pragma once

#include <optional>

#include "data/StatsRepository.h"

namespace jiwei
{

class ReportRenderGate
{
public:
    enum class Decision
    {
        Render,  ///< 新快照：调用方应重绘
        Skip,    ///< 同一 query + generation：跳过重绘
        KeepOld, ///< 取数失败：保留上一次的画面，身份不变
    };

    Decision observe(const std::optional<ReportSnapshot> &snapshot)
    {
        if (!snapshot.has_value()) {
            return Decision::KeepOld;
        }
        if (m_hasRendered && snapshot->query == m_query
            && snapshot->generation == m_generation) {
            return Decision::Skip;
        }
        m_query = snapshot->query;
        m_generation = snapshot->generation;
        m_hasRendered = true;
        return Decision::Render;
    }

    bool hasRendered() const { return m_hasRendered; }
    const ReportQuery &renderedQuery() const { return m_query; }
    quint64 renderedGeneration() const { return m_generation; }

private:
    ReportQuery m_query;
    quint64 m_generation = 0;
    bool m_hasRendered = false;
};

} // namespace jiwei
