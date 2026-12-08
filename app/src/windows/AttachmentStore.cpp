#include "windows/AttachmentStore.h"

#include "windows/AttachmentKinds.h"
#include "windows/TimelineRows.h" // attachmentPathIsAbsolute：路径形状的判据只有核心那一份

#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QMimeData>
#include <QUrl>
#include <QUuid>

#include <atomic>

namespace jiwei
{
namespace attachment_store
{
namespace
{

/// 附件图片真解了几次（只服务探针，见头文件）。
std::atomic<int> g_imageLoads{0};

/// 数据目录下的 images 目录（自动创建）。只被 `saveImage` 用，所以不进接口。
QString imageStorePath(const QString &dataPath)
{
    const QString path = dataPath + QStringLiteral("/images");
    QDir().mkpath(path);
    return path;
}

/// 扩展名判据转给 `attachment_kinds`：那张表只此一份（票 05）。
bool isImageFile(const QString &path)
{
    return attachment_kinds::isImagePath(path);
}

} // namespace

QString saveImage(const QImage &image, const QString &dataPath)
{
    if (image.isNull()) {
        return QString();
    }
    const QString fileName = QUuid::createUuid().toString(QUuid::WithoutBraces)
                             + QStringLiteral(".png");
    const QString fullPath = imageStorePath(dataPath) + QLatin1Char('/') + fileName;
    if (!image.save(fullPath, "PNG")) {
        // 写不进去（磁盘满 / 目录不可写 / 位图太大）时**不能**把路径交回去：那会让记录
        // 指向一个不存在的附件，卡片上永远是一块空白。
        QFile::remove(fullPath);
        return QString();
    }
    return QStringLiteral("images/") + fileName;
}

QString dataFileFullPath(const QString &dataPath, const QString &relativePath)
{
    return dataPath + QLatin1Char('/') + relativePath;
}

QString attachmentFullPath(const QString &dataPath, const QString &attachmentPath)
{
    if (attachmentPathIsAbsolute(attachmentPath)) {
        return attachmentPath;
    }
    return dataFileFullPath(dataPath, attachmentPath);
}

QImage loadAttachmentImage(const QString &dataPath, const QString &attachmentPath, int maxDim)
{
    g_imageLoads.fetch_add(1, std::memory_order_relaxed);
    QImageReader reader(attachmentFullPath(dataPath, attachmentPath));
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (maxDim > 0 && size.isValid() && size.width() > maxDim) {
        const int height = qMax(1, size.height() * maxDim / size.width());
        reader.setScaledSize(QSize(maxDim, height));
    }
    return reader.read();
}

int imageLoads()
{
    return g_imageLoads.load(std::memory_order_relaxed);
}

QSize imageHeaderSize(const QString &absolutePath)
{
    if (absolutePath.isEmpty()) {
        return QSize();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    return size.isValid() && !size.isEmpty() ? size : QSize();
}

QImage loadImagePreview(const QString &absolutePath, const QSize &box)
{
    if (absolutePath.isEmpty()) {
        return QImage();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    const bool hasBox = box.isValid() && !box.isEmpty();
    // 只缩不放：小图按原尺寸解，免得把它放大成一块糊掉的色块。
    if (hasBox && source.isValid() && !source.isEmpty()
        && (source.width() > box.width() || source.height() > box.height())) {
        reader.setScaledSize(source.scaled(box, Qt::KeepAspectRatio));
    }
    const QImage image = reader.read();
    if (image.isNull()) {
        return QImage();
    }
    // 有些格式不支持 setScaledSize（解码器仍交出原尺寸）：这里补一刀，保证内存与
    // 控件尺寸都停在"预览框"这一档。
    if (hasBox && (image.width() > box.width() || image.height() > box.height())) {
        return image.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return image;
}

QImage loadImageOriginal(const QString &absolutePath)
{
    if (absolutePath.isEmpty()) {
        return QImage();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    return reader.read();
}

QList<QImage> imagesFromMime(const QMimeData *mime)
{
    QList<QImage> images;
    if (mime == nullptr) {
        return images;
    }
    if (mime->hasImage()) {
        const QImage image = qvariant_cast<QImage>(mime->imageData());
        if (!image.isNull()) {
            images.append(image);
        }
        return images;
    }
    for (const QUrl &url : mime->urls()) {
        const QString file = url.toLocalFile();
        if (!isImageFile(file)) {
            continue;
        }
        QImageReader reader(file);
        reader.setAutoTransform(true);
        QImage image = reader.read();
        if (!image.isNull()) {
            images.append(image);
        }
    }
    return images;
}

QStringList localFilesFromMime(const QMimeData *mime)
{
    QStringList files;
    if (mime == nullptr) {
        return files;
    }
    for (const QUrl &url : mime->urls()) {
        const QString file = url.toLocalFile(); // 非本地 URL（http 之类）给空串
        if (!file.isEmpty()) {
            files.append(file);
        }
    }
    return files;
}

} // namespace attachment_store
} // namespace jiwei
