// 报表窗的窄读接缝：只回答「按这个查询取一份报表快照」和「数据变了没有」。
//
// `ReportWindow` 原先必须拿整个 `AppContext`，实际只读 `stats->report()` 与
// `stats->changed`。于是报表窗没法脱离启动装配做单测，读者也看不出它到底依赖
// 哪几件事。这里把这两件单独拎出来：
//   - `load(query)` 与 `StatsRepository::report()` 同形（`std::optional` 表示失败）；
//   - `changed()` 是 QObject 信号，和仓库一样走 Qt 的自动断开，窗口销毁后不会
//     留下悬空回调；
//   - `StatsReportReader` 是生产 adapter：包一份**应用寿命**的 `StatsRepository`
//     （由 `AppContext` 持有），只做转发，不复制缓存/失效逻辑（ADR-0010）。
#pragma once

#include <QObject>

#include <optional>

#include "data/ReportQuery.h"
#include "data/StatsRepository.h"

namespace jiwei
{

class ReportReader : public QObject
{
    Q_OBJECT

public:
    explicit ReportReader(QObject *parent = nullptr);
    ~ReportReader() override;

    /// 取一份报表快照；失败返回空 optional，调用方据此保留旧画面。
    virtual std::optional<ReportSnapshot> load(const ReportQuery &query) = 0;

signals:
    /// 数据文件变了：下一次 `load()` 会拿到新的 `generation`。
    void changed();
};

/// 生产 adapter：把读请求与变更通知原样转给 `StatsRepository`。
///
/// 生命周期必须包住所有 `ReportWindow`：`AppContext` 在 `stats` 之后、窗口之前
/// 创建，并在析构时先于 `stats` 删除。
class StatsReportReader : public ReportReader
{
public:
    explicit StatsReportReader(StatsRepository &repository, QObject *parent = nullptr);

    std::optional<ReportSnapshot> load(const ReportQuery &query) override;

private:
    StatsRepository &m_repository;
};

} // namespace jiwei
