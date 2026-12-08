// 引擎接缝（票 06）的测试：假后端 + 真 worker 线程。
//
// 不装模型也能钉住：懒加载、按序回、装载/推理失败、队列上限、空闲卸载、调用方不被阻塞。
#include "dictation/Engine.h"
#include "dictation/FakeRecognizer.h"
#include "dictation/ModelStore.h"

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

using namespace jiwei;
using namespace jiwei::dictation;

namespace
{

struct Harness
{
    std::shared_ptr<FakeRecognizerState> state = std::make_shared<FakeRecognizerState>();
    std::unique_ptr<DictationEngine> engine;

    explicit Harness(ModelState modelState = ModelState::Ready)
    {
        engine = std::make_unique<DictationEngine>(
            [state = state](const ModelSpec &) -> std::unique_ptr<Recognizer> {
                return std::make_unique<FakeRecognizer>(state);
            });
        engine->setModel(modelPaths(QStringLiteral("D:/fake"), senseVoiceSmall()), senseVoiceSmall(),
                         modelState);
    }
};

} // namespace

class DictationEngineTest : public QObject
{
    Q_OBJECT

private slots:
    /// 第一次用时才建后端（ADR-0082 的取向）：构造引擎不装载。
    void loadsOnlyWhenAsked()
    {
        Harness harness;
        QCOMPARE(harness.state->loadCalls.load(), 0);

        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QCOMPARE(harness.state->loadCalls.load(), 1);
        QVERIFY(harness.engine->isLoaded());
    }

    /// 结果按提交序号回，不按完成先后猜。
    void transcribesInSubmissionOrder()
    {
        Harness harness;
        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QSignalSpy done(harness.engine.get(), &DictationEngine::transcribed);
        harness.engine->transcribe(7, QByteArray("seven"));
        harness.engine->transcribe(8, QByteArray("eight"));
        QTRY_VERIFY_WITH_TIMEOUT(done.count() == 2, 2000);

        QCOMPARE(done.at(0).at(0).toULongLong(), quint64(7));
        QCOMPARE(done.at(0).at(1).toString(), QStringLiteral("seven"));
        QCOMPARE(done.at(1).at(0).toULongLong(), quint64(8));
        QCOMPARE(done.at(1).at(1).toString(), QStringLiteral("eight"));
        QCOMPARE(harness.engine->queuedSegments(), 0);
    }

    void reportsLoadFailure()
    {
        Harness harness;
        harness.state->loadResult = false;

        QSignalSpy failed(harness.engine.get(), &DictationEngine::loadFailed);
        harness.engine->ensureLoaded();
        QVERIFY(failed.wait(2000));

        QCOMPARE(engineFailureName(failed.at(0).at(0).value<EngineFailure>()),
                 QStringLiteral("load_failed"));
        QVERIFY(!harness.engine->isLoaded());
    }

    void reportsTranscribeFailureWithSequence()
    {
        Harness harness;
        harness.state->transcribeResult = false;
        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QSignalSpy failed(harness.engine.get(), &DictationEngine::transcribeFailed);
        harness.engine->transcribe(3, QByteArray("x"));
        QVERIFY(failed.wait(2000));

        QCOMPARE(failed.at(0).at(0).toULongLong(), quint64(3));
        QCOMPARE(engineFailureName(failed.at(0).at(1).value<EngineFailure>()),
                 QStringLiteral("inference_failed"));
        QCOMPARE(harness.engine->queuedSegments(), 0);
    }

    /// 模型不在：连后端都不建，直接报 model_missing。
    void missingModelNeverCreatesTheBackend()
    {
        Harness harness(ModelState::Missing);
        QSignalSpy failed(harness.engine.get(), &DictationEngine::loadFailed);
        harness.engine->ensureLoaded();
        // 预检在 UI 线程上同步完成：不用等队列。
        QCOMPARE(failed.count(), 1);

        QCOMPARE(engineFailureName(failed.at(0).at(0).value<EngineFailure>()),
                 QStringLiteral("model_missing"));
        QCOMPARE(harness.state->loadCalls.load(), 0);
    }

    /// 空闲计时到点就卸载；注入 50ms，别等五分钟。
    void unloadsWhenIdle()
    {
        Harness harness;
        harness.engine->setIdleTimeout(50);

        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QSignalSpy unloaded(harness.engine.get(), &DictationEngine::unloaded);
        QTRY_VERIFY_WITH_TIMEOUT(unloaded.count() == 1, 3000);
        QCOMPARE(harness.state->unloadCalls.load(), 1);
        QVERIFY(!harness.engine->isLoaded());
    }

    /// 推理在 worker 上：`transcribe()` 本身不该把 UI 线程拖住。
    void transcribeDoesNotBlockTheCaller()
    {
        Harness harness;
        harness.state->delayMs = 100;

        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QSignalSpy done(harness.engine.get(), &DictationEngine::transcribed);
        QElapsedTimer timer;
        timer.start();
        harness.engine->transcribe(1, QByteArray("slow"));
        QVERIFY2(timer.elapsed() < 30, qPrintable(QString::number(timer.elapsed())));
        QVERIFY(done.wait(2000));
    }

    /// 队列上限 4：第 5、6 段当场明确失败，不静默丢。
    void queueIsBounded()
    {
        Harness harness;
        harness.state->delayMs = 200;

        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        QSignalSpy done(harness.engine.get(), &DictationEngine::transcribed);
        QSignalSpy failed(harness.engine.get(), &DictationEngine::transcribeFailed);
        for (quint64 seq = 0; seq < 6; ++seq) {
            harness.engine->transcribe(seq, QByteArray("x"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(done.count() + failed.count() == 6, 5000);

        QCOMPARE(done.count(), 4);
        QCOMPARE(failed.count(), 2);
        QVERIFY(failed.at(0).at(2).toString().contains(QStringLiteral("队列已满")));
    }

    /// 还有别的听写窗口时只减计数；最后一个 release 立刻卸，不等空闲表（ADR-0093）。
    void lastLeaseReleaseUnloadsImmediately()
    {
        Harness harness;
        harness.engine->setIdleTimeout(0); // 不让空闲表参与，只看租约
        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));

        harness.engine->retain();
        harness.engine->retain();
        QCOMPARE(harness.engine->retained(), 2);

        QSignalSpy unloaded(harness.engine.get(), &DictationEngine::unloaded);
        harness.engine->release();
        QCOMPARE(harness.engine->retained(), 1);
        QTest::qWait(50);
        QCOMPARE(unloaded.count(), 0);
        QVERIFY(harness.engine->isLoaded());

        harness.engine->release();
        QVERIFY(unloaded.wait(2000));
        QVERIFY(!harness.engine->isLoaded());
        QCOMPARE(harness.engine->retained(), 0);

        // 多 release 一次是空操作：计数不变、不再发 unloaded。
        harness.engine->release();
        QCOMPARE(harness.engine->retained(), 0);
        QTest::qWait(50);
        QCOMPARE(unloaded.count(), 1);
    }

    /// 换模型（C1）：id 变了 → worker 卸旧、下一轮装新 spec；同 id 再 setModel 不打断。
    void switchingModelUnloadsTheOldRecognizer()
    {
        Harness harness;
        harness.engine->setIdleTimeout(0);
        QSignalSpy loaded(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loaded.wait(2000));
        QCOMPARE(harness.state->loadCalls.load(), 1);

        ModelSpec other = senseVoiceSmall();
        other.id = QStringLiteral("other-asr-model");
        other.displayName = QStringLiteral("Other");
        other.family = ModelFamily::Paraformer;
        const ModelPaths otherPaths = modelPaths(QStringLiteral("D:/fake-other"), other);

        QSignalSpy unloaded(harness.engine.get(), &DictationEngine::unloaded);
        harness.engine->setModel(otherPaths, other, ModelState::Ready);
        QVERIFY(unloaded.wait(2000));
        QVERIFY(!harness.engine->isLoaded());

        QSignalSpy loadedAgain(harness.engine.get(), &DictationEngine::loaded);
        harness.engine->ensureLoaded();
        QVERIFY(loadedAgain.wait(2000));
        QCOMPARE(harness.state->loadCalls.load(), 2);
        QCOMPARE(harness.state->lastFamily.load(), int(ModelFamily::Paraformer));

        // 同一个 id 再 setModel：不卸、不重装。
        QSignalSpy unloadedAgain(harness.engine.get(), &DictationEngine::unloaded);
        harness.engine->setModel(otherPaths, other, ModelState::Ready);
        QTest::qWait(50);
        QCOMPARE(unloadedAgain.count(), 0);
        QVERIFY(harness.engine->isLoaded());
        QCOMPARE(harness.state->loadCalls.load(), 2);
    }

    /// 状态名是稳定字符串（探针/脚本读它）。
    void failureNamesAreStable()
    {
        QCOMPARE(engineFailureName(EngineFailure::ModelMissing), QStringLiteral("model_missing"));
        QCOMPARE(engineFailureName(EngineFailure::ModelCorrupt), QStringLiteral("model_corrupt"));
        QCOMPARE(engineFailureName(EngineFailure::LoadFailed), QStringLiteral("load_failed"));
        QCOMPARE(engineFailureName(EngineFailure::InferenceFailed),
                 QStringLiteral("inference_failed"));
        QCOMPARE(engineFailureName(EngineFailure::OutOfMemory), QStringLiteral("out_of_memory"));
    }
};

QTEST_MAIN(DictationEngineTest)
#include "DictationEngineTest.moc"
