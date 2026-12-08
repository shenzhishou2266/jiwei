// 切段器（票 03）的测试：15 秒软切、30 秒硬切、静音丢弃、停止交出尾巴。
#include "dictation/Segmenter.h"

#include <QTest>

using namespace jiwei::dictation;

namespace
{

/// 一段 16k/单声道/int16 的常量波形（0 = 静音）。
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

} // namespace

class SegmenterTest : public QObject
{
    Q_OBJECT

private slots:
    void silenceIsNeverSubmitted()
    {
        Segmenter segmenter;
        QVERIFY(segmenter.append(tone(1000, 0)).isEmpty());
        QVERIFY(segmenter.flush().isEmpty());
    }

    /// 说话、然后停止：flush 把这一段交出来。
    void speechIsFlushedAtStop()
    {
        Segmenter segmenter;
        QVERIFY(segmenter.append(tone(1000, 1000)).isEmpty());
        const QList<QByteArray> segments = segmenter.flush();
        QCOMPARE(segments.size(), 1);
        QCOMPARE(segments.at(0).size(), 1000 * 32);
    }

    /// 15 秒后遇到 200ms 停顿就切；切完剩下的尾巴由 flush 交。
    void softCutHappensAtTheFirstPauseAfterFifteenSeconds()
    {
        Segmenter segmenter;
        QList<QByteArray> cut;
        for (int second = 0; second < 15; ++second) {
            cut += segmenter.append(tone(1000, 1000));
        }
        QVERIFY(cut.isEmpty()); // 还没到停顿

        cut += segmenter.append(tone(300, 0));
        QCOMPARE(cut.size(), 1);
        // 切点落在 15.2 秒（停顿满 200ms 的那一帧）。
        QCOMPARE(cut.at(0).size(), 15200 * 32);

        segmenter.append(tone(500, 1000));
        const QList<QByteArray> tail = segmenter.flush();
        QCOMPARE(tail.size(), 1);
        QVERIFY(!tail.at(0).isEmpty());
    }

    /// 连续说话、一直没停顿：30 秒硬切。
    void hardCutHappensAtThirtySeconds()
    {
        Segmenter segmenter;
        QList<QByteArray> cut;
        for (int second = 0; second < 30; ++second) {
            cut += segmenter.append(tone(1000, 1000));
        }
        // 第 30 秒到点就切，不等第 31 秒。
        QCOMPARE(cut.size(), 1);
        QCOMPARE(cut.at(0).size(), 30000 * 32);

        // 第 31 秒进新的一段，停止时交出来。
        QVERIFY(segmenter.append(tone(1000, 1000)).isEmpty());
        const QList<QByteArray> tail = segmenter.flush();
        QCOMPARE(tail.size(), 1);
        QCOMPARE(tail.at(0).size(), 1000 * 32);
    }

    /// 硬上限可以按模型收紧（Qwen3 = 20 秒）；夹在软上限与 30 秒之间。
    void hardLimitCanFollowTheModel()
    {
        Segmenter segmenter;
        segmenter.setHardLimitMs(20000);
        QCOMPARE(segmenter.hardLimitMs(), 20000);

        QList<QByteArray> cut;
        for (int second = 0; second < 20; ++second) {
            cut += segmenter.append(tone(1000, 1000));
        }
        QCOMPARE(cut.size(), 1);
        QCOMPARE(cut.at(0).size(), 20000 * 32);

        segmenter.setHardLimitMs(1000); // 不能比软切还小
        QCOMPARE(segmenter.hardLimitMs(), Segmenter::kSoftLimitMs);
        segmenter.setHardLimitMs(60000); // 不能超过采集背压的 30 秒
        QCOMPARE(segmenter.hardLimitMs(), Segmenter::kHardLimitMs);
    }

    /// 只有静音的那一段不交出去（防模型在静音上编句子）。
    void silenceOnlyTailIsDropped()
    {
        Segmenter segmenter;
        QVERIFY(segmenter.append(tone(1000, 0)).isEmpty());
        QVERIFY(segmenter.flush().isEmpty());
    }

    void resetClearsPending()
    {
        Segmenter segmenter;
        segmenter.append(tone(500, 1000));
        QVERIFY(segmenter.pendingMs() > 0);
        segmenter.reset();
        QCOMPARE(segmenter.pendingMs(), 0);
        QVERIFY(segmenter.flush().isEmpty());
    }

    /// Session 的背压上限直接取这一段字节数（C3）：口径只在 Segmenter 里写一次。
    void byteBudgetMatchesTheHardLimit()
    {
        QCOMPARE(Segmenter::kBytesPerSecond, 32000);
        QCOMPARE(Segmenter::kMaxSegmentBytes, 30000 * 32);
    }
};

QTEST_MAIN(SegmenterTest)
#include "SegmenterTest.moc"
