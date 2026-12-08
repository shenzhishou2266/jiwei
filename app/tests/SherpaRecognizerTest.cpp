// 真后端（票 06）的真机测试：模型与测试 wav 都在时，装一次、转一段、断言有字。
//
// 模型在 exe 同级的 `models/sense-voice-int8-2024-07-17/`（02 的落点）；测试 wav 在
// `build/deps/fixtures/zh.wav`。任一不在就 SKIP——不把几百 MB 的模型变成 CI 的硬依赖。
#include "dictation/ModelStore.h"
#include "dictation/SherpaRecognizer.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTest>

using namespace jiwei::dictation;

namespace
{

QByteArray readWavPcm(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    const QByteArray all = file.readAll();
    const int data = all.indexOf("data");
    if (data < 0 || data + 8 > all.size()) {
        return QByteArray();
    }
    const int size = static_cast<int>(qFromLittleEndian<quint32>(
        reinterpret_cast<const uchar *>(all.constData() + data + 4)));
    return all.mid(data + 8, size);
}

} // namespace

class SherpaRecognizerTest : public QObject
{
    Q_OBJECT

private slots:
    void transcribesTheModelTestWav()
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString modelDir = appDir + QStringLiteral("/models/sense-voice-int8-2024-07-17");
        const QString model = modelDir + QStringLiteral("/model.int8.onnx");
        const QString tokens = modelDir + QStringLiteral("/tokens.txt");
        const QString wav = QDir::cleanPath(appDir + QStringLiteral("/../../../deps/fixtures/zh.wav"));

        if (!QFileInfo::exists(model) || !QFileInfo::exists(tokens)) {
            QSKIP("模型不在（models/sense-voice-int8-2024-07-17 没下）");
        }
        if (!QFileInfo::exists(wav)) {
            QSKIP("测试 wav 不在（build/deps/fixtures/zh.wav）");
        }

        const QByteArray pcm = readWavPcm(wav);
        QVERIFY(!pcm.isEmpty());

        SherpaRecognizer recognizer;
        QString error;
        QElapsedTimer timer;
        timer.start();
        QVERIFY2(recognizer.load(senseVoiceSmall(),
                                 modelPaths(QFileInfo(modelDir).absolutePath(), senseVoiceSmall()),
                                 &error),
                 qPrintable(error));
        const qint64 loadMs = timer.restart();

        QString text;
        QVERIFY2(recognizer.transcribe(pcm, &text, &error), qPrintable(error));
        const qint64 transcribeMs = timer.elapsed();
        qInfo() << "loadMs=" << loadMs << "transcribeMs=" << transcribeMs << "text=" << text;

        QVERIFY(!text.isEmpty());
        QVERIFY(text.contains(QStringLiteral("点"))); // 自带样例："开放时间早上9点至下午5点。"
        recognizer.unload();
    }

    void transcribesWithQwen3TheSameWav()
    {
        const QString appDir = QCoreApplication::applicationDirPath();
        const QString modelDir = appDir + QStringLiteral("/models/qwen3-asr-0.6b-int8-2026-03-25");
        const QString wav = QDir::cleanPath(appDir + QStringLiteral("/../../../deps/fixtures/zh.wav"));

        if (!QFileInfo::exists(modelDir + QStringLiteral("/encoder.int8.onnx"))) {
            QSKIP("模型不在（models/qwen3-asr-0.6b-int8-2026-03-25 没放）");
        }
        if (!QFileInfo::exists(wav)) {
            QSKIP("测试 wav 不在（build/deps/fixtures/zh.wav）");
        }

        const QByteArray pcm = readWavPcm(wav);
        QVERIFY(!pcm.isEmpty());

        SherpaRecognizer recognizer;
        QString error;
        QElapsedTimer timer;
        timer.start();
        QVERIFY2(recognizer.load(qwen3Asr(), modelPaths(QFileInfo(modelDir).absolutePath(), qwen3Asr()),
                                 &error),
                 qPrintable(error));
        const qint64 loadMs = timer.restart();

        QString text;
        QVERIFY2(recognizer.transcribe(pcm, &text, &error), qPrintable(error));
        const qint64 transcribeMs = timer.elapsed();
        qInfo() << "qwen3 loadMs=" << loadMs << "transcribeMs=" << transcribeMs << "text=" << text;

        QVERIFY(!text.isEmpty());
        QVERIFY(text.contains(QStringLiteral("点")));
        recognizer.unload();
    }
};

QTEST_MAIN(SherpaRecognizerTest)
#include "SherpaRecognizerTest.moc"
