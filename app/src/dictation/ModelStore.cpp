#include "dictation/ModelStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

#include <algorithm>

namespace jiwei
{
namespace dictation
{

namespace
{

QString childPath(const QString &dir, const QString &name)
{
    return QDir(dir).filePath(name);
}

} // namespace

const ModelSpec &senseVoiceSmall()
{
    // 大小与 SHA-256 来自 ModelScope 仓库的文件清单（2026-10-24 核对）。
    static const ModelSpec spec{
        QStringLiteral("sense-voice-int8-2024-07-17"),
        QStringLiteral("SenseVoiceSmall"),
        QStringLiteral("2024-07-17"),
        QStringLiteral("https://modelscope.cn/models/pengzhendong/"
                       "sherpa-onnx-sense-voice-zh-en-ja-ko-yue/resolve/master"),
        {
            ModelFile{QStringLiteral("model.int8.onnx"), 239233841,
                      QStringLiteral("c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51"),
                      true, ModelFileRole::Primary},
            ModelFile{QStringLiteral("tokens.txt"), 315894,
                      QStringLiteral("f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc"),
                      true, ModelFileRole::Tokens},
            ModelFile{QStringLiteral("LICENSE"), 71,
                      QStringLiteral("221c6df10b0931a5629adad671ea48fb7747e034c414b6d2bfa275bc3dd4ea17"),
                      true, ModelFileRole::License},
        },
        QStringLiteral("FunASR Model Open Source License v1.1"),
        ModelKind::Asr,
        ModelFamily::SenseVoice,
        ModelRuntime::SherpaOnnx,
        true,
    };
    return spec;
}

const ModelSpec &qwen3Asr()
{
    // 大小与 SHA-256 来自 ModelScope 的 `zengshuishui/Qwen3-ASR-onnx`（model_0.6B +
    // tokenizer，2026-11-08 核对；与 sherpa-onnx 的 int8 导出逐字节一致）。
    // 仓库里的布局是 `model_0.6B/…`，落盘仍是模型根目录，所以逐个文件给 sourcePath。
    static const ModelSpec spec{
        QStringLiteral("qwen3-asr-0.6b-int8-2026-03-25"),
        QStringLiteral("Qwen3-ASR 0.6B"),
        QStringLiteral("2026-03-25"),
        QStringLiteral("https://modelscope.cn/models/zengshuishui/Qwen3-ASR-onnx/resolve/master"),
        {
            ModelFile{QStringLiteral("conv_frontend.onnx"), 44148281,
                      QStringLiteral("d22dc4423e0940e49884e903d2ea2f7e5567c14fc1aed97e4e26d6b8f208ef9e"),
                      true, ModelFileRole::ConvFrontend,
                      QStringLiteral("model_0.6B/conv_frontend.onnx")},
            ModelFile{QStringLiteral("encoder.int8.onnx"), 182491662,
                      QStringLiteral("60748d3e6744a57c9c91e1b17424a6c2990567e8adceb0783940c03ed98fa9d9"),
                      true, ModelFileRole::Encoder,
                      QStringLiteral("model_0.6B/encoder.int8.onnx")},
            ModelFile{QStringLiteral("decoder.int8.onnx"), 755914231,
                      QStringLiteral("4f6885be5959ae26af3089d38ee7972c5fafbeeb1cf8d5e76eab6d8b61ca5771"),
                      true, ModelFileRole::Decoder,
                      QStringLiteral("model_0.6B/decoder.int8.onnx")},
            ModelFile{QStringLiteral("tokenizer/merges.txt"), 1671853,
                      QStringLiteral("8831e4f1a044471340f7c0a83d7bd71306a5b867e95fd870f74d0c5308a904d5"),
                      true, ModelFileRole::Tokenizer,
                      QStringLiteral("tokenizer/merges.txt")},
            ModelFile{QStringLiteral("tokenizer/vocab.json"), 2776833,
                      QStringLiteral("ca10d7e9fb3ed18575dd1e277a2579c16d108e32f27439684afa0e10b1440910"),
                      true, ModelFileRole::Tokenizer,
                      QStringLiteral("tokenizer/vocab.json")},
            ModelFile{QStringLiteral("tokenizer/tokenizer_config.json"), 12487,
                      QStringLiteral("4942d005604266809309cabc9f4e9cb89ce855d59b14681fdc0e1cc62ea26c4c"),
                      true, ModelFileRole::Tokenizer,
                      QStringLiteral("tokenizer/tokenizer_config.json")},
        },
        QStringLiteral("Apache-2.0"),
        ModelKind::Asr,
        ModelFamily::Qwen3Asr,
        ModelRuntime::SherpaOnnx,
        false,
        20000, // KV 缓存 512：30 秒会挤掉转写尾巴，20 秒才留得下生成空间
    };
    return spec;
}

const ModelFile *ModelSpec::fileByRole(ModelFileRole role) const
{
    for (const ModelFile &file : files) {
        if (file.role == role) {
            return &file;
        }
    }
    return nullptr;
}

qint64 totalBytes(const ModelSpec &spec)
{
    qint64 total = 0;
    for (const ModelFile &file : spec.files) {
        total += file.bytes;
    }
    return total;
}

QString modelKindName(ModelKind kind)
{
    switch (kind) {
    case ModelKind::Asr: return QStringLiteral("asr");
    case ModelKind::Tts: return QStringLiteral("tts");
    }
    return QStringLiteral("asr");
}

QString modelFamilyName(ModelFamily family)
{
    switch (family) {
    case ModelFamily::SenseVoice: return QStringLiteral("sense_voice");
    case ModelFamily::Paraformer: return QStringLiteral("paraformer");
    case ModelFamily::Whisper: return QStringLiteral("whisper");
    case ModelFamily::Qwen3Asr: return QStringLiteral("qwen3_asr");
    case ModelFamily::Other: break;
    }
    return QStringLiteral("other");
}

QString modelRuntimeName(ModelRuntime runtime)
{
    switch (runtime) {
    case ModelRuntime::SherpaOnnx: return QStringLiteral("sherpa_onnx");
    case ModelRuntime::Other: break;
    }
    return QStringLiteral("other");
}

QString modelsRoot(const QString &exeDir, const QString &localAppData, bool exeDirWritable)
{
    if (exeDirWritable) {
        return QDir::cleanPath(childPath(exeDir, QStringLiteral("models")));
    }
    // 回落：用户级可写目录。与数据目录无关——切数据目录不该让模型重下。
    return QDir::cleanPath(childPath(localAppData, QStringLiteral("jiwei/models")));
}

QString ModelPaths::file(const QString &name) const
{
    return childPath(dir, name);
}

ModelPaths modelPaths(const QString &root, const ModelSpec &spec)
{
    ModelPaths paths;
    paths.root = QDir::cleanPath(root);
    paths.dir = childPath(paths.root, spec.id);
    paths.manifest = childPath(paths.dir, QStringLiteral("manifest.json"));
    paths.license = childPath(paths.dir, QStringLiteral("LICENSE"));
    return paths;
}

QString resolveFileUrl(const ModelSpec &spec, const ModelFile &file, const QString &mirror)
{
    QString base = mirror.trimmed();
    if (base.isEmpty()) {
        base = spec.sourceBaseUrl;
    }
    if (!base.endsWith(QLatin1Char('/'))) {
        base += QLatin1Char('/');
    }
    const QString sourcePath = file.sourcePath.isEmpty() ? file.name : file.sourcePath;
    return base + sourcePath;
}

QString downloadDir(const ModelPaths &paths, const ModelSpec &spec)
{
    return childPath(paths.root, QStringLiteral(".download-") + spec.id);
}

QString downloadPartPath(const ModelPaths &paths, const ModelSpec &spec, const ModelFile &file)
{
    return childPath(downloadDir(paths, spec), file.name + QStringLiteral(".part"));
}

Manifest manifestFromSpec(const ModelSpec &spec, const QString &source)
{
    Manifest manifest;
    manifest.id = spec.id;
    manifest.version = spec.version;
    manifest.source = source;
    manifest.license = spec.licenseName;
    for (const ModelFile &file : spec.files) {
        manifest.files.append(ManifestEntry{file.name, file.bytes, file.sha256});
    }
    return manifest;
}

bool writeManifest(const QString &path, const Manifest &manifest, QString *error)
{
    QJsonObject root;
    root.insert(QStringLiteral("id"), manifest.id);
    root.insert(QStringLiteral("version"), manifest.version);
    root.insert(QStringLiteral("source"), manifest.source);
    root.insert(QStringLiteral("license"), manifest.license);

    QJsonArray files;
    for (const ManifestEntry &entry : manifest.files) {
        QJsonObject item;
        item.insert(QStringLiteral("name"), entry.name);
        item.insert(QStringLiteral("bytes"), static_cast<double>(entry.bytes));
        item.insert(QStringLiteral("sha256"), entry.sha256);
        files.append(item);
    }
    root.insert(QStringLiteral("files"), files);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("打不开 manifest 文件：%1").arg(file.errorString());
        }
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error != nullptr) {
            *error = QStringLiteral("写 manifest 失败：%1").arg(file.errorString());
        }
        return false;
    }
    return true;
}

bool readManifest(const QString &path, Manifest *manifest, QString *error)
{
    if (manifest == nullptr) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("打不开 manifest：%1").arg(file.errorString());
        }
        return false;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error != nullptr) {
            *error = QStringLiteral("manifest 不是合法的 JSON 对象：%1").arg(parseError.errorString());
        }
        return false;
    }

    const QJsonObject root = document.object();
    Manifest parsed;
    parsed.id = root.value(QStringLiteral("id")).toString();
    parsed.version = root.value(QStringLiteral("version")).toString();
    parsed.source = root.value(QStringLiteral("source")).toString();
    parsed.license = root.value(QStringLiteral("license")).toString();
    if (parsed.id.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("manifest 缺 id");
        }
        return false;
    }

    const QJsonValue filesValue = root.value(QStringLiteral("files"));
    if (!filesValue.isArray()) {
        if (error != nullptr) {
            *error = QStringLiteral("manifest 缺 files 数组");
        }
        return false;
    }
    for (const QJsonValue &value : filesValue.toArray()) {
        if (!value.isObject()) {
            if (error != nullptr) {
                *error = QStringLiteral("manifest 的 files 里有一项不是对象");
            }
            return false;
        }
        const QJsonObject item = value.toObject();
        ManifestEntry entry;
        entry.name = item.value(QStringLiteral("name")).toString();
        entry.bytes = static_cast<qint64>(item.value(QStringLiteral("bytes")).toDouble(-1));
        entry.sha256 = item.value(QStringLiteral("sha256")).toString();
        if (entry.name.isEmpty() || entry.bytes < 0) {
            if (error != nullptr) {
                *error = QStringLiteral("manifest 的 files 里有一项缺名字或大小");
            }
            return false;
        }
        parsed.files.append(entry);
    }

    *manifest = parsed;
    return true;
}

QString sha256OfFile(const QString &path, QString *error, const std::atomic_bool *cancel)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error != nullptr) {
            *error = QStringLiteral("打不开文件 %1：%2").arg(path, file.errorString());
        }
        return QString();
    }

    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (cancel != nullptr && cancel->load()) {
            return QString(); // 取消不是错误：调用方看那个标志
        }
        const QByteArray chunk = file.read(1024 * 1024);
        if (chunk.isEmpty() && file.error() != QFile::NoError) {
            if (error != nullptr) {
                *error = QStringLiteral("读文件 %1 失败：%2").arg(path, file.errorString());
            }
            return QString();
        }
        hash.addData(chunk);
    }
    return QString::fromLatin1(hash.result().toHex());
}

Manifest manifestFor(const ModelPaths &paths, const ModelSpec &spec, const QString &source)
{
    Manifest manifest;
    manifest.id = spec.id;
    manifest.version = spec.version;
    manifest.source = source;
    manifest.license = spec.licenseName;
    for (const ModelFile &file : spec.files) {
        const QString path = paths.file(file.name);
        ManifestEntry entry;
        entry.name = file.name;
        entry.bytes = QFileInfo(path).size();
        entry.sha256 = sha256OfFile(path);
        manifest.files.append(entry);
    }
    return manifest;
}

QString modelStateName(ModelState state)
{
    switch (state) {
    case ModelState::Missing: return QStringLiteral("missing");
    case ModelState::Incomplete: return QStringLiteral("incomplete");
    case ModelState::Corrupt: return QStringLiteral("corrupt");
    case ModelState::Ready: return QStringLiteral("ready");
    }
    return QStringLiteral("missing");
}

ModelState inspect(const ModelPaths &paths, const ModelSpec &spec, bool verifyHashes, QString *reason)
{
    const auto fail = [reason](ModelState state, const QString &text) {
        if (reason != nullptr) {
            *reason = text;
        }
        return state;
    };

    if (!QFileInfo(paths.dir).isDir()) {
        return fail(ModelState::Missing, QStringLiteral("模型目录不存在：%1").arg(paths.dir));
    }

    for (const ModelFile &file : spec.files) {
        if (!file.required) {
            continue;
        }
        const QFileInfo info(paths.file(file.name));
        if (!info.exists()) {
            return fail(ModelState::Incomplete, QStringLiteral("缺少 %1").arg(file.name));
        }
        if (info.size() <= 0) {
            return fail(ModelState::Incomplete, QStringLiteral("%1 是空文件").arg(file.name));
        }
    }

    if (!QFileInfo(paths.manifest).exists()) {
        if (verifyHashes) {
            return fail(ModelState::Corrupt, QStringLiteral("缺少 manifest.json，无法校验"));
        }
        // 允许"整个目录拷过来"的离线安装：文件齐就算可用，只是没做完整性校验。
        if (reason != nullptr) {
            reason->clear();
        }
        return ModelState::Ready;
    }

    Manifest manifest;
    QString manifestError;
    if (!readManifest(paths.manifest, &manifest, &manifestError)) {
        return fail(ModelState::Corrupt, manifestError);
    }
    if (manifest.id != spec.id) {
        return fail(ModelState::Corrupt,
                    QStringLiteral("manifest 的 id 是 %1，不是 %2").arg(manifest.id, spec.id));
    }

    for (const ModelFile &file : spec.files) {
        if (!file.required) {
            continue;
        }
        const auto entry = std::find_if(manifest.files.cbegin(), manifest.files.cend(),
                                        [&file](const ManifestEntry &item) {
                                            return item.name == file.name;
                                        });
        if (entry == manifest.files.cend()) {
            return fail(ModelState::Corrupt, QStringLiteral("manifest 里没有 %1").arg(file.name));
        }
        const QFileInfo info(paths.file(file.name));
        if (info.size() != entry->bytes) {
            return fail(ModelState::Corrupt,
                        QStringLiteral("%1 的大小是 %2，manifest 写的是 %3")
                            .arg(file.name)
                            .arg(info.size())
                            .arg(entry->bytes));
        }
        if (verifyHashes && !entry->sha256.isEmpty()) {
            const QString actual = sha256OfFile(paths.file(file.name));
            if (actual.compare(entry->sha256, Qt::CaseInsensitive) != 0) {
                return fail(ModelState::Corrupt, QStringLiteral("%1 的 sha256 对不上").arg(file.name));
            }
        }
    }

    if (reason != nullptr) {
        reason->clear();
    }
    return ModelState::Ready;
}

} // namespace dictation
} // namespace jiwei
