// 听写采集（票 04）的失败档：注入空设备 → 不建音频栈、不开始、给一句话。
//
// 真麦克风那一段由探针在真机上走；这一层只钉"没有设备时不会假装开始"。
#include "dictation/DictationCapture.h"

#include <QSignalSpy>
#include <QTest>

using namespace jiwei;
using namespace jiwei::dictation;

class DictationCaptureTest : public QObject
{
    Q_OBJECT

private slots:
    void noDeviceFailsWithoutStarting()
    {
        DictationCapture capture;
        capture.setDeviceProvider([]() { return QAudioDevice(); });

        QSignalSpy started(&capture, &DictationCapture::started);
        QSignalSpy failed(&capture, &DictationCapture::failed);

        QVERIFY(!capture.start());
        QCOMPARE(started.count(), 0);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).value<microphone::Failure>(),
                 microphone::Failure::NoInputDevice);
        QVERIFY(!capture.isRunning());
    }

    /// 没在跑时 stop 是空操作，也不该发 stopped。
    void stopWhenIdleDoesNothing()
    {
        DictationCapture capture;
        QSignalSpy stopped(&capture, &DictationCapture::stopped);
        capture.stop();
        QCOMPARE(stopped.count(), 0);
    }
};

QTEST_MAIN(DictationCaptureTest)
#include "DictationCaptureTest.moc"
