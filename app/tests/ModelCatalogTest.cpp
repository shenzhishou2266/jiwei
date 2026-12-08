// 模型目录（C1）的测试：默认 ASR、按 id 查、文件角色、大小合计与稳定名字。
//
// 只碰目录数据，不碰磁盘/网络/模型；加第二个模型时这些断言仍应成立（除“只有一条”）。
#include "dictation/ModelCatalog.h"

#include <QSet>
#include <QTest>

using namespace jiwei;
using namespace jiwei::dictation;

class ModelCatalogTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultIsTheSenseVoiceAsr()
    {
        const ModelSpec &spec = defaultAsrModel();
        QCOMPARE(spec.kind, ModelKind::Asr);
        QCOMPARE(spec.family, ModelFamily::SenseVoice);
        QCOMPARE(spec.runtime, ModelRuntime::SherpaOnnx);
        QVERIFY(spec.isDefault);
        QCOMPARE(spec.id, senseVoiceSmall().id);
        QCOMPARE(spec.displayName, QStringLiteral("SenseVoiceSmall"));
    }

    void lookupByIdAndUnknown()
    {
        const ModelSpec &spec = defaultAsrModel();
        const ModelSpec *found = modelById(spec.id);
        QVERIFY(found != nullptr);
        QCOMPARE(found->id, spec.id);
        QVERIFY(modelById(QString()) == nullptr);
        QVERIFY(modelById(QStringLiteral("no-such-model")) == nullptr);
    }

    void fileRolesAreUnambiguous()
    {
        const ModelSpec &spec = senseVoiceSmall();
        const ModelFile *model = spec.fileByRole(ModelFileRole::Primary);
        const ModelFile *tokens = spec.fileByRole(ModelFileRole::Tokens);
        const ModelFile *license = spec.fileByRole(ModelFileRole::License);
        QVERIFY(model != nullptr);
        QVERIFY(tokens != nullptr);
        QVERIFY(license != nullptr);
        QCOMPARE(model->name, QStringLiteral("model.int8.onnx"));
        QCOMPARE(tokens->name, QStringLiteral("tokens.txt"));
        QCOMPARE(license->name, QStringLiteral("LICENSE"));
        QVERIFY(spec.fileByRole(ModelFileRole::Encoder) == nullptr);
    }

    void totalBytesSumsEveryFile()
    {
        QCOMPARE(totalBytes(senseVoiceSmall()), qint64(239233841 + 315894 + 71));
        QCOMPARE(totalBytes(qwen3Asr()),
                 qint64(44148281 + 182491662 + 755914231 + 1671853 + 2776833 + 12487));
    }

    void qwen3HasFourModelRolesAndShorterSegments()
    {
        const ModelSpec &spec = qwen3Asr();
        QCOMPARE(spec.kind, ModelKind::Asr);
        QCOMPARE(spec.family, ModelFamily::Qwen3Asr);
        QCOMPARE(spec.runtime, ModelRuntime::SherpaOnnx);
        QVERIFY(!spec.isDefault);
        QCOMPARE(spec.maxSegmentMs, 20000);

        const ModelFile *conv = spec.fileByRole(ModelFileRole::ConvFrontend);
        const ModelFile *encoder = spec.fileByRole(ModelFileRole::Encoder);
        const ModelFile *decoder = spec.fileByRole(ModelFileRole::Decoder);
        const ModelFile *tokenizer = spec.fileByRole(ModelFileRole::Tokenizer);
        QVERIFY(conv != nullptr);
        QVERIFY(encoder != nullptr);
        QVERIFY(decoder != nullptr);
        QVERIFY(tokenizer != nullptr);
        QCOMPARE(conv->name, QStringLiteral("conv_frontend.onnx"));
        QCOMPARE(encoder->name, QStringLiteral("encoder.int8.onnx"));
        QCOMPARE(decoder->name, QStringLiteral("decoder.int8.onnx"));
        QCOMPARE(tokenizer->name, QStringLiteral("tokenizer/merges.txt"));
        // 仓库布局与落盘布局不同：下载地址要带 `model_0.6B/`，落盘仍在根目录。
        QCOMPARE(conv->sourcePath, QStringLiteral("model_0.6B/conv_frontend.onnx"));
        QVERIFY(spec.fileByRole(ModelFileRole::Primary) == nullptr);
    }

    void idsAreUnique()
    {
        QSet<QString> ids;
        for (const ModelSpec &spec : models()) {
            QVERIFY(!spec.id.isEmpty());
            QVERIFY2(!ids.contains(spec.id), qPrintable(spec.id));
            ids.insert(spec.id);
        }
    }

    void namesAreStableForProbesAndUi()
    {
        QCOMPARE(modelKindName(ModelKind::Asr), QStringLiteral("asr"));
        QCOMPARE(modelKindName(ModelKind::Tts), QStringLiteral("tts"));
        QCOMPARE(modelFamilyName(ModelFamily::SenseVoice), QStringLiteral("sense_voice"));
        QCOMPARE(modelFamilyName(ModelFamily::Paraformer), QStringLiteral("paraformer"));
        QCOMPARE(modelFamilyName(ModelFamily::Qwen3Asr), QStringLiteral("qwen3_asr"));
        QCOMPARE(modelRuntimeName(ModelRuntime::SherpaOnnx), QStringLiteral("sherpa_onnx"));
    }
};

QTEST_MAIN(ModelCatalogTest)
#include "ModelCatalogTest.moc"
