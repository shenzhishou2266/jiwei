// 详情窗累计时长的刷新触发点（架构审查候选 02）。
//
// 钉住三件事：
//   1. 打开后空闲：一次 goals.json 都不读（改前是 1s 定时器每秒一次整份解析）；
//   2. 外部写一次 goals.json：恰好读一次，标签更新到新时长；
//   3. 只写 sessions.json（计时落盘）：不读、标签不动。
//
// 不经过 `AppContext::load()` 的启动装配：这里只要 Watcher + GoalRepository，
// 免得启动期维护（补全局目标/迁移/清孤儿）顺手写文件，把"外部写一次"混进基线。
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtTest>

#include "appcontext.h"
#include "data/DataChange.h"
#include "pages/goals_dialogs.h"

namespace
{
/// 写一份能被 `load_goals` 读回来的最小目标（字段齐全才不会被 preserve/serde 丢掉）。
bool writeGoals(const QString &path, int elapsedSeconds)
{
    QJsonObject goal;
    goal.insert(QStringLiteral("Id"), QStringLiteral("g1"));
    goal.insert(QStringLiteral("Title"), QStringLiteral("测试目标"));
    goal.insert(QStringLiteral("Description"), QString());
    goal.insert(QStringLiteral("ProcessAnalysis"), QString());
    goal.insert(QStringLiteral("ResultFeedback"), QString());
    goal.insert(QStringLiteral("Status"), 0);
    goal.insert(QStringLiteral("Type"), 0);
    goal.insert(QStringLiteral("CreatedAt"), QStringLiteral("2026-06-07T09:00:00+08:00"));
    goal.insert(QStringLiteral("UpdatedAt"), QStringLiteral("2026-10-05T21:00:00+08:00"));
    goal.insert(QStringLiteral("TotalElapsedSeconds"), elapsedSeconds);
    goal.insert(QStringLiteral("Children"), QJsonArray());
    goal.insert(QStringLiteral("Timeline"), QJsonArray());

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.write(QJsonDocument(QJsonArray{goal}).toJson(QJsonDocument::Indented));
    return true;
}

bool writeText(const QString &path, const QByteArray &bytes, QIODevice::OpenMode mode)
{
    QFile file(path);
    if (!file.open(mode)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}
} // namespace

class GoalDetailDurationTest : public QObject
{
    Q_OBJECT

private slots:
    void durationLoadsOnlyWhenGoalsActuallyChange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString goalsPath = dir.filePath(QStringLiteral("goals.json"));
        const QString sessionsPath = dir.filePath(QStringLiteral("sessions.json"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        QVERIFY(writeGoals(goalsPath, 120));
        QVERIFY(writeText(sessionsPath, "[]\n", QIODevice::WriteOnly));
        QVERIFY(writeText(settingsPath, "{}\n", QIODevice::WriteOnly));

        jiwei::AppContext context;
        context.dataPath = dir.path();
        context.goalsPath = goalsPath;
        context.sessionsPath = sessionsPath;
        context.goals = new jiwei::GoalRepository(&context);
        context.watcher = new jiwei::Watcher;
        context.watcher->setPaths(jiwei::DataPaths{goalsPath, sessionsPath, settingsPath});
        context.watcher->start();

        // 打开那一次的数据由调用方（GoalsPage 的快照）带进来；对话框自己不为时长读盘。
        jiwei::GoalDetails details;
        details.id = QStringLiteral("g1");
        details.title = QStringLiteral("测试目标");
        details.elapsedSeconds = 120;
        details.elapsedWithChildren = 120;
        jiwei::GoalDetailDialog dialog(context, details);
        QCOMPARE(dialog.durationLoads(), qint64(0));
        // 改前：1s 定时器在这里会读两次（2200ms）。
        QTest::qWait(2200);
        QCOMPARE(dialog.durationLoads(), qint64(0));

        // 外部写一次 goals.json：只读一次，标签跟着变（120s -> 180s = 3m）。
        QVERIFY(writeGoals(goalsPath, 180));
        QTRY_COMPARE_WITH_TIMEOUT(dialog.durationLoads(), qint64(1), 5000);
        QCOMPARE(dialog.durationLabelText(), QString::fromUtf8("累计时长 3m"));

        // 再多给几拍：同一次变化不该重复读（Watcher 的指纹比对只发一次）。
        QTest::qWait(600);
        QCOMPARE(dialog.durationLoads(), qint64(1));

        // 只写 sessions.json：不是时长变化，不读也不动标签。
        QVERIFY(writeText(sessionsPath, "[]\n\n", QIODevice::WriteOnly | QIODevice::Truncate));
        QTest::qWait(800);
        QCOMPARE(dialog.durationLoads(), qint64(1));
        QCOMPARE(dialog.durationLabelText(), QString::fromUtf8("累计时长 3m"));
    }

    /// 没有改动时点保存：不调写端口（不写盘），直接关闭（与旧版空保存一致）。
    void unchangedSaveClosesWithoutCallingTheWriter()
    {
        jiwei::AppContext context;
        jiwei::GoalDetails details;
        details.id = QStringLiteral("g1");
        details.title = QStringLiteral("原标题");
        details.goalType = 1;
        jiwei::GoalDetailDialog dialog(context, details);

        int calls = 0;
        dialog.setSaveHandler([&calls](const jiwei::GoalDetailSaveRequest &) {
            ++calls;
            return true;
        });
        dialog.show();

        QPushButton *save = nullptr;
        for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
            if (button->text() == QStringLiteral("保存")) {
                save = button;
                break;
            }
        }
        QVERIFY(save != nullptr);
        save->click();

        QCOMPARE(calls, 0);
        QVERIFY(!dialog.isVisible());
    }

    /// 保存失败：端口返回 false，窗口不关、草稿都在；下一次成功才关闭。
    /// 请求里只带详情窗改过的字段（标题 + 类型），未改的三段文本不置位。
    void failedSaveKeepsTheDraftAndTheDialogOpen()
    {
        jiwei::AppContext context;
        jiwei::GoalDetails details;
        details.id = QStringLiteral("g1");
        details.title = QStringLiteral("原标题");
        details.description = QStringLiteral("原描述");
        details.processAnalysis = QStringLiteral("原过程");
        details.resultFeedback = QStringLiteral("原结果");
        details.goalType = 1;
        jiwei::GoalDetailDialog dialog(context, details);

        quint32 seenMask = 0;
        QString seenTitle;
        bool succeed = false;
        int calls = 0;
        dialog.setSaveHandler([&](const jiwei::GoalDetailSaveRequest &request) {
            ++calls;
            seenMask = request.changedMask;
            seenTitle = request.values.title;
            return succeed;
        });
        dialog.show();

        dialog.debugSave(QStringLiteral("-改"), 2);
        QCOMPARE(calls, 1);
        QCOMPARE(seenTitle, QStringLiteral("原标题-改"));
        QCOMPARE(seenMask, jiwei::goalFieldBit(jiwei::GoalField::Title)
                              | jiwei::goalFieldBit(jiwei::GoalField::GoalType));
        QVERIFY(dialog.isVisible());
        QCOMPARE(dialog.goalTitle(), QStringLiteral("原标题-改"));
        QCOMPARE(dialog.goalType(), 2);
        QCOMPARE(dialog.description(), QStringLiteral("原描述"));

        // 重试：同一份草稿再交一次，成功才 accept()。
        succeed = true;
        dialog.debugSave(QString(), 2);
        QCOMPARE(calls, 2);
        QVERIFY(!dialog.isVisible());
    }
};

QTEST_MAIN(GoalDetailDurationTest)
#include "GoalDetailDurationTest.moc"
