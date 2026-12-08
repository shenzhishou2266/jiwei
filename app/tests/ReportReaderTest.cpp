// 报表读接缝（`data/ReportReader` + `windows/ReportRender`，ADR-0010 后续）的单测。
//
// 报表窗原先拿整个 `AppContext`，因此没有单测：窗口只能靠真人点。这里钉住两件
// 脱离界面就能验的事：
//   - `ReportRenderGate` 的渲染身份：同一 query + generation 不重绘，新数据代重绘，
//     `nullopt` 失败保留旧画面（身份不动）；fake reader 与生产 adapter 同形；
//   - `StatsReportReader` 只是转发：仓库的 `changed()` 原样出来，`load()` 原样进去；
//   - 接收方销毁后 Qt 自动断开，不再有悬空回调（`QPointer` + 计数）。
//
// 不做 `ReportWindow` GUI 用例：它住在 `jiwei` 可执行目标里（连带 Theme / HoverEffects /
// CalendarDatePicker 一整套控件）。为一条身份判定把这套拖进测试得不偿失；判定本身已经
// 抽成纯口径，adapter 与信号生命周期也在这里覆盖。
#include <QDate>
#include <QPointer>
#include <QtTest>

#include "data/ReportReader.h"
#include "data/StatsRepository.h"
#include "windows/ReportRender.h"

using namespace jiwei;

namespace
{

ReportQuery queryFor(const QDate &start, int days = 0)
{
    return ReportQuery{start, start.addDays(days), start};
}

ReportSnapshot snapshotFor(const ReportQuery &query, quint64 generation, int pomodoroCount = 0)
{
    ReportSnapshot snapshot;
    snapshot.query = query;
    snapshot.generation = generation;
    snapshot.overview.pomodoroCount = pomodoroCount;
    return snapshot;
}

/// 测试用 reader：返回 `next`，可以按需触发 `changed()`。
class FakeReportReader : public ReportReader
{
public:
    std::optional<ReportSnapshot> next;

    std::optional<ReportSnapshot> load(const ReportQuery &query) override
    {
        ++loadCalls;
        lastQuery = query;
        return next;
    }

    void notifyChanged() { emit changed(); }

    int loadCalls = 0;
    ReportQuery lastQuery;
};

} // namespace

class ReportReaderTest : public QObject
{
    Q_OBJECT

private slots:
    void sameQueryAndGenerationSkipsRedraw()
    {
        ReportRenderGate gate;
        const ReportQuery query = queryFor(QDate(2026, 11, 8), 6);

        QVERIFY(gate.observe(snapshotFor(query, 3)) == ReportRenderGate::Decision::Render);
        // 内容即使不同，只要身份（query + generation）没变，就不该重绘。
        QVERIFY(gate.observe(snapshotFor(query, 3, 99)) == ReportRenderGate::Decision::Skip);
        QVERIFY(gate.hasRendered());
        QVERIFY(gate.renderedQuery() == query);
        QCOMPARE(gate.renderedGeneration(), quint64(3));
    }

    void newGenerationRedraws()
    {
        ReportRenderGate gate;
        const ReportQuery query = queryFor(QDate(2026, 11, 8), 6);

        QVERIFY(gate.observe(snapshotFor(query, 3)) == ReportRenderGate::Decision::Render);
        QVERIFY(gate.observe(snapshotFor(query, 4)) == ReportRenderGate::Decision::Render);
        QCOMPARE(gate.renderedGeneration(), quint64(4));
    }

    void queryChangeRedraws()
    {
        ReportRenderGate gate;
        const QDate day(2026, 11, 8);

        QVERIFY(gate.observe(snapshotFor(queryFor(day, 6), 1))
                == ReportRenderGate::Decision::Render);
        QVERIFY(gate.observe(snapshotFor(queryFor(day, 7), 1))
                == ReportRenderGate::Decision::Render);
    }

    void failureKeepsPreviousPicture()
    {
        ReportRenderGate gate;
        const ReportQuery query = queryFor(QDate(2026, 11, 8), 6);

        QVERIFY(gate.observe(snapshotFor(query, 3)) == ReportRenderGate::Decision::Render);
        QVERIFY(gate.observe(std::nullopt) == ReportRenderGate::Decision::KeepOld);
        // 失败没有动身份：同一份快照回来仍然是"已渲染"。
        QVERIFY(gate.observe(snapshotFor(query, 3)) == ReportRenderGate::Decision::Skip);
    }

    void beforeFirstSnapshotEverythingRenders()
    {
        ReportRenderGate gate;
        const ReportQuery query = queryFor(QDate(2026, 11, 8));

        // 第一份成功快照必须重绘，即使 generation 是 0。
        QVERIFY(gate.observe(snapshotFor(query, 0)) == ReportRenderGate::Decision::Render);
        QVERIFY(gate.observe(snapshotFor(query, 0)) == ReportRenderGate::Decision::Skip);
    }

    void fakeReaderDrivesTheSameIdentityRules()
    {
        FakeReportReader reader;
        ReportRenderGate gate;
        const ReportQuery query = queryFor(QDate(2026, 11, 8), 6);
        int renders = 0;
        const auto pull = [&]() {
            if (gate.observe(reader.load(query)) == ReportRenderGate::Decision::Render) {
                ++renders;
            }
        };

        reader.next = snapshotFor(query, 7, 1);
        pull();
        QCOMPARE(renders, 1);

        reader.next = snapshotFor(query, 7, 2); // 同代不同内容：窗口不该被重绘
        pull();
        QCOMPARE(renders, 1);

        reader.next = snapshotFor(query, 8, 2);
        pull();
        QCOMPARE(renders, 2);

        reader.next.reset(); // 取数失败：保留旧画面
        pull();
        QCOMPARE(renders, 2);

        reader.next = snapshotFor(query, 8, 2); // 失败没动身份，同一代仍然跳过
        pull();
        QCOMPARE(renders, 2);

        QCOMPARE(reader.loadCalls, 5);
    }

    void adapterForwardsRepositoryChanged()
    {
        StatsRepository repository(nullptr);
        StatsReportReader reader(repository);
        QSignalSpy spy(&reader, &ReportReader::changed);

        repository.onDataChanged();
        QCOMPARE(spy.count(), 1);

        repository.onDataChanged();
        QCOMPARE(spy.count(), 2);
    }

    void adapterLoadDelegatesToRepository()
    {
        StatsRepository repository(nullptr);
        StatsReportReader reader(repository);

        // 没有上下文时仓库的 report() 返回空 optional；adapter 不添油加醋。
        QVERIFY(!reader.load(queryFor(QDate(2026, 11, 8))).has_value());
    }

    void destroyedReceiverIsNotNotified()
    {
        FakeReportReader reader;
        auto *receiver = new QObject;
        QPointer<QObject> alive(receiver);
        int calls = 0;
        QObject::connect(&reader, &ReportReader::changed, receiver, [&calls]() { ++calls; });

        reader.notifyChanged();
        QCOMPARE(calls, 1);

        delete receiver;
        QVERIFY(alive.isNull());
        reader.notifyChanged(); // 自动断开：不应再碰到已销毁的接收方
        QCOMPARE(calls, 1);
    }
};

QTEST_GUILESS_MAIN(ReportReaderTest)

#include "ReportReaderTest.moc"
