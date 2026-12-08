// 闹钟写流程（ADR-0139）：假 dialog draft + 假 write，钉住
// “输入错误回填说明行再重开 / 写失败提示（删除时回滚）/ 取消 / 无改动 / 简单写”。
#include "pages/AlarmEditFlow.h"

#include <QtTest>

#include <optional>
#include <utility>

using namespace jiwei;

namespace
{

AlarmMutationResult success()
{
    AlarmMutationResult result;
    result.success = true;
    return result;
}

AlarmMutationResult failure(AlarmErrorKind kind, const QString &error = QStringLiteral("失败"))
{
    AlarmMutationResult result;
    result.kind = kind;
    result.error = error;
    return result;
}

AlarmPageDraft pageDraft(const QString &name, bool deleted = false)
{
    AlarmPageDraft draft;
    draft.name = name;
    draft.deleted = deleted;
    return draft;
}

AlarmDraft alarmDraft(const QString &time, bool deleted = false,
                      const QString &label = QStringLiteral("起床"))
{
    AlarmDraft draft;
    draft.time = time;
    draft.label = label;
    draft.sound = QStringLiteral("音效一");
    draft.enabled = true;
    draft.deleted = deleted;
    return draft;
}

/// 一次流程用到的全部假数据与捕获；`ports()` 把引用绑进去。
struct Script
{
    QVector<AlarmWriteRequest> requests;
    QVector<AlarmMutationResult> results;
    QVector<std::optional<AlarmPageDraft>> pageDrafts;
    QVector<std::optional<AlarmDraft>> alarmDrafts;
    QVector<QString> explanations;
    QVector<QPair<QString, bool>> failures;
    int pageIndex = 0;
    int alarmIndex = 0;
    int writeIndex = 0;
};

AlarmEditPorts portsFor(Script &script)
{
    AlarmEditPorts ports;
    ports.write = [&script](const AlarmWriteRequest &request) {
        script.requests.append(request);
        if (script.writeIndex < script.results.size()) {
            return script.results.at(script.writeIndex++);
        }
        return success();
    };
    ports.nextPageDraft = [&script]() -> std::optional<AlarmPageDraft> {
        if (script.pageIndex < script.pageDrafts.size()) {
            return script.pageDrafts.at(script.pageIndex++);
        }
        return std::nullopt;
    };
    ports.nextAlarmDraft = [&script]() -> std::optional<AlarmDraft> {
        if (script.alarmIndex < script.alarmDrafts.size()) {
            return script.alarmDrafts.at(script.alarmIndex++);
        }
        return std::nullopt;
    };
    ports.showPageExplanation = [&script](const QString &text) {
        script.explanations.append(text);
    };
    ports.showFailure = [&script](const QString &title, const AlarmMutationResult &, bool rollback) {
        script.failures.append({title, rollback});
    };
    return ports;
}

} // namespace

class AlarmEditFlowTest : public QObject
{
    Q_OBJECT

private slots:
    void addPageCancelWritesNothing()
    {
        Script script;
        script.pageDrafts = {std::nullopt};

        const AlarmEditOutcome outcome = AlarmEditFlow(portsFor(script)).addPage();

        QVERIFY(outcome == AlarmEditOutcome::Cancelled);
        QVERIFY(script.requests.isEmpty());
        QVERIFY(script.explanations.isEmpty());
        QVERIFY(script.failures.isEmpty());
    }

    void addPageFillsExplanationOnInputErrorThenSaves()
    {
        Script script;
        script.pageDrafts = {pageDraft(QStringLiteral("新页 1")),
                             pageDraft(QStringLiteral("新页 2"))};
        script.results = {failure(AlarmErrorKind::Validation, QStringLiteral("页名不能为空")),
                          success()};

        const AlarmEditOutcome outcome = AlarmEditFlow(portsFor(script)).addPage();

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::AddPage);
        QCOMPARE(script.requests.at(0).name, QStringLiteral("新页 1"));
        QCOMPARE(script.requests.at(1).name, QStringLiteral("新页 2"));
        QCOMPARE(script.explanations.size(), 1);
        QCOMPARE(script.explanations.at(0), QStringLiteral("页名不能为空"));
        QVERIFY(script.failures.isEmpty());
    }

    void addPageShowsSaveFailureWithoutRollbackAndKeepsTrying()
    {
        Script script;
        script.pageDrafts = {pageDraft(QStringLiteral("A")), pageDraft(QStringLiteral("B"))};
        script.results = {failure(AlarmErrorKind::SaveFailed, QStringLiteral("io")), success()};

        const AlarmEditOutcome outcome = AlarmEditFlow(portsFor(script)).addPage();

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这个闹钟页没能保存"));
        QVERIFY(!script.failures.at(0).second);
        QVERIFY(script.explanations.isEmpty());
    }

    void editPageUnchangedNameWritesNothing()
    {
        Script script;
        script.pageDrafts = {pageDraft(QStringLiteral("日常"))};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).editPage(QStringLiteral("p1"), QStringLiteral("日常"));

        QVERIFY(outcome == AlarmEditOutcome::NoChange);
        QVERIFY(script.requests.isEmpty());
    }

    void editPageRenamesAndDeletes()
    {
        {
            Script script;
            script.pageDrafts = {pageDraft(QStringLiteral("休闲"))};
            const AlarmEditOutcome outcome = AlarmEditFlow(portsFor(script)).editPage(
                QStringLiteral("p1"), QStringLiteral("日常"));
            QVERIFY(outcome == AlarmEditOutcome::Saved);
            QCOMPARE(script.requests.size(), 1);
            QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::RenamePage);
            QCOMPARE(script.requests.at(0).pageId, QStringLiteral("p1"));
            QCOMPARE(script.requests.at(0).name, QStringLiteral("休闲"));
        }
        {
            Script script;
            script.pageDrafts = {pageDraft(QStringLiteral("日常"), true)};
            const AlarmEditOutcome outcome = AlarmEditFlow(portsFor(script)).editPage(
                QStringLiteral("p1"), QStringLiteral("日常"));
            QVERIFY(outcome == AlarmEditOutcome::Saved);
            QCOMPARE(script.requests.size(), 1);
            QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::DeletePage);
            QCOMPARE(script.requests.at(0).pageId, QStringLiteral("p1"));
        }
    }

    void editPageInputErrorReopensThenSaves()
    {
        Script script;
        script.pageDrafts = {pageDraft(QStringLiteral("休闲")), pageDraft(QStringLiteral("临时"))};
        script.results = {
            failure(AlarmErrorKind::Validation, QStringLiteral("已经有同名页「休闲」")),
            success()};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).editPage(QStringLiteral("p1"), QStringLiteral("日常"));

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QCOMPARE(script.explanations.size(), 1);
        QCOMPARE(script.explanations.at(0), QStringLiteral("已经有同名页「休闲」"));
        QVERIFY(script.failures.isEmpty());
    }

    void editPageSaveFailureRollsBackThenRetries()
    {
        Script script;
        script.pageDrafts = {pageDraft(QStringLiteral("休闲")), pageDraft(QStringLiteral("休闲2"))};
        script.results = {failure(AlarmErrorKind::SaveFailed), success()};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).editPage(QStringLiteral("p1"), QStringLiteral("日常"));

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这个闹钟页没能保存"));
        QVERIFY(script.failures.at(0).second);
    }

    void addAlarmTreatsFieldErrorsAsSaveFailure()
    {
        // 闹钟对话框没有说明行：时间 / 文本 / 音效错误仍走「保存失败」，与页面原行为一致。
        Script script;
        script.alarmDrafts = {alarmDraft(QStringLiteral("7:00")),
                              alarmDraft(QStringLiteral("07:00"))};
        script.results = {
            failure(AlarmErrorKind::Validation, QStringLiteral("时间格式应为 HH:mm: 7:00")),
            success()};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).addAlarm(QStringLiteral("p1"));

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::AddAlarm);
        QCOMPARE(script.requests.at(0).pageId, QStringLiteral("p1"));
        QVERIFY(script.explanations.isEmpty());
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这条闹钟没能保存"));
        QVERIFY(!script.failures.at(0).second);
    }

    void addAlarmCancelAndDeletedDraftCancel()
    {
        {
            Script script;
            script.alarmDrafts = {std::nullopt};
            QVERIFY(AlarmEditFlow(portsFor(script)).addAlarm(QStringLiteral("p1"))
                    == AlarmEditOutcome::Cancelled);
            QVERIFY(script.requests.isEmpty());
        }
        {
            Script script;
            script.alarmDrafts = {alarmDraft(QStringLiteral("07:00"), true)};
            QVERIFY(AlarmEditFlow(portsFor(script)).addAlarm(QStringLiteral("p1"))
                    == AlarmEditOutcome::Cancelled);
            QVERIFY(script.requests.isEmpty());
        }
    }

    void editAlarmDeleteFailureRollsBack()
    {
        Script script;
        script.alarmDrafts = {alarmDraft(QStringLiteral("07:00"), true),
                              alarmDraft(QStringLiteral("07:00"), true)};
        script.results = {failure(AlarmErrorKind::SaveFailed), success()};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).editAlarm(QStringLiteral("a1"));

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::DeleteAlarm);
        QCOMPARE(script.requests.at(0).alarmId, QStringLiteral("a1"));
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这次修改没能保存"));
        QVERIFY(script.failures.at(0).second);
    }

    void editAlarmUpdateFailureDoesNotRollback()
    {
        Script script;
        script.alarmDrafts = {alarmDraft(QStringLiteral("08:00")),
                              alarmDraft(QStringLiteral("08:05"))};
        script.results = {failure(AlarmErrorKind::SaveFailed), success()};

        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).editAlarm(QStringLiteral("a1"));

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 2);
        QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::UpdateAlarm);
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这条闹钟没能保存"));
        QVERIFY(!script.failures.at(0).second);
    }

    void mutateReportsFailureAndRollback()
    {
        Script script;
        script.results = {failure(AlarmErrorKind::SaveFailed)};

        AlarmWriteRequest request;
        request.action = AlarmWriteRequest::Action::SetPageEnabled;
        request.pageId = QStringLiteral("p1");
        request.enabled = false;
        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).mutate(request, QStringLiteral("这次修改没能保存"),
                                                   true);

        QVERIFY(outcome == AlarmEditOutcome::Failed);
        QCOMPARE(script.requests.size(), 1);
        QVERIFY(script.requests.at(0).action == AlarmWriteRequest::Action::SetPageEnabled);
        QCOMPARE(script.failures.size(), 1);
        QCOMPARE(script.failures.at(0).first, QStringLiteral("这次修改没能保存"));
        QVERIFY(script.failures.at(0).second);
    }

    void mutateSuccessReportsNothing()
    {
        Script script;
        script.results = {success()};

        AlarmWriteRequest request;
        request.action = AlarmWriteRequest::Action::DeleteAlarm;
        request.alarmId = QStringLiteral("a1");
        const AlarmEditOutcome outcome =
            AlarmEditFlow(portsFor(script)).mutate(request, QStringLiteral("这次修改没能保存"),
                                                   true);

        QVERIFY(outcome == AlarmEditOutcome::Saved);
        QCOMPARE(script.requests.size(), 1);
        QVERIFY(script.failures.isEmpty());
    }
};

QTEST_APPLESS_MAIN(AlarmEditFlowTest)
#include "AlarmEditFlowTest.moc"
