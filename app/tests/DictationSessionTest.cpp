// 听写会话（票 03）的测试：假采集 + 假后端，不开麦克风、不装模型。
//
// 钉住：抢/放麦克风、停止即释放、空结果、取消丢弃、采集中断、前半段保留、保存补跑。
#include "dictation/Session.h"

#include "dictation/FakeCapture.h"
#include "dictation/FakeRecognizer.h"
#include "dictation/MicrophoneRegistry.h"
#include "dictation/ModelStore.h"

#include <QSignalSpy>
#include <QTest>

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
    FakeCapture capture;
    std::shared_ptr<FakeRecognizerState> rec = std::make_shared<FakeRecognizerState>();
    std::unique_ptr<DictationEngine> engine;
    std::unique_ptr<DictationSession> session;

    explicit Harness(const ModelSpec &spec = senseVoiceSmall())
    {
        engine = std::make_unique<DictationEngine>(
            [state = rec](const ModelSpec &) -> std::unique_ptr<Recognizer> {
                return std::make_unique<FakeRecognizer>(state);
            });
        engine->setModel(modelPaths(QStringLiteral("D:/fake"), spec), spec, ModelState::Ready);
        engine->setIdleTimeout(0); // 测试里不自动卸
        session = std::make_unique<DictationSession>(engine.get(), &capture);
    }
};

} // namespace

class DictationSessionTest : public QObject
{
    Q_OBJECT

private slots:
    /// 开始抢麦克风；停止**当场**释放（识别还在跑）；结果落回来。
    void startClaimsAndStopReleasesTheMic()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("第一段。")};
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        QVERIFY(harness.session->start());
        QCOMPARE(microphone::Registry::instance().owner(), harness.session.get());
        QCOMPARE(microphone::Registry::instance().kind(), microphone::OwnerKind::Dictation);

        harness.capture.feed(tone(500, 1000));
        harness.session->stop();
        QVERIFY(microphone::Registry::instance().isFree());

        QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 3000);
        QCOMPARE(finished.at(0).at(0).toString(), QStringLiteral("第一段。"));
        QCOMPARE(finished.at(0).at(1).toString(), QString());
        QCOMPARE(harness.session->state(), DictationSession::State::Idle);
    }

    /// 第一次按下就开始装载（与说话并行），不等第一段提交（ADR-0093）。
    void startPrefetchesTheModel()
    {
        Harness harness;
        QVERIFY(harness.session->start());
        QTRY_VERIFY_WITH_TIMEOUT(harness.rec->loadCalls.load() == 1, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(harness.engine->isLoaded(), 2000);
        harness.session->cancel();
    }

    /// 一句话都没说：不落字，给 empty。
    void stopWithoutSpeechIsEmpty()
    {
        Harness harness;
        QSignalSpy empty(harness.session.get(), &DictationSession::empty);
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        QVERIFY(harness.session->start());
        harness.session->stop();
        QTRY_VERIFY_WITH_TIMEOUT(empty.count() == 1, 2000);
        QCOMPARE(finished.count(), 0);
        QVERIFY(microphone::Registry::instance().isFree());
    }

    /// 取消：采集停掉、麦克风释放、已识别的字一起丢。
    void cancelDiscardsEverything()
    {
        Harness harness;
        QSignalSpy cancelled(harness.session.get(), &DictationSession::cancelled);
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        QVERIFY(harness.session->start());
        harness.capture.feed(tone(500, 1000));
        harness.session->cancel();

        QCOMPARE(harness.session->state(), DictationSession::State::Idle);
        QVERIFY(microphone::Registry::instance().isFree());
        QCOMPARE(cancelled.count(), 1);
        QTest::qWait(50);
        QCOMPARE(finished.count(), 0);
    }

    /// 没有麦克风：开始就失败，不留下"正在听写"的状态。
    void captureFailureEndsCleanly()
    {
        Harness harness;
        harness.capture.startResult = false;
        QSignalSpy failed(harness.session.get(), &DictationSession::failed);

        QVERIFY(!harness.session->start());
        QCOMPARE(failed.count(), 1);
        QCOMPARE(harness.session->state(), DictationSession::State::Idle);
        QVERIFY(microphone::Registry::instance().isFree());
        QVERIFY(harness.session->lastFailure().contains(QStringLiteral("麦克风")));
    }

    /// 模型的单段上限跟着 spec 走：同一段 25 秒语音，30 秒口径切 1 段，Qwen3 的 20 秒切 2 段。
    void modelSegmentCapShortensTheHardCut()
    {
        ModelSpec qwen = senseVoiceSmall();
        qwen.maxSegmentMs = 20000;

        Harness harness(qwen);
        harness.rec->results = {QStringLiteral("前半段。"), QStringLiteral("后半段。")};
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        QVERIFY(harness.session->start());
        harness.capture.feed(tone(25000, 1000)); // 连续说话、没有停顿
        harness.session->stop();

        QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 3000);
        QCOMPARE(harness.rec->transcribeCalls.load(), 2);
        QCOMPARE(finished.at(0).at(0).toString(), QStringLiteral("前半段。后半段。"));
    }

    /// 第二段推理失败：前半段照样落，带一句"前面的话已经保留"。
    void keepsThePrefixWhenASegmentFails()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("第一段。"), QStringLiteral("第二段。")};
        harness.rec->failOnCall = 2;
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);
        QSignalSpy failed(harness.session.get(), &DictationSession::failed);

        QVERIFY(harness.session->start());
        harness.capture.feed(tone(15000, 1000));
        harness.capture.feed(tone(300, 0)); // 15.2 秒处切第一段
        harness.capture.feed(tone(1000, 1000));
        harness.session->stop();

        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() == 1, 3000);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(finished.at(0).at(0).toString(), QStringLiteral("第一段。"));
        QVERIFY(finished.at(0).at(1).toString().contains(QStringLiteral("前面的话已经保留")));
    }

    /// 点保存但还在录：先停、等文字落完，再跑保存。
    void finishThenRunWaitsForTheText()
    {
        Harness harness;
        harness.rec->results = {QStringLiteral("存下来的字。")};
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        bool ran = false;
        QVERIFY(harness.session->start());
        harness.capture.feed(tone(500, 1000));
        harness.session->finishThenRun([&ran]() { ran = true; });

        QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 3000);
        QVERIFY(ran);
    }

    /// 引擎满 + Session 留满一段：暂停采集；引擎腾出一格后恢复（C3）。
    void pausesCaptureWhenTheEngineBacklogIsFull()
    {
        Harness harness;
        harness.rec->delayMs = 150;
        harness.rec->results = {QStringLiteral("一。"), QStringLiteral("二。"),
                                QStringLiteral("三。"), QStringLiteral("四。"),
                                QStringLiteral("五。"), QStringLiteral("六。")};
        QSignalSpy finished(harness.session.get(), &DictationSession::finished);

        QVERIFY(harness.session->start());
        // 一段 = 15 秒说话 + 300ms 静音（软切）。多喂一块，保证第 5 段真的把
        // Session 的那一格顶满（静音尾巴会丢，不能按块数精确数段）。
        for (int i = 0; i < 6; ++i) {
            harness.capture.feed(tone(15000, 1000));
            harness.capture.feed(tone(300, 0));
        }

        QVERIFY2(harness.capture.paused(), "第 5 段应当把 Session 顶到上限并暂停采集");
        QCOMPARE(harness.capture.pauses, 1);

        // 引擎每段 150ms：第一段回来后 Session 的那段进引擎，第二段回来才腾出一格。
        QTRY_VERIFY_WITH_TIMEOUT(!harness.capture.paused(), 5000);
        QVERIFY(harness.capture.resumes >= 1);

        harness.session->stop();
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() == 1, 5000);
        QVERIFY(finished.at(0).at(0).toString().contains(QStringLiteral("五")));
        QVERIFY(microphone::Registry::instance().isFree());
    }

    /// 另一个窗口占着麦克风：开始被拒，且不抢别人的。
    void anotherMicOwnerBlocksStart()
    {
        Harness harness;
        int other = 0;
        QVERIFY(microphone::Registry::instance().claim(&other, microphone::OwnerKind::Recording));

        QSignalSpy failed(harness.session.get(), &DictationSession::failed);
        QVERIFY(!harness.session->start());
        QCOMPARE(failed.count(), 1);
        QCOMPARE(microphone::Registry::instance().owner(), &other);
        QCOMPARE(harness.session->state(), DictationSession::State::Idle);

        microphone::Registry::instance().release(&other);
    }
};

QTEST_MAIN(DictationSessionTest)
#include "DictationSessionTest.moc"
