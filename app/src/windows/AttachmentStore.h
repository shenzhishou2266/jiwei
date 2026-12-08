// 附件的**字节与位置**：落在哪、怎么存、怎么读、从 MIME 里捞出哪些文件。
//
// 它与呈现控件的分工，是被 21 个包含点逼出来的：原来的 `windows/timeline_images.h` 同时住着
// 图片存取、MIME 捕获、三种缩略图控件、流式布局与带听写的文本编辑。于是"只想知道一个附件
// 的绝对路径"的模块（分析板、探针、图片查看窗、附件管道）也要把整套控件与 Theme 编一遍；
// 其中 `AttachmentPipeline.h` 甚至在文件头写着"不碰控件"，却为了 `saveImage` 包含了控件头。
//
// 这个模块只回答六个问题：
//   - 自产附件放在数据目录的哪个子目录（`saveImage` 内部用，不对外）；
//   - 一张位图落盘后，条目里该写哪条相对路径（`saveImage`）；
//   - 数据目录内的相对路径 → 绝对路径（`dataFileFullPath`）；
//   - 附件路径（相对或绝对）→ 真实位置（`attachmentFullPath`）；
//   - 一个附件路径 → 解出来的位图（`loadAttachmentImage`）；
//   - 图片文件头尺寸 / 小图 / 原图（`imageHeaderSize` / `loadImagePreview` / `loadImageOriginal`）；
//   - 剪贴板/拖放的 MIME → 位图或本地文件清单（`imagesFromMime` / `localFilesFromMime`）。
//
// **路径怎么解析不在这里发明**：`attachmentFullPath` 问的是核心的路径形状判据
// （`attachmentPathIsAbsolute`，见 `windows/TimelineRows.h`）。这里只做"形状 → 位置"的拼接。
//
// 判据与不纯的那几步各只有一处：`saveImage` 是唯一写磁盘的入口，`loadAttachmentImage` 是唯一
// 解附件的入口；控件只呈现调用方量好/解好的值（与 `AttachmentFileFacts` 同一条做法）。
#pragma once

#include <QImage>
#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

class QMimeData;

namespace jiwei
{
namespace attachment_store
{

/// 一张位图落进 `<数据目录>/images/`，返回条目里该写的相对路径（`images/<uuid>.png`）。
/// **写失败返回空串**：调用方据此保住待存列表并给用户一句解释，绝不写一条指向空气的记录。
QString saveImage(const QImage &image, const QString &dataPath);

/// 数据目录内的相对路径 → 绝对路径。**只做拼接**：路径形状的判断在 `attachmentFullPath`。
QString dataFileFullPath(const QString &dataPath, const QString &relativePath);

/// 附件在磁盘上的**真实位置**：绝对路径原样用，其余相对数据目录解析。
///
/// 形状与来源不是同一个问题：`../outside/x.png` 的形状是相对的（要拼数据目录才找得到），
/// 来源却是引用（永不删）；绝对路径的图片若拼在数据目录后面同样找不到。
QString attachmentFullPath(const QString &dataPath, const QString &attachmentPath);

/// 读取一个附件（图片）的位图；`maxDim > 0` 且更宽时按宽等比降采样（不放大）。
/// 文件不在或解不开时返回空位图——调用方据此回落，不把"读不出来"当成错误。
QImage loadAttachmentImage(const QString &dataPath, const QString &attachmentPath, int maxDim = 360);

/// **只读文件头**得到图片尺寸（不解像素）。读不出 / 不认识时返回无效尺寸。
/// 待存图片的占位格靠它定比例：许多张图一起挂上来时，先在 UI 线程摆好占位，
/// 真正的小图由工作线程解（见 `windows/AttachmentImageLoader.h`）。
QSize imageHeaderSize(const QString &absolutePath);

/// 按**框**等比解一张小图（只缩不放；`box` 无效时退回原尺寸）。
///
/// 与 `loadAttachmentImage` 的区别：这里不拼数据目录，收的是实际位置；并且优先
/// `QImageReader::setScaledSize()`，JPEG 一类格式在解码阶段就降采样，不会先解一张
/// 24MP 原图再缩。文件不在 / 解不开返回空位图。
QImage loadImagePreview(const QString &absolutePath, const QSize &box);

/// 解**原图**（保存 / 查看器用，必须全分辨率）。文件不在 / 解不开返回空位图。
QImage loadImageOriginal(const QString &absolutePath);

/// `loadAttachmentImage` 真被调用了几次（探针判据，与 `video_thumbs::decoderCalls()` 同一条
/// 约定）。编辑卡接上 `ImageThumbnailMemo` 之后，已存图的重建不再走这里（候选 05）。
int imageLoads();

/// 从剪贴板/拖放的 MIME 提取图片：位图优先，其次本地图片文件（粘贴顺序）。
QList<QImage> imagesFromMime(const QMimeData *mime);

/// 从 MIME 里取出**磁盘上的文件**（本地文件 URL，顺序 = 用户拖的顺序）。
/// 文件夹也在里面：它不是附件，但"拖进来的是文件夹"要由调用方给出可见反馈。
QStringList localFilesFromMime(const QMimeData *mime);

} // namespace attachment_store
} // namespace jiwei
