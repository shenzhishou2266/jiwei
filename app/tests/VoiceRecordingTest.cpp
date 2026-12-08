// 录音的纯口径（票 09 / `windows/VoiceRecording.h`）的测试。
//
// 这一票判错的两类后果都是**静默**的，所以两条都要钉住：
//   - 录音落点写成绝对路径 → 核心把录音当**引用型**：条目删了、用户按了取消，文件都还在
//     数据目录里（ADR-0032 的那条不对称：猜成引用最多留个孤儿，猜成自产会删用户的文件；
//     这里反过来——录音是我们自己产的，写成引用就永远清不掉）；
//   - 失败时不给话 / 话各写一份 → 用户以为"按了没反应"，或者探针说的与屏幕上写的不是一回事。
//
// 真麦克风、真编码不在这一层（规格的"不写单测的部分"）：那一层由
// `--debug-voice-recording` + 端到端脚本在真机上走。
#include "windows/VoiceRecording.h"

#include "windows/TimelineRows.h" // attachmentPathIsAbsolute / attachmentSourceOf：自产的判据

#include <QTest>
#include <QVector>

using namespace jiwei;
using namespace jiwei::voice_recording;

class VoiceRecordingTest : public QObject
{
    Q_OBJECT

private slots:
    /// 落点在数据目录的 `recordings/` 下、是**相对路径**、扩展名是 m4a（需求第 6 条）。
    void recordingsLandInTheDataDirAsRelativeM4a()
    {
        const QString relative = recordingRelativePath(QStringLiteral("6f1c"));
        QCOMPARE(relative, QStringLiteral("recordings/6f1c.m4a"));
        QCOMPARE(recordingRelativePath(QStringLiteral("a")).endsWith(QStringLiteral(".m4a")), true);

        // 自产的判据是**路径形状**（核心的 `attachments::source_of`）：相对 = 自产（可清理），
        // 绝对 = 引用（永不清理）。所以这里必须钉住"它不是绝对路径"。
        QVERIFY(!attachmentPathIsAbsolute(relative));
        QCOMPARE(attachmentSourceOf(relative), AttachmentSource::SelfProduced);

        // 绝对位置 = 数据目录 + 那条相对路径（写文件给后端用）
        QCOMPARE(recordingAbsolutePath(QStringLiteral("D:/数据"), QStringLiteral("6f1c")),
                 QStringLiteral("D:/数据/recordings/6f1c.m4a"));
        QCOMPARE(recordingsPath(QStringLiteral("D:/数据")), QStringLiteral("D:/数据/recordings"));
    }

    /// 已录时长与视频角标/播放窗是**同一份**文案口径。
    void elapsedTextIsTheSameMouthAsEveryOtherDuration()
    {
        QCOMPARE(elapsedText(0), formatMediaTime(0));
        QCOMPARE(elapsedText(5000), QStringLiteral("0:05"));
        QCOMPARE(elapsedText(65000), QStringLiteral("1:05"));
        QCOMPARE(elapsedText(3723000), QStringLiteral("1:02:03"));
        QCOMPARE(elapsedText(-1), QStringLiteral("--:--")); // 还量不出来
    }

    /// 录音按钮的形态（用户点名的第三版）：**图标永远是那个麦克风**（点击之后不换图标），
    /// "在不在录"由**图标变红**表达（不是背景），而且**没有已录时长、没有取消按钮**。
    /// 票 09 那条"按钮变停止 + 时长在走 + 取消可用"的验收因此改成了这一条。
    void recordingIsShownByTheIconTurningRed()
    {
        QCOMPARE(recordButtonText(false), QStringLiteral("录音"));
        QCOMPARE(recordButtonText(true), QStringLiteral("停止"));
        QCOMPARE(QString::fromLatin1(recordIconName()), QStringLiteral("waveform"));
        QVERIFY(!recordIconAlerts(false));
        QVERIFY(recordIconAlerts(true));

        // 提示说的必须与按下去真会发生的事一致（按钮上不写字了，提示是它唯一的说明）
        QCOMPARE(recordTooltipFor(false), recordTooltip());
        QVERIFY(recordTooltipFor(true) != recordTooltipFor(false));
        QVERIFY(recordTooltipFor(true).contains(QStringLiteral("停止")));
    }

    /// 每一个入口各有名字（探针按稳定名字断言"是哪一个入口在录"）。
    ///
    /// 票 12 起是**三个**：时间线"添加"面板、行内编辑卡、快速记录窗——一个窗口一个录音会话，
    /// 名字撞在一起的话报告里就分不出"是谁在录"（而"另一处按不下"正是靠它判的）。
    void entryPointsHaveStableNames()
    {
        QCOMPARE(QString::fromLatin1(entryPointName(EntryPoint::None)), QStringLiteral("none"));
        QCOMPARE(QString::fromLatin1(entryPointName(EntryPoint::Input)), QStringLiteral("input"));
        QCOMPARE(QString::fromLatin1(entryPointName(EntryPoint::Edit)), QStringLiteral("edit"));
        QCOMPARE(QString::fromLatin1(entryPointName(EntryPoint::Quick)), QStringLiteral("quick"));
        QStringList names;
        for (EntryPoint point : {EntryPoint::None, EntryPoint::Input, EntryPoint::Edit,
                                 EntryPoint::Quick}) {
            const QString name = QString::fromLatin1(entryPointName(point));
            QVERIFY2(!names.contains(name), qPrintable(name));
            names << name;
        }
    }

    /// 每一档失败说的都不同、都不是空话，而且**把原因说全了**（"没有麦克风"就不能说成
    /// "被别的程序占用"——需求第 6 条那三条是用户能据以行动的三件事）。
    void everyFailureSaysSomethingDifferentAndSpecific()
    {
        const QVector<Failure> kinds{Failure::NoInputDevice, Failure::DeviceInUse,
                                     Failure::PermissionDenied, Failure::NotWritable,
                                     Failure::UnsupportedFormat, Failure::Unknown};
        QStringList texts;
        for (Failure kind : kinds) {
            const QString text = failureText(kind);
            QVERIFY2(!text.isEmpty(), "每一档失败都要有话说");
            QVERIFY2(!texts.contains(text), "两档失败不该说同一句话");
            texts << text;
        }
        QVERIFY(texts.at(0).contains(QStringLiteral("麦克风")));
        QVERIFY(texts.at(1).contains(QStringLiteral("占用")));
        QVERIFY(texts.at(2).contains(QStringLiteral("权限")));
        QVERIFY(texts.at(4).contains(QStringLiteral("m4a")));
        QVERIFY(failureText(Failure::None).isEmpty()); // "没失败"没有话可说

        // 后端给的技术原因要能带出来（否则"录音没能开始"什么都没说清）
        QVERIFY(failureText(Failure::Unknown, QStringLiteral("Could not open audio input"))
                    .contains(QStringLiteral("Could not open audio input")));
    }

    /// 后端报错号 → 用户看到的那一档（号是 `QMediaRecorder::Error` 的值，见头文件）。
    ///
    /// 三条用例是**真机上抓到的原文**（不是编的）：写权限被 icacls 拒掉时后端给的是
    /// `AccessDeniedError` + "Cannot open the output location for writing"——只按号翻成
    /// "系统不允许访问麦克风"就是假话（麦克风好好的）。
    void backendErrorsMapToWhatTheUserSees()
    {
        // ResourceError：设备打不开这一类——被独占是最常见的成因，文案里也照实说成"占用"
        QCOMPARE(failureFromRecorderError(1, QStringLiteral("Resource error")),
                 Failure::DeviceInUse);
        QCOMPARE(failureFromRecorderError(1, QStringLiteral("device is busy")),
                 Failure::DeviceInUse);
        QCOMPARE(failureFromRecorderError(1, QStringLiteral("Access denied to the device")),
                 Failure::PermissionDenied);
        // 号本身就说明白的档不再按文案猜（猜错会把"格式不支持"说成"麦克风被占用"）
        QCOMPARE(failureFromRecorderError(2, QStringLiteral("no such encoder")),
                 Failure::UnsupportedFormat);
        QCOMPARE(failureFromRecorderError(4, QStringLiteral("whatever")), Failure::PermissionDenied);
        QCOMPARE(failureFromRecorderError(5, QStringLiteral("whatever")), Failure::NotWritable);
        QCOMPARE(failureFromRecorderError(0, QString()), Failure::Unknown);
        QCOMPARE(failureFromRecorderError(99, QString()), Failure::Unknown);

        // 真机原文（`recordings/` 写权限被拒）：说的是**输出文件**，就不是麦克风的事
        QCOMPARE(failureFromRecorderError(4, QStringLiteral("Cannot open the output location for "
                                                            "writing")),
                 Failure::NotWritable);
        QCOMPARE(failureFromRecorderError(1, QStringLiteral("Could not open output file")),
                 Failure::NotWritable);
    }
};

QTEST_APPLESS_MAIN(VoiceRecordingTest)

#include "VoiceRecordingTest.moc"
