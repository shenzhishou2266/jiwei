// 语音听写的模型存放与校验（票 02 的地基）。
//
// 这一层只回答四件事，全部是**纯的**（不联网、不建窗口、不碰音频）：
//
//   1. 模型根目录在哪：**exe 同级 `models/`** 优先；不可写（Program Files / 只读介质）
//      回落 `%LOCALAPPDATA%\jiwei\models`。模型**不跟数据目录搬**。
//   2. 一个模型在磁盘上的形状：`<root>/<id>/{model.int8.onnx,tokens.txt,LICENSE,manifest.json}`。
//   3. 它现在是什么状态：缺目录 / 缺文件 / 校验不过 / 可用。
//   4. 每个文件从哪下、下到哪、期望多大/什么哈希。
//
// 分发口径（票 02 修订）：**ModelScope 逐文件**，不再下 GitHub 的 `.tar.bz2`——
// 国内实测 ModelScope 约 30 MB/s，GitHub 直连约 26 KB/s，且逐文件省掉解压与暂存目录。
// 每个文件的大小与 SHA-256 是**写死的已知值**，下载后做强校验，不再是 TOFU。
#pragma once

#include <QList>
#include <QMetaType>
#include <QString>

#include <atomic>

namespace jiwei
{
namespace dictation
{

/// 模型是给哪种能力用的。听写（ASR）是这一册；TTS 以后走自己的合成接缝，但共用目录/交付。
enum class ModelKind
{
    Asr,
    Tts,
};

/// 推理运行时。sherpa-onnx 是当前唯一的一个；换运行时是 `RecognizerFactory` 的一支。
enum class ModelRuntime
{
    SherpaOnnx,
    Other,
};

/// sherpa-onnx 里的模型族。文件形状与配置字段按族不同（SenseVoice / Paraformer / Whisper…）。
enum class ModelFamily
{
    SenseVoice,
    Paraformer,
    Whisper,
    Qwen3Asr,
    Other,
};

/// 一个文件在模型里扮演什么角色。识别器按 role 取文件，不再写死 `model.int8.onnx` / `tokens.txt`。
enum class ModelFileRole
{
    Primary,      // 单文件模型的主模型（SenseVoice / Paraformer）
    Tokens,       // tokens.txt
    Encoder,      // Whisper 的 encoder / Qwen3 的 encoder
    Decoder,      // Whisper 的 decoder / Qwen3 的 decoder
    ConvFrontend, // Qwen3 的 conv_frontend（mel → audio tokens）
    Tokenizer,    // Qwen3 的 tokenizer 目录（vocab.json / merges.txt / tokenizer_config.json）
    License,      // 权重协议原文
    Other,
};

/// 模型目录里的一个文件。
struct ModelFile
{
    QString name;    // 相对文件名（也是落盘位置）
    qint64 bytes;    // 已知大小（0 = 不校验大小）
    QString sha256;  // 已知小写 hex（空 = 不校验哈希）
    bool required;   // 缺了它就不算可用
    ModelFileRole role = ModelFileRole::Primary;
    /// 下载源里的相对路径；空 = 与 `name` 相同。
    /// 用于“仓库里的目录布局与落盘布局不同”的情况（Qwen3 在 ModelScope 的
    /// `model_0.6B/…`，落盘仍是根目录）。
    QString sourcePath;
};

/// 一个模型的描述。目录里每一条都是这个形状；`kind` 现在只有 ASR 条目。
struct ModelSpec
{
    QString id;            // 目录名，也是 manifest 的 id
    QString displayName;   // 关于页/提示里给人看的名字
    QString version;       // 模型版本（2024-07-17）
    QString sourceBaseUrl; // 逐文件下载的基地址（镜像前缀替换的就是它）
    QList<ModelFile> files;
    QString licenseName; // 权重协议名（关于页署名用）
    ModelKind kind = ModelKind::Asr;
    ModelFamily family = ModelFamily::SenseVoice;
    ModelRuntime runtime = ModelRuntime::SherpaOnnx;
    /// 同 kind 里的默认项；目录只有一个 ASR 时就是它。
    bool isDefault = false;
    /// 这个模型能可靠吃下的单段上限（毫秒）。Qwen3 的 KV 缓存把
    /// 提示词 + 音频 + 生成文本一起卡在 512，30 秒语音会挤掉转写尾巴，
    /// 所以它单独降到 20 秒（见 ADR-0160）。默认仍是切段器的 30 秒。
    int maxSegmentMs = 30000;

    /// 按角色找文件（同角色取第一个；没有 → nullptr）。
    const ModelFile *fileByRole(ModelFileRole role) const;
};

/// 模型大小合计（字节；设置页的“约 X MB”从这里来）。
qint64 totalBytes(const ModelSpec &spec);

/// 模型种类/族/运行时的稳定名字（探针与以后的设置页读它）。
QString modelKindName(ModelKind kind);
QString modelFamilyName(ModelFamily family);
QString modelRuntimeName(ModelRuntime runtime);

/// SenseVoice-small int8（ModelScope 的 `pengzhendong/sherpa-onnx-sense-voice-...`）。
const ModelSpec &senseVoiceSmall();

/// Qwen3-ASR-0.6B int8（ModelScope 的 `zengshuishui/Qwen3-ASR-onnx` 的 `model_0.6B`）。
/// 三份 ONNX + 一个 tokenizer 目录；中文略强于 SenseVoice、中英混说更强，代价是约 941 MB。
const ModelSpec &qwen3Asr();

/// 模型根目录。
///
/// `exeDirWritable` 由调用方判定（能不能在 exe 同级建/写 `models/`）；这里只按结果选路，
/// 不自己去碰文件系统——于是"装在 Program Files 会回落"这条能直接单测。
QString modelsRoot(const QString &exeDir, const QString &localAppData, bool exeDirWritable);

/// 一个模型在磁盘上的位置（全部是绝对路径，已 clean）。
struct ModelPaths
{
    QString root;     // 模型根
    QString dir;      // <root>/<id>
    QString manifest; // <dir>/manifest.json
    QString license;  // <dir>/LICENSE

    /// 目录里某个文件的绝对路径（`name` 是相对文件名）。
    QString file(const QString &name) const;
};

ModelPaths modelPaths(const QString &root, const ModelSpec &spec);

/// 某个文件的实际下载地址：镜像为空 → `spec.sourceBaseUrl`；否则把镜像当前缀（自动补 `/`）。
QString resolveFileUrl(const ModelSpec &spec, const ModelFile &file, const QString &mirror);

/// 下载中的临时目录：放在**模型目录之外**（`<root>/.download-<id>`），
/// 于是"下到一半"不会被 `inspect` 当成一个不完整的模型。
QString downloadDir(const ModelPaths &paths, const ModelSpec &spec);
QString downloadPartPath(const ModelPaths &paths, const ModelSpec &spec, const ModelFile &file);

/// manifest 里的一个文件：名字、字节数、sha256（小写 hex；空 = 没记）。
struct ManifestEntry
{
    QString name;
    qint64 bytes = 0;
    QString sha256;
};

/// 安装完成后写下的那份清单。
struct Manifest
{
    QString id;
    QString version;
    QString source;
    QString license;
    QList<ManifestEntry> files;
};

/// 从 `ModelSpec` 的已知大小/哈希生成 manifest（下载器用；不读磁盘）。
Manifest manifestFromSpec(const ModelSpec &spec, const QString &source);

/// 按磁盘上的真实文件生成 manifest（离线拷贝/探针用；大文件会读一遍）。
Manifest manifestFor(const ModelPaths &paths, const ModelSpec &spec, const QString &source);

/// 写 manifest（QSaveFile，原子替换；目录不存在时失败）。
bool writeManifest(const QString &path, const Manifest &manifest, QString *error = nullptr);

/// 读 manifest。解析失败 / 形状不对 → false，`error` 给一句原因。
bool readManifest(const QString &path, Manifest *manifest, QString *error = nullptr);

/// 给一个文件算 sha256（小写 hex）。读不出来 → 空串 + `error`。
///
/// `cancel` 非空时每读一块（1 MB）看一次；被取消也返回空串，但**不写 `error`**——
/// 取消不是坏文件，调用方看那个标志自己决定（C2：校验跑在工作线程上，要能中途停）。
QString sha256OfFile(const QString &path, QString *error = nullptr,
                     const std::atomic_bool *cancel = nullptr);

/// 磁盘上的状态。
enum class ModelState
{
    Missing,    // 目录不在
    Incomplete, // 必需文件缺 / 是 0 字节
    Corrupt,    // manifest 读不了 / 大小或哈希对不上
    Ready,      // 可用
};

QString modelStateName(ModelState state);

/// 检查一个模型目录。
///
/// `verifyHashes = false` 时只比大小（正常装载走这条，不为 228 MB 每次算一遍哈希）；
/// `true` 时连 sha256 一起验（下载完成后、探针、用户点"检查"走这条）。
///
/// **没有 manifest**：`verifyHashes = false` 时只要文件齐就算 Ready（允许"拷一个目录过来"
/// 的离线安装）；`verifyHashes = true` 时算 Corrupt——要验哈希却没有清单，本身就不完整。
ModelState inspect(const ModelPaths &paths, const ModelSpec &spec, bool verifyHashes,
                   QString *reason = nullptr);

} // namespace dictation
} // namespace jiwei

// 引擎的 UI 线程 → worker 线程要按值传这几样（C1：换模型）。Qt 的队列连接需要它们是 metatype。
Q_DECLARE_METATYPE(jiwei::dictation::ModelState)
Q_DECLARE_METATYPE(jiwei::dictation::ModelPaths)
Q_DECLARE_METATYPE(jiwei::dictation::ModelSpec)
