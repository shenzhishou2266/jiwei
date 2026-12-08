// 录音后端的“按使用装载”（ADR-0082）：构造时间线窗 / 快速记录窗时**不开**音频后端。
//
// 判据是 `backendLoaded()`：构造之后必须是 false，第一次 `start()` 之后才是 true。
// 这条不能靠“看代码里有没有 new”来钉——后端藏在 `VoiceRecorder` 的成员里，构造与第一次
// `start()` 之间在界面上没有任何差别，只有这个数能说清“它到底开了没有”。
//
// 本测试**不真录**：输入设备注入一个空设备，`start()` 走到“没有麦克风”那一档就返回。
// 真麦克风与真编码器不进单测（规格明写，见 `audio/VoiceRecorder.h`）。
#include "audio/VoiceRecorder.h"

#include <QAudioDevice>
#include <QTemporaryDir>
#include <QtTest>

class VoiceRecorderTest : public QObject
{
    Q_OBJECT

private slots:
    /// 造一个录音器（= 开一个时间线窗 / 快速记录窗）不该碰 QtMultimedia 的录音后端。
    ///
    /// 这一条错了的代价是**静默的内存**：每次开窗都装一遍插件与设备栈（~26MB），
    /// 而界面上看不出任何区别。
    void constructingDoesNotOpenTheAudioStack()
    {
        jiwei::VoiceRecorder recorder;
        QVERIFY2(!recorder.backendLoaded(), "构造时就开了录音后端");
        QVERIFY(!recorder.isRecording());
    }

    /// 没按过录音的 stop() / cancel() 也不该把后端叫醒（它们本来就该是空操作）。
    void stoppingOrCancellingBeforeStartingDoesNotOpenIt()
    {
        jiwei::VoiceRecorder recorder;
        recorder.stop();
        recorder.cancel();
        QVERIFY(!recorder.backendLoaded());
        QVERIFY(!recorder.isRecording());
    }

    /// 第一次 `start()` 才开后端——即使这一次因为“没有麦克风”当场失败，开的动作也已经发生。
    /// 再按一次不重建（也没有可观察的崩溃/重复副作用）。
    void firstStartOpensTheStack()
    {
        jiwei::VoiceRecorder recorder;
        QVERIFY(!recorder.backendLoaded());

        // 注入空设备：走到“没有麦克风”那一档，不碰真麦克风、不写文件。
        recorder.setInputDeviceProvider([]() { return QAudioDevice(); });

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(!recorder.start(dir.path()));
        QVERIFY2(recorder.backendLoaded(), "按了录音却没开后端");
        QVERIFY(!recorder.isRecording());

        QVERIFY(!recorder.start(dir.path()));
        QVERIFY(recorder.backendLoaded());
        QVERIFY(!recorder.isRecording());
    }
};

QTEST_GUILESS_MAIN(VoiceRecorderTest)
#include "VoiceRecorderTest.moc"
