#include "data/ReportReader.h"

namespace jiwei
{

ReportReader::ReportReader(QObject *parent) : QObject(parent) {}

ReportReader::~ReportReader() = default;

StatsReportReader::StatsReportReader(StatsRepository &repository, QObject *parent)
    : ReportReader(parent)
    , m_repository(repository)
{
    // 信号转信号：缓存/数据代的归属仍只在 `StatsRepository`（ADR-0010），
    // 这里只是把通知送到不认数据层的报表窗。
    connect(&m_repository, &StatsRepository::changed, this, &ReportReader::changed);
}

std::optional<ReportSnapshot> StatsReportReader::load(const ReportQuery &query)
{
    return m_repository.report(query);
}

} // namespace jiwei
