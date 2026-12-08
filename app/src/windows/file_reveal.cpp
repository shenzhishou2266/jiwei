// windows.h 必须在 Qt 头（经 file_reveal.h）之前包含：否则 winnt.h 会报 "No Target Architecture"
// （与 TimelineWindow.cpp / window_frame.cpp 同一条规矩）。
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>

#include "windows/file_reveal.h"

#include <QDir>

#include <string>

namespace jiwei
{
namespace file_reveal
{

bool startExplorerSelect(const QString &path)
{
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();

    // 文档要求调用前先初始化 COM。Qt 的 Windows 平台插件已经初始化过 OLE（剪贴板、拖放），
    // 这里再调一次只是把引用计数加一：S_FALSE 也要配对 CoUninitialize；RPC_E_CHANGED_MODE
    // （线程是 MTA）说明不是我们初始化的，不配对，但照旧试一次。
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool balanceApartment = SUCCEEDED(apartment);

    // **不经命令行**：路径 → PIDL → Shell 直接选中它。explorer 的 `/select,…` 命令行走不通
    // （见 file_reveal.h 文件头），这一条没有引号与空格可错。
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(native.c_str());
    const HRESULT opened =
        pidl != nullptr ? SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0) : E_INVALIDARG;
    if (pidl != nullptr) {
        ILFree(pidl);
    }

    if (balanceApartment) {
        CoUninitialize();
    }
    return SUCCEEDED(opened);
}

} // namespace file_reveal
} // namespace jiwei
