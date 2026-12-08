#include "windows/MediaFacts.h"

#include <QFile>
#include <QFileInfo>

#include <cmath>

namespace jiwei
{
namespace media_facts
{
namespace
{

/// 大端读 32 位（MP4 的 box 长度、`mvhd` / `tkhd` 的字段都是大端）。
quint32 be32(const QByteArray &bytes, int offset)
{
    if (offset < 0 || offset + 4 > bytes.size()) {
        return 0;
    }
    return (quint32(quint8(bytes.at(offset))) << 24)
           | (quint32(quint8(bytes.at(offset + 1))) << 16)
           | (quint32(quint8(bytes.at(offset + 2))) << 8)
           | quint32(quint8(bytes.at(offset + 3)));
}

/// 小端读 16 / 32 位（RIFF 的字段都是小端）。
quint16 le16(const QByteArray &bytes, int offset)
{
    if (offset < 0 || offset + 2 > bytes.size()) {
        return 0;
    }
    return quint16(quint16(quint8(bytes.at(offset))) | (quint16(quint8(bytes.at(offset + 1))) << 8));
}

quint32 le32(const QByteArray &bytes, int offset)
{
    if (offset < 0 || offset + 4 > bytes.size()) {
        return 0;
    }
    return quint32(quint8(bytes.at(offset))) | (quint32(quint8(bytes.at(offset + 1))) << 8)
           | (quint32(quint8(bytes.at(offset + 2))) << 16)
           | (quint32(quint8(bytes.at(offset + 3))) << 24);
}

/// 大端读 64 位（MP4 的 `largesize`：box 头里的 size 为 1 时，真正的长度跟在 type 后面）。
quint64 be64(const QByteArray &bytes, int offset)
{
    if (offset < 0 || offset + 8 > bytes.size()) {
        return 0;
    }
    return (quint64(be32(bytes, offset)) << 32) | quint64(be32(bytes, offset + 4));
}

/// RIFF/WAVE 的时长（见头文件）。RIFF 里没有"显示尺寸"。
///
/// `totalBytes` = **整个文件的大小**（`bytes` 可能只是头一段）：流式写那一档（`data` 声明长度
/// 为 0 / 0xFFFFFFFF）要按"文件里剩下的字节"算，只拿头一段的长度会把它算短。
qint64 wavDurationMs(const QByteArray &bytes, qint64 totalBytes)
{
    if (bytes.size() < 44 || bytes.left(4) != QByteArrayLiteral("RIFF")
        || bytes.mid(8, 4) != QByteArrayLiteral("WAVE")) {
        return -1;
    }
    quint32 byteRate = 0;
    qint64 dataBytes = -1;
    int offset = 12;
    while (offset + 8 <= bytes.size()) {
        const QByteArray id = bytes.mid(offset, 4);
        const quint32 size = le32(bytes, offset + 4);
        const int body = offset + 8;
        if (id == QByteArrayLiteral("fmt ") && size >= 16 && body + 8 <= bytes.size()) {
            byteRate = le32(bytes, body + 8);
        } else if (id == QByteArrayLiteral("data")) {
            // 有些写入器把 data 的长度留成 0 或 0xFFFFFFFF（流式写）：那时按"剩下的字节"算
            const qint64 remaining = totalBytes - body;
            dataBytes = (size == 0 || qint64(size) > remaining) ? remaining : qint64(size);
        }
        // chunk 之间按偶数字节对齐（RIFF 的规矩）
        offset = body + int(size) + (int(size) % 2);
    }
    if (byteRate == 0 || dataBytes <= 0) {
        return -1;
    }
    return (dataBytes * 1000) / qint64(byteRate);
}

/// 这一小段字节是不是一个 MP4 容器的开头（`ftyp` 是第一个 box 的 type）。所有 MP4 家族的
/// 判读都以它为准——`moov` 可能在文件里任何位置，所以只有"开头像不像 mp4"这件事必须在头一段里认。
bool looksLikeMp4(const QByteArray &bytes)
{
    return bytes.size() >= 8 && bytes.mid(4, 4) == QByteArrayLiteral("ftyp");
}

/// 找 `moov` 时最多读它的**头多少字节**：`mvhd` / `tkhd` 都是 `moov` 最前面的几个 child，
/// 64 KB 足够；后面的 sample 表（`stbl` 等）与"多长 / 多大"无关。
constexpr qint64 kMoovHeadBytes = 64 * 1024;

/// 顶层 box 里找 `type` 的**起始偏移**（-1 = 没找到）。
///
/// 用来回答"`moov` 在文件里到底从哪儿开始"——只读每个 box 的头 16 字节，`mdat` 那种
/// 几十 MB 的 box 靠声明长度直接跳过，**不进它内部**。于是"`moov` 在末尾、而且比
/// 头/尾两个 64 KB 窗口都远"的文件（相机直出的长视频常见：`mdat` 之后隔着几百 KB 的
/// `moov`）也能只用几次 seek 找到它。
///
/// 只处理顶层：`moov` 一定是顶层 box，这里不做完整 box 树（与 `mvhdDurationMs` 同一条取舍）。
qint64 findTopLevelBox(QFile &file, qint64 totalBytes, const char *type, qint64 *bytesRead)
{
    constexpr int kMaxBoxes = 64; // 畸形文件的安全阀：真实 mp4 顶层只有几个 box
    qint64 position = 0;
    for (int index = 0; index < kMaxBoxes; ++index) {
        if (position < 0 || position + 8 > totalBytes) {
            return -1;
        }
        if (!file.seek(position)) {
            return -1;
        }
        const QByteArray header = file.read(16);
        if (header.size() < 8) {
            return -1;
        }
        if (bytesRead != nullptr) {
            *bytesRead += header.size(); // 探针的"真读了多少字节"要把这几次也数上
        }
        const quint32 size32 = be32(header, 0);
        qint64 size = qint64(size32);
        qint64 headerBytes = 8;
        if (size32 == 1) {
            if (header.size() < 16) {
                return -1;
            }
            size = qint64(be64(header, 8));
            headerBytes = 16;
        } else if (size32 == 0) {
            size = totalBytes - position; // 0 = 一直到文件末尾
        }
        if (size < headerBytes || size > totalBytes - position) {
            return -1; // 长度荒唐 / 越界：别在这里接着猜
        }
        if (header.mid(4, 4) == QByteArray(type)) {
            return position;
        }
        position += size;
    }
    return -1;
}

/// MP4 家族的时长：扫 `moov` 里的 `mvhd`。timescale 与 duration 是**全局**时长（与轨无关），
/// 所以不必进 `trak`。
///
/// 直接按字节找 `mvhd` 而不是完整走 box 树：`moov` 可能在文件里任何位置（ffmpeg 的 mp4 封装
/// 默认把它写在**末尾**），完整走树要处理 64 位 box、`uuid` box 等一串特例，而"找到 `mvhd`
/// 那四个字节"对"这是不是一个 MP4 容器"这件事已经足够——认错的风险是量出一个荒唐的时长，
/// 所以下面还要 sanity 一遍（timescale 为 0 / 时长荒唐就返回 -1）。
///
/// **不要求这一段是文件开头**：`probeFacts` 会把**尾一段**也喂进来（`moov` 在末尾是常态），
/// 所以"是不是 mp4"这件事由调用方在头一段上用 `looksLikeMp4` 认过。
qint64 mvhdDurationMs(const QByteArray &bytes)
{
    const int at = bytes.indexOf(QByteArrayLiteral("mvhd"));
    if (at < 0 || at + 8 > bytes.size()) { // 头 8 个字节（"mvhd" + version + flags）都读不满
        return -1;
    }
    const int version = quint8(bytes.at(at + 4));
    const int body = at + 8; // 跳过 "mvhd" + version(1) + flags(3)
    quint32 timescale = 0;
    quint64 duration = 0;
    if (version == 1) {
        if (body + 28 > bytes.size()) {
            return -1;
        }
        timescale = be32(bytes, body + 16);
        duration = (quint64(be32(bytes, body + 20)) << 32) | quint64(be32(bytes, body + 24));
    } else {
        if (body + 16 > bytes.size()) {
            return -1;
        }
        timescale = be32(bytes, body + 8);
        duration = quint64(be32(bytes, body + 12));
    }
    if (timescale == 0 || duration == 0) {
        return -1;
    }
    const quint64 ms = (duration * 1000ULL) / quint64(timescale);
    // sanity：超过 24 小时的一定是解析错了（一段语音不可能是那个长度），当量不出来
    if (ms > 24ULL * 3600ULL * 1000ULL) {
        return -1;
    }
    return qint64(ms);
}

/// MP4 家族的**显示尺寸**：`trak` 里 `tkhd` 的宽高（16.16 定点）。
///
/// 为什么是 tkhd：它就是"这一段画出来多大"（容器给播放器的那个尺寸），与解码出来的帧
/// **同一个比例**——所以卡片的几何拿它当准，与"抽一帧再量"得到同一个数字，却不必解码。
///
/// **旋转**：矩阵（3x3，行主序，每条 16.16）表示 90/270 度时宽高要**互换**（手机竖拍的视频
/// 就是这一档：tkhd 里存的仍是编码时的宽高，矩阵负责把它转正）。判据取矩阵的 a / d：
/// 单位阵与 180 度时 a、d 非零；90/270 度时 a = d = 0 而 b / c 非零。
///
/// 与 `mvhdDurationMs` 同理：**不要求这一段是文件开头**（`tkhd` 在 `moov` 里，而 `moov` 常在
/// 末尾），"是不是 mp4"由调用方在头一段上用 `looksLikeMp4` 认过。
QSize tkhdDisplaySize(const QByteArray &bytes)
{
    const int at = bytes.indexOf(QByteArrayLiteral("tkhd"));
    if (at < 0 || at + 8 > bytes.size()) { // 头 8 个字节都不满：不再是"读不出来"而是截断了
        return QSize();
    }
    const int version = quint8(bytes.at(at + 4));
    const int body = at + 8;        // 跳过 "tkhd" + version(1) + flags(3)
    const int matrixAt = body + (version == 1 ? 48 : 36);
    const int sizeAt = body + (version == 1 ? 84 : 72);
    if (sizeAt + 8 > bytes.size()) {
        return QSize();
    }
    const qint32 a = qint32(be32(bytes, matrixAt));
    const qint32 b = qint32(be32(bytes, matrixAt + 4));
    const qint32 c = qint32(be32(bytes, matrixAt + 12));
    const qint32 d = qint32(be32(bytes, matrixAt + 16));
    const bool rotated = a == 0 && d == 0 && (b != 0 || c != 0);

    const double width = double(be32(bytes, sizeAt)) / 65536.0;
    const double height = double(be32(bytes, sizeAt + 4)) / 65536.0;
    // sanity：0 或者大得离谱的都是解析错了
    const auto plausible = [](double value) {
        return value >= 1.0 && value <= 16384.0;
    };
    if (!plausible(width) || !plausible(height)) {
        return QSize();
    }
    const QSize size(qRound(width), qRound(height));
    return rotated ? QSize(size.height(), size.width()) : size;
}

} // namespace

Facts factsFromBytes(const QByteArray &bytes)
{
    Facts facts;
    facts.durationMs = wavDurationMs(bytes, bytes.size());
    if (facts.durationMs < 0 && looksLikeMp4(bytes)) {
        facts.durationMs = mvhdDurationMs(bytes);
    }
    if (looksLikeMp4(bytes)) {
        facts.displaySize = tkhdDisplaySize(bytes);
    }
    return facts;
}

Facts probeFacts(const QString &absolutePath, qint64 *bytesRead)
{
    if (bytesRead != nullptr) {
        *bytesRead = 0;
    }
    if (absolutePath.isEmpty() || !QFileInfo::exists(absolutePath)) {
        return Facts{};
    }
    QFile file(absolutePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return Facts{};
    }
    const qint64 total = file.size();
    // **头一段**：WAV 的 `fmt `/`data` 与 mp4 的 `ftyp` 都在这 64 KB 里；`moov` 在头一段时
    // 时长与显示尺寸也当场就有。
    const QByteArray head = file.read(kProbeHeadBytes);
    qint64 read = head.size();
    Facts facts = factsFromBytes(head);
    // **尾一段**：只有"头一段说这是 mp4、但 `moov` 不在头一段里"才读（`moov` 在末尾是常态）。
    // 其余容器（mkv / avi…）与读得出的事实都不再碰盘——这正是"读入量与文件大小无关"的来由。
    const bool needTail =
        looksLikeMp4(head) && (facts.durationMs < 0 || !facts.displaySize.isValid());
    if (needTail && total > head.size()) {
        // 尾巴从头一段之后开始（**不重叠**）：小文件时 head + tail 恰好等于整个文件。
        const qint64 tailStart = qBound<qint64>(head.size(), total - kProbeTailBytes, total);
        file.seek(tailStart);
        const QByteArray tail = file.read(total - tailStart);
        read += tail.size();
        if (facts.durationMs < 0) {
            facts.durationMs = mvhdDurationMs(tail);
        }
        if (!facts.displaySize.isValid()) {
            facts.displaySize = tkhdDisplaySize(tail);
        }
    }
    // **`moov` 比头/尾两个窗口都远**：长视频的 `moov` 自己就有几百 KB（sample 表占地方），
    // 整块落在尾 64 KB 之外时，尾一段只看得到它的后半截。这时按**顶层 box 长度**跳过去，
    // 只读 `moov` 的头一小段——仍然与文件大小无关（`mdat` 是跳过，不是读进来）。
    //
    // 没有这一步的后果不是"少一个诊断字段"：生产缩略图源（Windows Shell）只给图、不给时长，
    // 时长只有这里一个来源，于是卡片角标会一直写 `--:--`。
    if (looksLikeMp4(head) && facts.durationMs < 0 && total > head.size()) {
        const qint64 moovAt = findTopLevelBox(file, total, "moov", &read);
        if (moovAt >= 0) {
            file.seek(moovAt);
            const QByteArray moov = file.read(qMin(kMoovHeadBytes, total - moovAt));
            read += moov.size();
            facts.durationMs = mvhdDurationMs(moov);
            if (!facts.displaySize.isValid()) {
                facts.displaySize = tkhdDisplaySize(moov);
            }
        }
    }
    if (bytesRead != nullptr) {
        *bytesRead = read;
    }
    return facts;
}

qint64 probeDurationMs(const QString &absolutePath)
{
    return probeFacts(absolutePath).durationMs;
}

bool isKnownContainer(const QString &name)
{
    const QString suffix = QFileInfo(name).suffix().toLower();
    return suffix == QLatin1String("wav") || suffix == QLatin1String("m4a")
           || suffix == QLatin1String("mp4") || suffix == QLatin1String("m4v")
           || suffix == QLatin1String("mov") || suffix == QLatin1String("3gp")
           || suffix == QLatin1String("3g2") || suffix == QLatin1String("aac");
}

} // namespace media_facts
} // namespace jiwei
