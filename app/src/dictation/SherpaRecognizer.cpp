#include "dictation/SherpaRecognizer.h"

#include <QFileInfo>
#include <QVector>

#include <cstring>

#include "sherpa-onnx/c-api/c-api.h"

namespace jiwei
{
namespace dictation
{

namespace
{

/// int16 → float 的分块大小：0.5 s。`OfflineStream::AcceptWaveform` 是**追加**到同一条
/// fbank 上的，所以分块喂与整段喂等价；缓冲复用，峰值 32 KB 而不是 1.92 MB（C3）。
constexpr int kChunkSamples = 8000;

} // namespace

SherpaRecognizer::~SherpaRecognizer()
{
    unload();
}

bool SherpaRecognizer::load(const ModelSpec &spec, const ModelPaths &paths, QString *error)
{
    unload();

    if (spec.runtime != ModelRuntime::SherpaOnnx) {
        if (error != nullptr) {
            *error = QStringLiteral("识别器不认识这个运行时（%1）").arg(modelRuntimeName(spec.runtime));
        }
        return false;
    }
    SherpaOnnxOfflineRecognizerConfig config;
    std::memset(&config, 0, sizeof(config));
    config.feat_config.sample_rate = 16000;
    config.feat_config.feature_dim = 80;
    config.model_config.num_threads = 4;
    config.model_config.debug = 0;
    config.model_config.provider = "cpu";
    config.decoding_method = "greedy_search";

    // **这些缓冲区必须活到 `SherpaOnnxCreateOfflineRecognizer` 调用之后**：C API 只在
    // 调用那一刻把路径拷进 C++ 配置。放进下面的 `if` 分支里会在调用前析构——Release
    // 碰巧还能读到已释放的堆，Debug 下内存被覆盖，Qwen3 的 conv_frontend 路径就变成
    // 一串乱码（C API 报 "does not exist"）。放在函数作用域，两个分支共用。
    QByteArray modelPath;
    QByteArray tokensPath;
    QByteArray convPath;
    QByteArray encoderPath;
    QByteArray decoderPath;
    QByteArray tokenizerPath;

    if (spec.family == ModelFamily::SenseVoice) {
        const ModelFile *primary = spec.fileByRole(ModelFileRole::Primary);
        const ModelFile *tokensFile = spec.fileByRole(ModelFileRole::Tokens);
        if (primary == nullptr || tokensFile == nullptr) {
            if (error != nullptr) {
                *error = QStringLiteral("模型缺少主模型或 tokens 文件");
            }
            return false;
        }
        modelPath = paths.file(primary->name).toUtf8();
        tokensPath = paths.file(tokensFile->name).toUtf8();

        config.model_config.tokens = tokensPath.constData();
        config.model_config.sense_voice.model = modelPath.constData();
        config.model_config.sense_voice.language = "zh";
        config.model_config.sense_voice.use_itn = 1;
    } else if (spec.family == ModelFamily::Qwen3Asr) {
        // Qwen3 = conv frontend + encoder + decoder + tokenizer 目录；四样缺一不可。
        const ModelFile *convFile = spec.fileByRole(ModelFileRole::ConvFrontend);
        const ModelFile *encoderFile = spec.fileByRole(ModelFileRole::Encoder);
        const ModelFile *decoderFile = spec.fileByRole(ModelFileRole::Decoder);
        const ModelFile *tokenizerFile = spec.fileByRole(ModelFileRole::Tokenizer);
        if (convFile == nullptr || encoderFile == nullptr || decoderFile == nullptr
            || tokenizerFile == nullptr) {
            if (error != nullptr) {
                *error = QStringLiteral("模型缺少 conv frontend / encoder / decoder / tokenizer");
            }
            return false;
        }
        // C API 要的是 tokenizer **目录**；目录名由第一个 tokenizer 文件反推。
        const QString tokenizerDir = QFileInfo(paths.file(tokenizerFile->name)).absolutePath();
        convPath = paths.file(convFile->name).toUtf8();
        encoderPath = paths.file(encoderFile->name).toUtf8();
        decoderPath = paths.file(decoderFile->name).toUtf8();
        tokenizerPath = tokenizerDir.toUtf8();

        config.model_config.qwen3_asr.conv_frontend = convPath.constData();
        config.model_config.qwen3_asr.encoder = encoderPath.constData();
        config.model_config.qwen3_asr.decoder = decoderPath.constData();
        config.model_config.qwen3_asr.tokenizer = tokenizerPath.constData();
        // 0 = 用 ONNX 里导出时定下的 KV 长度（这份导出是 512）。
        config.model_config.qwen3_asr.max_total_len = 0;
        config.model_config.qwen3_asr.max_new_tokens = 512;
        config.model_config.qwen3_asr.temperature = 0.0F; // 贪心
        config.model_config.qwen3_asr.top_p = 0.8F;
        config.model_config.qwen3_asr.seed = 42;
        config.model_config.qwen3_asr.hotwords = "";
    } else {
        // 加下一个模型族（Paraformer / Whisper…）就是在这里补一支，文件按 role 取；
        // 目录与下载/校验/存放都不用动。
        if (error != nullptr) {
            *error = QStringLiteral("识别器还不认识这个模型族（%1）")
                         .arg(modelFamilyName(spec.family));
        }
        return false;
    }

    m_recognizer = SherpaOnnxCreateOfflineRecognizer(&config);
    if (m_recognizer == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("创建识别器失败（模型或参数不对）");
        }
        return false;
    }
    m_family = spec.family;
    return true;
}

bool SherpaRecognizer::transcribe(const QByteArray &pcm16, QString *text, QString *error)
{
    if (m_recognizer == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("识别器没有装载");
        }
        return false;
    }

    const int count = pcm16.size() / 2;
    const qint16 *pcm = reinterpret_cast<const qint16 *>(pcm16.constData());

    const SherpaOnnxOfflineStream *stream = SherpaOnnxCreateOfflineStream(m_recognizer);
    if (stream == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("创建识别流失败");
        }
        return false;
    }
    // Qwen3 交给它一个明确的语言，别让自动识别在方言/简繁之间摇摆（中文优先）。
    if (m_family == ModelFamily::Qwen3Asr) {
        SherpaOnnxOfflineStreamSetOption(stream, "language", "Chinese");
    }

    if (m_samples.size() < kChunkSamples) {
        m_samples.resize(kChunkSamples);
    }
    for (int offset = 0; offset < count; offset += kChunkSamples) {
        const int n = qMin(kChunkSamples, count - offset);
        for (int i = 0; i < n; ++i) {
            m_samples[i] = static_cast<float>(pcm[offset + i]) / 32768.0F;
        }
        SherpaOnnxAcceptWaveformOffline(stream, 16000, m_samples.constData(), n);
    }
    SherpaOnnxDecodeOfflineStream(m_recognizer, stream);
    const SherpaOnnxOfflineRecognizerResult *result = SherpaOnnxGetOfflineStreamResult(stream);

    QString recognized;
    if (result != nullptr && result->text != nullptr) {
        recognized = QString::fromUtf8(result->text);
    }
    if (result != nullptr) {
        SherpaOnnxDestroyOfflineRecognizerResult(result);
    }
    SherpaOnnxDestroyOfflineStream(stream);

    // Qwen3 在静音/噪声上会吐 "None"（不是空串）：当作没听清，别把英文单词落进正文。
    if (m_family == ModelFamily::Qwen3Asr
        && recognized.trimmed().compare(QStringLiteral("None"), Qt::CaseInsensitive) == 0) {
        recognized.clear();
    }

    if (text != nullptr) {
        *text = recognized;
    }
    return true;
}

void SherpaRecognizer::unload()
{
    if (m_recognizer != nullptr) {
        SherpaOnnxDestroyOfflineRecognizer(m_recognizer);
        m_recognizer = nullptr;
    }
    m_family = ModelFamily::Other;
}

} // namespace dictation
} // namespace jiwei
