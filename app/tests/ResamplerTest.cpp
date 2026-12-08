// 采集格式 → 16k/单声道/int16（票 04）的纯口径测试。
#include "dictation/Resampler.h"

#include <QTest>
#include <QVector>

#include <cstring>

using namespace jiwei::dictation;

namespace
{

QByteArray pcm16(std::initializer_list<qint16> samples)
{
    QByteArray out;
    out.resize(static_cast<int>(samples.size()) * 2);
    int index = 0;
    for (qint16 sample : samples) {
        std::memcpy(out.data() + index * 2, &sample, sizeof(qint16));
        ++index;
    }
    return out;
}

QVector<qint16> samplesOf(const QByteArray &pcm)
{
    QVector<qint16> result;
    const int count = pcm.size() / 2;
    result.reserve(count);
    for (int i = 0; i < count; ++i) {
        qint16 sample = 0;
        std::memcpy(&sample, pcm.constData() + i * 2, sizeof(qint16));
        result.append(sample);
    }
    return result;
}

} // namespace

class ResamplerTest : public QObject
{
    Q_OBJECT

private slots:
    /// 已经是目标格式：原样返回，不做无意义的取整。
    void sixteenKMonoPassesThrough()
    {
        const QByteArray input = pcm16({1, -2, 3});
        QCOMPARE(resampleTo16k(input, 16000, 1), input);
    }

    /// 多声道先平均成单声道。
    void stereoIsAveraged()
    {
        const QByteArray input = pcm16({1000, 2000, 3000, 4000});
        const QByteArray output = resampleTo16k(input, 16000, 2);
        QCOMPARE(samplesOf(output), QVector<qint16>({1500, 3500}));
    }

    /// 48k → 16k：6 帧变 2 帧，线性插值取第 0、3 帧。
    void fortyEightKDownsamplesToSixteenK()
    {
        const QByteArray input = pcm16({0, 3000, 6000, 9000, 12000, 15000});
        const QByteArray output = resampleTo16k(input, 48000, 1);
        QCOMPARE(output.size(), 4);
        QCOMPARE(samplesOf(output), QVector<qint16>({0, 9000}));
    }

    /// 44.1k：长度按比例收（441 帧 → 160 帧）。
    void fortyFourOneKLengthFollowsTheRatio()
    {
        QByteArray input;
        input.resize(441 * 2);
        input.fill('\0');
        const QByteArray output = resampleTo16k(input, 44100, 1);
        QCOMPARE(output.size(), 160 * 2);
    }

    /// 空输入与不足一帧的输入都安全返回空/一帧，不越界。
    void emptyAndShortInputsAreSafe()
    {
        QCOMPARE(resampleTo16k(QByteArray(), 48000, 1), QByteArray());
        QCOMPARE(resampleTo16k(QByteArray(3, '\0'), 48000, 1).isEmpty(), false);
        QCOMPARE(resampleTo16k(pcm16({1}), 0, 1), QByteArray());
        QCOMPARE(resampleTo16k(pcm16({1}), 16000, 0), QByteArray());
    }
};

QTEST_MAIN(ResamplerTest)
#include "ResamplerTest.moc"
