#include "windows/ShellThumbnailProvider.h"

#include "windows/MediaFacts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shobjidl_core.h> // IShellItemImageFactory / SHCreateItemFromParsingName / SIIGBF_*
#include <propkey.h>       // PKEY_Media_Duration：容器头读不出时长时的兜底（mkv / avi…）
#include <wrl/client.h>    // Microsoft::WRL::ComPtr（Windows SDK 头文件，不引 ATL）

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

namespace jiwei
{
namespace shell_thumbs
{
namespace
{

/// 本线程的 COM 套间。`RPC_E_CHANGED_MODE` = 线程已经被初始化成另一种套间：沿用它，
/// **不要** `CoUninitialize`（不是这次调用初始化的）。
class ComApartment
{
public:
    ComApartment()
    {
        const HRESULT hr =
            CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
        m_hr = hr;
        if (SUCCEEDED(hr)) {
            m_owned = true; // S_OK 与 S_FALSE（本线程已按同一模式初始化）都要配一次释放
        } else if (hr == RPC_E_CHANGED_MODE) {
            m_reused = true; // 已有套间（例如 STA）：照常调 Shell，不重复释放
        }
    }

    ~ComApartment()
    {
        if (m_owned) {
            CoUninitialize();
        }
    }

    ComApartment(const ComApartment &) = delete;
    ComApartment &operator=(const ComApartment &) = delete;

    bool usable() const { return SUCCEEDED(m_hr) || m_reused; }
    HRESULT hr() const { return m_hr; }

private:
    HRESULT m_hr = E_FAIL;
    bool m_owned = false;
    bool m_reused = false;
};

/// HBITMAP → QImage（32bpp BGRA）。Shell 的位图 alpha 通常有意义（图标有透明背景），
/// 但视频缩略图实测 alpha 全 0——那种情况按“不透明”补满，否则整张是透明的。
QImage imageFromBitmap(HBITMAP bitmap)
{
    if (bitmap == nullptr) {
        return {};
    }
    BITMAP info{};
    if (GetObjectW(bitmap, sizeof(info), &info) != sizeof(info) || info.bmWidth <= 0
        || info.bmHeight <= 0) {
        return {};
    }

    BITMAPINFO dib{};
    dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dib.bmiHeader.biWidth = info.bmWidth;
    // 负高度 = 自上而下，行序与 QImage 一致（不用再翻一遍）。
    dib.bmiHeader.biHeight = -info.bmHeight;
    dib.bmiHeader.biPlanes = 1;
    dib.bmiHeader.biBitCount = 32;
    dib.bmiHeader.biCompression = BI_RGB;

    QImage image(info.bmWidth, info.bmHeight, QImage::Format_ARGB32);
    if (image.isNull()) {
        return {};
    }
    HDC screen = GetDC(nullptr);
    const int lines =
        GetDIBits(screen, bitmap, 0, UINT(info.bmHeight), image.bits(), &dib, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screen);
    if (lines != info.bmHeight) {
        return {};
    }

    // Format_ARGB32 在小端机器上的内存布局就是 B,G,R,A；直接看 alpha 字节。
    bool anyAlpha = false;
    for (int y = 0; y < image.height() && !anyAlpha; ++y) {
        const uchar *line = image.constScanLine(y);
        for (int x = 0; x < image.width(); ++x) {
            if (line[x * 4 + 3] != 0) {
                anyAlpha = true;
                break;
            }
        }
    }
    if (!anyAlpha) {
        for (int y = 0; y < image.height(); ++y) {
            uchar *line = image.scanLine(y);
            for (int x = 0; x < image.width(); ++x) {
                line[x * 4 + 3] = 255;
            }
        }
    }
    return image;
}

QString hresultText(HRESULT hr)
{
    return QStringLiteral("0x%1").arg(quint32(hr), 8, 16, QLatin1Char('0')).toUpper();
}

/// 时长兜底：**容器头读不出来时**问 Shell 的属性系统（`System.Media.Duration`，100 ns）。
///
/// 为什么需要它（实现票 13 的回归）：以前时长是 Qt 解码器报的，换成 Shell 出图之后
/// `MediaFacts` 是唯一来源，而它只认识 WAV / MP4 家族。mkv / avi / webm 于是从"有角标"
/// 变成 `--:--`。Windows 自己的属性处理器知道这些容器的时长（列在资源管理器"长度"那一栏），
/// 而且与缩略图一样在**进程外**解析，不加载任何 Qt 解码器。
qint64 shellDurationMs(IShellItemImageFactory *factory)
{
    Microsoft::WRL::ComPtr<IShellItem2> item;
    if (factory == nullptr
        || FAILED(factory->QueryInterface(IID_PPV_ARGS(item.GetAddressOf())))) {
        return -1;
    }
    UINT64 duration100ns = 0;
    if (FAILED(item->GetUInt64(PKEY_Media_Duration, &duration100ns)) || duration100ns == 0) {
        return -1;
    }
    const qint64 ms = qint64(duration100ns / 10000ULL);
    // 与 `MediaFacts` 同一条 sanity：超过 24 小时的一定是属性处理器给了荒唐值
    return ms > 0 && ms <= qint64(24) * 3600 * 1000 ? ms : -1;
}

} // namespace

Result grabShellThumbnailDetailed(const QString &absolutePath)
{
    Result result;
    result.thumbnail.skipReason = video_thumbs::SkipReason::Failed; // 除非真的拿到内容帧

    if (absolutePath.isEmpty() || !QFileInfo::exists(absolutePath)) {
        result.thumbnail.note = QStringLiteral("文件不存在");
        return result;
    }

    // 时长仍然只从容器头来（Shell 只给图，不给时长；读不出就是 --:--）。
    const media_facts::Facts facts = media_facts::probeFacts(absolutePath);
    if (facts.durationMs > 0) {
        result.thumbnail.durationMs = facts.durationMs;
    }

    ComApartment apartment;
    if (!apartment.usable()) {
        result.thumbnail.note =
            QStringLiteral("COM 初始化失败（%1）").arg(hresultText(apartment.hr()));
        return result;
    }

    // `SHCreateItemFromParsingName` 只认绝对路径（相对路径会直接 `0x80070002`）。
    // 产品里拿到的是附件原路径（通常是绝对），这里仍然兜一次，探针传相对路径也能用。
    const QString nativePath =
        QDir::toNativeSeparators(QFileInfo(absolutePath).absoluteFilePath());
    Microsoft::WRL::ComPtr<IShellItemImageFactory> factory;

    QElapsedTimer createTimer;
    createTimer.start();
    result.createHr = SHCreateItemFromParsingName(
        reinterpret_cast<LPCWSTR>(nativePath.utf16()), nullptr,
        IID_PPV_ARGS(factory.GetAddressOf()));
    result.createMs = createTimer.elapsed();
    if (FAILED(result.createHr)) {
        result.thumbnail.note =
            QStringLiteral("Shell 打不开这个路径（%1）").arg(hresultText(result.createHr));
        return result;
    }

    // 容器头只认识 WAV / MP4 家族；其余容器（mkv / avi / webm…）向 Shell 的属性系统要时长。
    // 只在这时才问：能读头的文件已经当场有了答案，不必多一次进程外往返。
    if (result.thumbnail.durationMs <= 0) {
        const qint64 ms = shellDurationMs(factory.Get());
        if (ms > 0) {
            result.thumbnail.durationMs = ms;
        }
    }

    // 360px、只接受缩略图、等比缩进这个框。**不带 BIGGERSIZEOK**：带上会拿到原图。
    SIZE request{kRequestPixels, kRequestPixels};
    HBITMAP bitmap = nullptr;
    QElapsedTimer imageTimer;
    imageTimer.start();
    result.getImageHr = factory->GetImage(
        request, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &bitmap);
    result.getImageMs = imageTimer.elapsed();
    if (FAILED(result.getImageHr) || bitmap == nullptr) {
        if (bitmap != nullptr) {
            DeleteObject(bitmap);
        }
        result.thumbnail.note =
            QStringLiteral("Shell 没有给出缩略图（%1）").arg(hresultText(result.getImageHr));
        return result;
    }

    const QImage image = imageFromBitmap(bitmap);
    DeleteObject(bitmap);
    if (image.isNull()) {
        result.thumbnail.note = QStringLiteral("Shell 位图转换失败");
        return result;
    }
    result.bitmapWidth = image.width();
    result.bitmapHeight = image.height();

    // 纯黑/纯色：Shell 没有位置控制，不能在它内部换一帧；按失败处理，卡片画图标 + 时长。
    if (video_thumbs::isNearBlack(image)) {
        result.nearBlack = true;
        result.thumbnail.note = QStringLiteral("Shell 缩略图接近纯色（近黑/近白），按失败处理");
        return result;
    }

    result.thumbnail.frame = image;
    result.thumbnail.skipReason = video_thumbs::SkipReason::Ok;
    result.thumbnail.note.clear();
    return result;
}

video_thumbs::VideoThumbnail grabShellThumbnail(const QString &absolutePath)
{
    return grabShellThumbnailDetailed(absolutePath).thumbnail;
}

} // namespace shell_thumbs
} // namespace jiwei
