// 统计与报表读门面（`StatsRepository`）的单元测试。
//
// 这一族此前没有门面也没有测试：`StatsPage::loadData()` 是 138 行里 29 次 FFI 调用，
// `ReportWindow` 自己管句柄缓存。收成"值对象快照"之后，那些数字第一次有了可断言的接口面：
//   今日/昨日的口径、报表的**区间语义**、数据变了缓存作废、以及"孤立会话清理是显式维护动作，
//   不是读路径的副作用"。
//
// **夹具不手搓**：直接拿 build/m6-data 里的真实 goals.json 当底座（与 `GoalRowsBatchTest`
// 同一路子），只把会话时间改成"今天/昨天"再自己造一条孤立记录。手写 Preserve 对象试过，
// 极难写对——核心的 `$id` 解析、日期格式（必须带时区偏移）、目标树形状三处都能让整份文件
// 读不出来，而症状只是"数字全是 0"。
//
// 一个坑记在这里：会话时间**必须带时区偏移**（RFC3339）。不带 `+08:00` 会让整份
// sessions.json 读不出来（错误通道给的是 "premature end of input"），统计页一片空白。
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdint>

#include "appcontext.h"
#include "core/CoreError.h"
#include "data/StatsRepository.h"

using namespace jiwei;

namespace
{
/// 真实数据底座（仓库里现成的，见 build/test-e2e.ps1 的用法）。
QString seedGoalsPath()
{
    return QStringLiteral("D:/WORKSPACEprogram/MyProject/jiwei/build/m6-data/积微/goals.json");
}

const char *kOrphanGoalId = "goal-that-was-deleted";

/// 带时区偏移的 RFC3339 时间串（偏移必需，见文件头）。
QString isoAt(int daysFromToday, int hour, int minute)
{
    const QDateTime local(QDate::currentDate().addDays(daysFromToday), QTime(hour, minute));
    return local.toString(Qt::ISODate) + QStringLiteral("+08:00");
}

QJsonArray readArray(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).array();
}

void writeArray(const QString &path, const QJsonArray &items)
{
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    file.write(QJsonDocument(items).toJson(QJsonDocument::Indented));
    file.close();
}

/// 挑一个会话，按给定天数偏移改它的起止时间；返回改过的 Id 列表。
void retime(QJsonArray &sessions, int index, int daysFromToday)
{
    QJsonObject row = sessions.at(index).toObject();
    row[QStringLiteral("StartTime")] = isoAt(daysFromToday, 10, 0);
    row[QStringLiteral("EndTime")] = isoAt(daysFromToday, 10, 25);
    sessions.replace(index, row);
}

/// 报表查询：区间 + 注入的"今天"（生产里窗口用 `QDate::currentDate()`）。
ReportQuery queryFor(const QDate &start, const QDate &end)
{
    return ReportQuery{start, end, QDate::currentDate()};
}

/// 追加一条今天的 1200s 会话（直接改文件，不经过仓库）。
void appendTodaySession(const QString &sessionsPath)
{
    QJsonArray sessions = readArray(sessionsPath);
    QJsonObject extra = sessions.at(0).toObject();
    extra[QStringLiteral("Id")] = QStringLiteral("added-later");
    extra[QStringLiteral("DurationSeconds")] = 1200;
    extra[QStringLiteral("StartTime")] = isoAt(0, 14, 0);
    extra[QStringLiteral("EndTime")] = isoAt(0, 14, 20);
    sessions.append(extra);
    writeArray(sessionsPath, sessions);
}
} // namespace

class StatsRepositoryTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_dir = new QTemporaryDir;
        QVERIFY(m_dir->isValid());
        QDir().mkpath(m_dir->path() + QStringLiteral("/积微"));
        // 设置也指到临时目录：Settings 是单例，用注入的 provider 就够，不必改进程环境变量
        Settings::setFilePathProvider([this]() {
            return m_dir->path() + QStringLiteral("/积微/settings.json");
        });
        m_context = AppContext::load();
        QVERIFY(m_context != nullptr);
        QVERIFY(m_context->stats != nullptr);
    }

    void cleanupTestCase()
    {
        m_context.reset();
        Settings::setFilePathProvider(nullptr);
        delete m_dir;
        m_dir = nullptr;
    }

    void init()
    {
        QVERIFY(m_dir != nullptr);
        const QString dataDir = m_dir->path() + QStringLiteral("/积微");
        // 数据目录指向临时目录（`setDataPath` 会一并把监视器的路径与基线重设，
        // 不必再手写 goalsPath/sessionsPath，也不会去碰真实数据目录）
        m_context->setDataPath(dataDir);
        // 底座：真实 goals.json（含若干目标与它们的 $id 引用）
        QFile::remove(m_context->goalsPath);
        QVERIFY(QFile::copy(seedGoalsPath(), m_context->goalsPath));

        // 会话：把真实会话表里的前三条分别放到今天/今天/昨天，再补一条孤立记录。
        // 具体时长由真实数据决定，所以断言的是**相对关系**（见各用例），不写死秒数。
        QJsonArray source = readArray(QStringLiteral(
            "D:/WORKSPACEprogram/MyProject/jiwei/build/m6-data/积微/sessions.json"));
        QVERIFY2(source.size() >= 3, "底座会话不够");
        QJsonArray sessions;
        for (int i = 0; i < 3; ++i) {
            QJsonObject row = source.at(i).toObject();
            row[QStringLiteral("Id")] = QStringLiteral("seed-%1").arg(i);
            sessions.append(row);
        }
        retime(sessions, 0, 0);
        retime(sessions, 1, 0);
        retime(sessions, 2, -1);

        QJsonObject orphan = sessions.at(0).toObject();
        orphan[QStringLiteral("Id")] = QStringLiteral("orphan");
        orphan[QStringLiteral("GoalId")] = QString::fromLatin1(kOrphanGoalId);
        orphan[QStringLiteral("GoalTitle")] = QStringLiteral("已经删掉的目标");
        orphan[QStringLiteral("DurationSeconds")] = 300;
        sessions.append(orphan);
        writeArray(m_context->sessionsPath, sessions);

        // 数据文件刚被本测试重写：把监视器的 goals 基线对齐到新文件，读快照的指纹
        // 才不会停留在 setDataPath() 时的旧值（ADR-0151）。
        m_context->watcher->rebase(m_context->goalsPath);
        m_context->syncGoalsStamp();
        // 数据文件刚被本测试重写：让缓存作废（生产里由监视器做）
        m_context->stats->onDataChanged();

        // 基准：**读路径不清孤儿**，所以这份快照里包含那 300s；下面的维护用例再单独清。
        const StatsSnapshot snapshot = m_context->stats->stats();
        QVERIFY2(!snapshot.heatCells.isEmpty(), "统计快照不该是空的（夹具读不出来？）");
        m_baselineTodaySeconds = snapshot.todayFocusSeconds;
    }

    void statsReadsTodayAndYesterday()
    {
        const StatsSnapshot snapshot = m_context->stats->stats();
        QCOMPARE(snapshot.heatCells.size(), 84); // 12 周 × 7 天
        QCOMPARE(snapshot.weeklyBars.size(), 7);
        QCOMPARE(snapshot.todayFocusSeconds, m_baselineTodaySeconds);
        QVERIFY(snapshot.todayFocusSeconds > 0);     // 今天确实读到了
        QVERIFY(snapshot.yesterdayFocusSeconds > 0); // 昨天那条也读到了
        QVERIFY(snapshot.streakDays >= 1);
    }

    /// 统计页与目标页共用同一份 goals 读快照（ADR-0151）：同一代内容第二次取数不再解析。
    /// sessions 仍每次重读（它没有解析缓存），所以只断言 goals 的两个计数。
    void statsReusesTheGoalsReadSnapshot()
    {
        jiwei_goals_snapshot_reset();
        const StatsSnapshot first = m_context->stats->stats();
        QVERIFY2(!first.heatCells.isEmpty(), "先取一份有效快照");
        const StatsSnapshot second = m_context->stats->stats();
        QCOMPARE(second.todayFocusSeconds, first.todayFocusSeconds);

        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(misses, uint64_t(1));
        QCOMPARE(hits, uint64_t(1));
        QVERIFY(entries >= uint64_t(1));

        jiwei_goals_snapshot_reset();
    }

    /// 旧的无指纹入口 `jiwei_stats_load` 仍然可用，而且**不参与**读快照：两次加载都重新解析。
    /// 这条同时给导出闸门一个真实调用方（此前只有一条 qWarning 文本里出现过这个名字）。
    void plainStatsLoadIsAlwaysUncached()
    {
        jiwei_goals_snapshot_reset();
        const QByteArray sessions = m_context->sessionsPath.toUtf8();
        const QByteArray goals = m_context->goalsPath.toUtf8();
        {
            HandleGuard<jiwei_stats_free> first(
                jiwei_stats_load(sessions.constData(), goals.constData()));
            QVERIFY(!first.isNull());
            HandleGuard<jiwei_stats_free> second(
                jiwei_stats_load(sessions.constData(), goals.constData()));
            QVERIFY(!second.isNull());
        }

        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(hits, uint64_t(0));
        QCOMPARE(misses, uint64_t(0));
        QCOMPARE(entries, uint64_t(0));
    }

    void onlySessionsAndGoalsInvalidateTheSnapshot()
    {
        // 统计只读 sessions + goals（ADR-0074）：settings.json 变了不该让缓存作废。
        m_context->watcher->stop();   // 这条自己驱动 changed()，不让 1s tick 插进来
        m_context->watcher->rebase(); // 基线对齐到 init() 刚写好的文件

        const StatsSnapshot before = m_context->stats->stats();
        QVERIFY2(!before.heatCells.isEmpty(), "先取一份有效快照");
        QSignalSpy spy(m_context->stats, &StatsRepository::changed);

        // 1) settings.json 变：统计不读它 → 不发 changed
        QFile settingsFile(Settings::filePath());
        QVERIFY2(settingsFile.open(QIODevice::WriteOnly | QIODevice::Truncate),
                 qPrintable(Settings::filePath()));
        settingsFile.write("{\"WorkDuration\": 30}");
        settingsFile.close();
        QVERIFY2(m_context->watcher->changed(), "settings.json 确实变了");
        QCOMPARE(spy.count(), 0); // 但统计不该被叫醒

        // 2) sessions.json 变：统计读它 → 发一次
        QJsonArray sessions = readArray(m_context->sessionsPath);
        QVERIFY(!sessions.isEmpty());
        QJsonObject row = sessions.at(0).toObject();
        row[QStringLiteral("DurationSeconds")] =
            row.value(QStringLiteral("DurationSeconds")).toInt() + 1;
        sessions.replace(0, row);
        writeArray(m_context->sessionsPath, sessions);
        QVERIFY2(m_context->watcher->changed(), "sessions.json 确实变了");
        QCOMPARE(spy.count(), 1);

        // 3) 下一次取数读的是变过之后的文件（缓存确实作废过一次）
        QVERIFY(!m_context->stats->stats().heatCells.isEmpty());

        m_context->watcher->start();
    }

    void orphanCleanupIsExplicitMaintenanceNotAReadSideEffect()
    {
        // 读路径**不写盘**：`stats()` 前后文件行数不变，孤立记录仍然在快照里
        //（它的标题也指向不存在的目标，核心的清理谓词不会把它当成“改过名”而留下）。
        QCOMPARE(readArray(m_context->sessionsPath).size(), 4); // 今天 2 + 昨天 1 + 孤立 1
        const StatsSnapshot withOrphan = m_context->stats->stats();
        QVERIFY2(!withOrphan.heatCells.isEmpty(), "统计快照不该是空的");
        QCOMPARE(withOrphan.todayFocusSeconds, m_baselineTodaySeconds);
        QCOMPARE(readArray(m_context->sessionsPath).size(), 4);

        // 维护动作是显式的写会话（启动时由 main.cpp 调同一个入口）。
        bool cleaned = false;
        m_context->goals->edit([&](GoalRepository::Edit &edit) {
            const MutationResult result = edit.removeOrphanedSessions();
            cleaned = result.success && result.quantity > 0;
        });
        QVERIFY(cleaned);
        QCOMPARE(readArray(m_context->sessionsPath).size(), 3);

        // 清理之后，孤立那条（300s）不再进任何统计口径。
        m_context->stats->onDataChanged();
        const StatsSnapshot after = m_context->stats->stats();
        QCOMPARE(after.todayFocusSeconds, m_baselineTodaySeconds - 300);
    }

    void reportReadsOnlyInsideRange()
    {
        const QDate today = QDate::currentDate();
        const auto todayOnlyOption = m_context->stats->report(queryFor(today, today));
        QVERIFY(todayOnlyOption.has_value());
        const ReportSnapshot &todayOnly = *todayOnlyOption;
        const auto withYesterdayOption =
            m_context->stats->report(queryFor(today.addDays(-1), today));
        QVERIFY(withYesterdayOption.has_value());
        const ReportSnapshot &withYesterday = *withYesterdayOption;

        // 区间语义：加上"昨天"这一天，总时长必须**变大**（昨天那条确实在区间外）。
        // （不断言具体秒数——那取决于核心把哪些会话算进汇总，不是本门面的契约。）
        QVERIFY(withYesterday.overview.totalSeconds > todayOnly.overview.totalSeconds);
        QVERIFY(todayOnly.overview.focusSessionsOfGoals() > 0);

        // 同一天里"各目标总时长之和"应当与总览对得上（同一批会话的两种汇总）
        int goalSum = 0;
        for (const ReportGoalRow &row : todayOnly.goalRows) {
            goalSum += row.totalSeconds;
        }
        QCOMPARE(goalSum, todayOnly.overview.totalSeconds);
    }

    void reportCacheInvalidatedByDataChange()
    {
        const QDate today = QDate::currentDate();
        const auto beforeOption = m_context->stats->report(queryFor(today, today));
        QVERIFY(beforeOption.has_value());
        const ReportSnapshot &before = *beforeOption;

        // 追加一条今天的会话（1200s），然后让缓存作废（监视器在生产里做这件事）
        appendTodaySession(m_context->sessionsPath);
        m_context->stats->onDataChanged();

        const auto afterOption = m_context->stats->report(queryFor(today, today));
        QVERIFY(afterOption.has_value());
        // 总时长按新数据重算（表里多了一条 1200s）
        QVERIFY2(afterOption->overview.totalSeconds > before.overview.totalSeconds,
                 "缓存作废后应当按新数据重算");
        QVERIFY(afterOption->generation > before.generation);
    }

    void reportCacheReusesSameQuery()
    {
        const QDate today = QDate::currentDate();
        const ReportQuery query = queryFor(today, today);
        const auto firstOption = m_context->stats->report(query);
        const auto secondOption = m_context->stats->report(query);
        QVERIFY(firstOption.has_value());
        QVERIFY(secondOption.has_value());
        // 同一 query 直接复用：查询与数据代都不变。
        QVERIFY(firstOption->query == secondOption->query);
        QCOMPARE(firstOption->generation, secondOption->generation);
        QCOMPARE(firstOption->goalRows.size(), secondOption->goalRows.size());
    }

    /// 不同 start / end / asOf 是三个不同的身份，不能像旧的位拼接键那样撞在一起。
    void differentQueryIdentityDoesNotCollide()
    {
        const QDate today = QDate::currentDate();
        const ReportQuery base = queryFor(today, today);
        const ReportQuery otherStart = queryFor(today.addDays(-1), today);
        const ReportQuery otherEnd = queryFor(today, today.addDays(1));
        const ReportQuery otherAsOf{today, today, today.addDays(-1)};

        const auto baseOption = m_context->stats->report(base);
        const auto startOption = m_context->stats->report(otherStart);
        const auto endOption = m_context->stats->report(otherEnd);
        const auto asOfOption = m_context->stats->report(otherAsOf);
        QVERIFY(baseOption.has_value());
        QVERIFY(startOption.has_value());
        QVERIFY(endOption.has_value());
        QVERIFY(asOfOption.has_value());

        QVERIFY(startOption->query != baseOption->query);
        QVERIFY(endOption->query != baseOption->query);
        QVERIFY(asOfOption->query != baseOption->query);
        QVERIFY(asOfOption->query.asOf == today.addDays(-1));
        // 数据没变，代不变；换的只是查询身份。
        QCOMPARE(startOption->generation, baseOption->generation);
    }

    /// 跨零点：同一 start/end、不同 asOf 必须得到不同的快照身份（旧实现只剩低 16 位，
    /// 与 start 的高位重叠）。
    void crossMidnightUsesAsOfInIdentity()
    {
        const QDate today = QDate::currentDate();
        const auto beforeOption = m_context->stats->report(ReportQuery{today, today, today});
        const auto afterOption =
            m_context->stats->report(ReportQuery{today, today, today.addDays(1)});
        QVERIFY(beforeOption.has_value());
        QVERIFY(afterOption.has_value());
        QVERIFY(beforeOption->query != afterOption->query);
        QVERIFY(beforeOption->query.start == afterOption->query.start);
        QVERIFY(beforeOption->query.end == afterOption->query.end);
        QVERIFY(beforeOption->query.asOf != afterOption->query.asOf);
    }

    /// 同一 query 在数据文件悄悄变化后仍命中缓存；直到 `onDataChanged()` 推进数据代
    /// 才重新取数。
    void dataChangeAdvancesGenerationAndInvalidatesCache()
    {
        m_context->watcher->stop(); // 这条自己驱动 changed()，不让 1s tick 插进来
        const QDate today = QDate::currentDate();
        const ReportQuery query = queryFor(today, today);
        const auto firstOption = m_context->stats->report(query);
        QVERIFY(firstOption.has_value());
        const quint64 firstGeneration = firstOption->generation;
        const int firstTotal = firstOption->overview.totalSeconds;

        // 直接改文件、不通知仓库：同一 query 仍应命中缓存，读到的是旧数。
        appendTodaySession(m_context->sessionsPath);
        const auto cachedOption = m_context->stats->report(query);
        QVERIFY(cachedOption.has_value());
        QCOMPARE(cachedOption->generation, firstGeneration);
        QCOMPARE(cachedOption->overview.totalSeconds, firstTotal);

        // 数据变化：代前进，下一次取数按新文件重算。
        m_context->stats->onDataChanged();
        const auto refreshedOption = m_context->stats->report(query);
        QVERIFY(refreshedOption.has_value());
        QVERIFY(refreshedOption->generation > firstGeneration);
        QVERIFY(refreshedOption->overview.totalSeconds > firstTotal);

        m_context->watcher->start();
    }

    /// `stats()` 不再顺手清报表缓存：统计页的读操作不能踢掉打开着的报表窗的缓存。
    void statsDoesNotClearTheReportCache()
    {
        m_context->watcher->stop();
        const QDate today = QDate::currentDate();
        const ReportQuery query = queryFor(today, today);
        const auto beforeOption = m_context->stats->report(query);
        QVERIFY(beforeOption.has_value());
        const quint64 generation = beforeOption->generation;
        const int beforeTotal = beforeOption->overview.totalSeconds;

        // 文件里多一条会话；`stats()` 会读到它，但不应借此清掉报表缓存。
        appendTodaySession(m_context->sessionsPath);
        const StatsSnapshot statsAfter = m_context->stats->stats();
        QVERIFY2(!statsAfter.heatCells.isEmpty(), "stats() 本身仍应正常取数");

        const auto afterStatsOption = m_context->stats->report(query);
        QVERIFY(afterStatsOption.has_value());
        QCOMPARE(afterStatsOption->generation, generation);
        QCOMPARE(afterStatsOption->overview.totalSeconds, beforeTotal);

        // 真正的失效只在数据代推进之后。
        m_context->stats->onDataChanged();
        const auto refreshedOption = m_context->stats->report(query);
        QVERIFY(refreshedOption.has_value());
        QVERIFY(refreshedOption->overview.totalSeconds > beforeTotal);

        m_context->watcher->start();
    }

    /// 非法查询返回空 optional，且不碰已有缓存。
    void invalidQueryReturnsNoValueAndKeepsCache()
    {
        const QDate today = QDate::currentDate();
        const ReportQuery valid = queryFor(today, today);
        const auto validOption = m_context->stats->report(valid);
        QVERIFY(validOption.has_value());

        QVERIFY(!m_context->stats->report(ReportQuery{}).has_value());
        const ReportQuery inverted{today.addDays(1), today, today};
        QVERIFY(!m_context->stats->report(inverted).has_value());

        const auto againOption = m_context->stats->report(valid);
        QVERIFY(againOption.has_value());
        QCOMPARE(againOption->generation, validOption->generation);
        QCOMPARE(againOption->overview.totalSeconds, validOption->overview.totalSeconds);
    }

    /// 报表与统计页/目标页共用同一份 goals 读快照（ADR-0151）：同区间命中报表缓存不算，
    /// 推一次数据失效后重新取数，goals 只该未命中一次、之后命中。
    void reportReusesTheGoalsReadSnapshot()
    {
        jiwei_goals_snapshot_reset();
        const QDate today = QDate::currentDate();
        const ReportQuery query = queryFor(today, today);
        const auto firstOption = m_context->stats->report(query);
        QVERIFY(firstOption.has_value());

        // 模拟“数据文件变了、但 goals 内容没变”：报表缓存作废，重新取数。
        m_context->stats->onDataChanged();
        const auto secondOption = m_context->stats->report(query);
        QVERIFY(secondOption.has_value());
        QCOMPARE(secondOption->goalRows.size(), firstOption->goalRows.size());

        uint64_t hits = 0;
        uint64_t misses = 0;
        uint64_t entries = 0;
        jiwei_goals_snapshot_stats(&hits, &misses, &entries);
        QCOMPARE(misses, uint64_t(1));
        QCOMPARE(hits, uint64_t(1));
        QVERIFY(entries >= uint64_t(1));

        jiwei_goals_snapshot_reset();
    }

private:
    QTemporaryDir *m_dir = nullptr;
    std::unique_ptr<AppContext> m_context;
    int m_baselineTodaySeconds = 0; // 读快照里的"今天"秒数（含那条待清理的孤立记录）
};

QTEST_MAIN(StatsRepositoryTest)
#include "StatsRepositoryTest.moc"
