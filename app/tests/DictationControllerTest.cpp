// 听写编排（C4）的测试：真 QTextEdit + 假引擎，不碰麦克风、不装模型。
//
// 钉的是两个窗口共用的那一段：锚点/插入/一次撤销、空结果/失败那句话、按钮状态、
// 模型没就绪就不开始、点保存先等文字落进去。
#include "windows/DictationController.h"

#include "dictation/Engine.h"
#include "dictation/FakeRecognizer.h"
#include "dictation/MicrophoneRegistry.h"
#include "dictation/ModelStore.h"

#include <QSignalSpy>
#include <QTest>
#include <QTextEdit>

using namespace jiwei;
using namespace jiwei::dictation;

namespace
{

QByteArray tone(int milliseconds, qint16 value)
{
    QByteArray pcm(milliseconds * 32, '\0');
    qint16 *samples = reinterpret_cast<qint16 *>(pcm.data());
    const int count = milliseconds * 16;
    for (int i = 0; i < count; ++i) {
        samples[i] = value;
    }
    return pcm;
}

struct Harness
{
    std::shared_ptr<FakeRecognizerState> rec = std::make_shared<FakeRecognizerState>();
    std::unique_ptr<DictationEngine> engine;
    std::unique_ptr<DictationController> controller;
    QTextEdit edit;
    QStringList hints;

    explicit Harness(ModelState model = ModelState::Ready)
    {
        engine = std::make_unique<DictationEngine>(
            [state = rec](const ModelSpec &) -> std::unique_ptr<Recognizer> {
                return std::make_unique<FakeRecognizer>(state);
            });
        engine->setModel(modelPaths(QStringLiteral("D:/fake"), senseVoiceSmall()), senseVoiceSmall(),
                         ModelState::Ready);
        engine->setIdleTimeout(0);
        controller = std::make_unique<DictationController>(
            engine.get(), [model]() { return model; });
        edit.setPlainText(QStringLiteral("前后"));
    }

    bool startProbe()
    {
        return controller->startWithoutCaptureForProbe(
            &edit, [this](const QString &text) { hints.append(text); });
    }

    void setCursor(int position)
    {
        QTextCursor cursor = edit.textCursor();
        cursor.setPosition(position);
        edit.setTextCursor(cursor);
    }
};

} // namespace

class DictationControllerTest : public QObject
{
    Q_OBJECT

private slots:
    /// 插在按下停止时的光标处；整次插入是一个撤销步。
    void insertsAtTheAnchorInOneUndoStep()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("第一段。")};
        QSignalSpy finished(harness.controller.get(), &DictationController::finished);

        harness.setCursor(1);
        QVERIFY(harness.startProbe());
        harness.controller->feedForProbe(tone(500, 1000));
        QCOMPARE(harness.controller->state(), DictationSession::State::Recording);
        harness.controller->stop();

        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
        QCOMPARE(harness.edit.toPlainText(), QStringLiteral("前第一段。后"));
        QCOMPARE(finished.at(0).at(0).toString(), QStringLiteral("第一段。"));
        QVERIFY(finished.at(0).at(1).toString().isEmpty());

        harness.edit.undo();
        QCOMPARE(harness.edit.toPlainText(), QStringLiteral("前后"));
    }

    /// 没听清：不落字，就地一句提示。
    void emptyKeepsTheTextAndHints()
    {
        Harness harness;
        QSignalSpy empty(harness.controller.get(), &DictationController::empty);

        harness.setCursor(2);
        QVERIFY(harness.startProbe());
        harness.controller->feedForProbe(tone(500, 0));
        harness.controller->stop();

        QTRY_COMPARE_WITH_TIMEOUT(empty.count(), 1, 3000);
        QCOMPARE(harness.edit.toPlainText(), QStringLiteral("前后"));
        QVERIFY(!harness.hints.isEmpty());
        QVERIFY(harness.hints.last().contains(QStringLiteral("没听清")));
    }

    /// 某段推理失败：不落字，提示里保留“没识别上”那句。
    void failureKeepsTheTextAndHints()
    {
        Harness harness;
        harness.rec->transcribeResult = false;
        QSignalSpy failed(harness.controller.get(), &DictationController::failed);

        harness.setCursor(2);
        QVERIFY(harness.startProbe());
        harness.controller->feedForProbe(tone(500, 1000));
        harness.controller->stop();

        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 3000);
        QCOMPARE(harness.edit.toPlainText(), QStringLiteral("前后"));
        QVERIFY(!harness.hints.isEmpty());
        QVERIFY(harness.hints.last().contains(QStringLiteral("这一段没识别上")));
    }

    /// 模型没就绪：不开始、麦克风都不碰，给那句“还没下载好”。
    void modelNotReadyRefusesAndHints()
    {
        Harness harness(ModelState::Missing);
        QString hint;
        QVERIFY(!harness.controller->start(&harness.edit, [&hint](const QString &text) {
            hint = text;
        }));
        QVERIFY(hint.contains(QStringLiteral("还没下载")));
        QVERIFY(!harness.controller->isBusy());
        QCOMPARE(harness.controller->stateFor(&harness.edit),
                 DictationButton::State::Unavailable);
    }

    /// 按钮状态：录制、识别中、另一个麦克风持有者；结束后回空闲。
    void stateForReflectsRecordingTranscribingAndOtherOwner()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("字。")};
        harness.rec->delayMs = 150;
        QSignalSpy finished(harness.controller.get(), &DictationController::finished);

        harness.setCursor(2);
        QVERIFY(harness.startProbe());
        harness.controller->feedForProbe(tone(500, 1000));
        QCOMPARE(harness.controller->stateFor(&harness.edit),
                 DictationButton::State::Recording);

        QTextEdit other;
        QString reason;
        QCOMPARE(harness.controller->stateFor(&other, &reason),
                 DictationButton::State::Unavailable);
        QVERIFY(reason.contains(QStringLiteral("正在听写")));

        harness.controller->stop();
        QCOMPARE(harness.controller->stateFor(&harness.edit),
                 DictationButton::State::Transcribing);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
        QCOMPARE(harness.controller->stateFor(&harness.edit), DictationButton::State::Idle);

        int owner = 0;
        QVERIFY(microphone::Registry::instance().claim(&owner, microphone::OwnerKind::Recording));
        QCOMPARE(harness.controller->stateFor(&harness.edit),
                 DictationButton::State::Unavailable);
        microphone::Registry::instance().release(&owner);
        QCOMPARE(harness.controller->stateFor(&harness.edit), DictationButton::State::Idle);
    }

    /// 点保存但还在录：先停、等文字落进去，再跑保存。
    void finishThenRunWaitsForTheInsertion()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("存下来的字。")};
        QSignalSpy finished(harness.controller.get(), &DictationController::finished);

        harness.setCursor(2);
        QVERIFY(harness.startProbe());
        harness.controller->feedForProbe(tone(500, 1000));
        bool ran = false;
        harness.controller->finishThenRun([&ran]() { ran = true; });

        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
        QVERIFY(ran);
        QCOMPARE(harness.edit.toPlainText(), QStringLiteral("前后存下来的字。"));
    }
};

QTEST_MAIN(DictationControllerTest)
#include "DictationControllerTest.moc"
