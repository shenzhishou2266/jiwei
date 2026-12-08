#include "TrayIcon.h"

#include <QApplication>
#include <QByteArray>
#include <QCursor>
#include <QTimer>
#include <QCursor>
#include <QFile>
#include <QMenu>
#include <QWidget>
#include <QtEndian>

#include <windows.h>
#include <shellapi.h>

namespace
{
constexpr UINT WM_TRAY_CALLBACK = WM_APP + 1;
constexpr int kTrayIconEntryVersion = 0x00030000;

// 隐藏的原生消息窗：只接收托盘回调与 TaskbarCreated 广播。
class TrayMessageWindow : public QWidget
{
public:
    std::function<void(int mouseMessage)> onTrayMessage;
    std::function<void()> onTaskbarCreated;
    UINT taskbarCreatedMessage = 0;

protected:
    bool nativeEvent(const QByteArray &eventType, void *message, qint64 *result) override
    {
        if (eventType == "windows_generic_MSG") {
            const MSG *msg = static_cast<const MSG *>(message);
            if (msg->message == WM_TRAY_CALLBACK) {
                if (onTrayMessage) {
                    onTrayMessage(LOWORD(msg->lParam));
                }
                *result = 0;
                return true;
            }
            if (taskbarCreatedMessage != 0 && msg->message == taskbarCreatedMessage) {
                if (onTaskbarCreated) {
                    onTaskbarCreated();
                }
                *result = 0;
                return true;
            }
        }
        return QWidget::nativeEvent(eventType, message, result);
    }
};

// 解析 ICO 字节流，选取最接近托盘小图标的图像项并创建 HICON。
HICON createIconFromIcoBytes(const QByteArray &data, int desiredWidth, int desiredHeight)
{
    if (data.size() < 6) {
        return nullptr;
    }
    const auto *bytes = reinterpret_cast<const uchar *>(data.constData());
    const ushort type = qFromLittleEndian<ushort>(bytes + 2);
    const ushort count = qFromLittleEndian<ushort>(bytes + 4);
    if (type != 1 || count == 0 || data.size() < 6 + count * 16) {
        return nullptr;
    }

    int bestOffset = -1;
    int bestSize = 0;
    int bestScore = INT_MAX;
    for (int i = 0; i < count; ++i) {
        const uchar *entry = bytes + 6 + i * 16;
        const int width = entry[0] == 0 ? 256 : entry[0];
        const quint32 size = qFromLittleEndian<quint32>(entry + 8);
        const quint32 offset = qFromLittleEndian<quint32>(entry + 12);
        const int score = qAbs(width - desiredWidth);
        if (score < bestScore) {
            bestScore = score;
            bestOffset = int(offset);
            bestSize = int(size);
        }
    }
    if (bestOffset < 0 || bestSize <= 0 || bestOffset + bestSize > data.size()) {
        return nullptr;
    }

    return CreateIconFromResourceEx(const_cast<PBYTE>(bytes + bestOffset), DWORD(bestSize), TRUE,
                                    kTrayIconEntryVersion, desiredWidth, desiredHeight,
                                    LR_DEFAULTCOLOR);
}
} // namespace

TrayIcon::TrayIcon(const QString &toolTip, QObject *parent)
    : QObject(parent)
{
    auto *msgWindow = new TrayMessageWindow;
    msgWindow->winId(); // 强制创建原生窗口句柄
    m_messageWindow = msgWindow;
    const HWND hwnd = reinterpret_cast<HWND>(msgWindow->winId());

    // 托盘图标：从 qrc 读取 .ico 字节（对应早期实现解析 pack 资源的做法）
    QFile iconFile(QStringLiteral(":/resources/icon/jiwei.ico"));
    QByteArray icoBytes;
    if (iconFile.open(QIODevice::ReadOnly)) {
        icoBytes = iconFile.readAll();
    }
    m_iconHandle = createIconFromIcoBytes(icoBytes, GetSystemMetrics(SM_CXSMICON),
                                          GetSystemMetrics(SM_CYSMICON));

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY_CALLBACK;
    nid.hIcon = static_cast<HICON>(m_iconHandle);
    const std::wstring tip = toolTip.toStdWString();
    wcsncpy_s(nid.szTip, tip.c_str(), tip.size());
    m_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;

    // 资源管理器重启后重新添加图标
    msgWindow->taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
    msgWindow->onTaskbarCreated = [this, hwnd, toolTip]() {
        if (m_added) {
            NOTIFYICONDATAW nidRemove = {};
            nidRemove.cbSize = sizeof(nidRemove);
            nidRemove.hWnd = hwnd;
            nidRemove.uID = 1;
            Shell_NotifyIconW(NIM_DELETE, &nidRemove);
            m_added = false;
        }
        NOTIFYICONDATAW nidAdd = {};
        nidAdd.cbSize = sizeof(nidAdd);
        nidAdd.hWnd = hwnd;
        nidAdd.uID = 1;
        nidAdd.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nidAdd.uCallbackMessage = WM_TRAY_CALLBACK;
        nidAdd.hIcon = static_cast<HICON>(m_iconHandle);
        const std::wstring tipText = toolTip.toStdWString();
        wcsncpy_s(nidAdd.szTip, tipText.c_str(), tipText.size());
        m_added = Shell_NotifyIconW(NIM_ADD, &nidAdd) != FALSE;
    };

    msgWindow->onTrayMessage = [this](int mouseMessage) {
        if (mouseMessage == WM_LBUTTONUP) {
            emit leftClicked();
        } else if (mouseMessage == WM_RBUTTONUP) {
            showContextMenu();
        } else if (mouseMessage == NIN_BALLOONUSERCLICK) {
            emit balloonClicked();
        }
    };
}

TrayIcon::~TrayIcon()
{
    if (m_messageWindow != nullptr) {
        const HWND hwnd = reinterpret_cast<HWND>(m_messageWindow->winId());
        if (m_added) {
            NOTIFYICONDATAW nid = {};
            nid.cbSize = sizeof(nid);
            nid.hWnd = hwnd;
            nid.uID = 1;
            Shell_NotifyIconW(NIM_DELETE, &nid);
            m_added = false;
        }
    }
    if (m_iconHandle != nullptr) {
        DestroyIcon(static_cast<HICON>(m_iconHandle));
        m_iconHandle = nullptr;
    }
    delete m_messageWindow;
    m_messageWindow = nullptr;
}

void TrayIcon::setContextMenu(QMenu *menu) { m_contextMenu = menu; }

void TrayIcon::showBalloon(const QString &title, const QString &text)
{
    if (!m_added || m_messageWindow == nullptr) {
        return;
    }
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = reinterpret_cast<HWND>(m_messageWindow->winId());
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    // 闹钟自己已经在播提示音；系统气泡再响一次会变成两层声音。
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    // Vista 以后由系统决定时长；这里只给旧版一个值。
    nid.uTimeout = 10000;
    const std::wstring wtitle = title.toStdWString();
    const std::wstring wtext = text.toStdWString();
    wcsncpy_s(nid.szInfoTitle, wtitle.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, wtext.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::debugShotContextMenu(const QString &pngFile)
{
    if (m_contextMenu == nullptr) {
        return;
    }
    // 菜单弹到光标处；弹出后立刻离屏截图（菜单本体尺寸 = sizeHint）
    QMenu *menu = m_contextMenu;
    QTimer::singleShot(0, menu, [menu, pngFile]() {
        menu->popup(QCursor::pos());
        QTimer::singleShot(300, menu, [menu, pngFile]() {
            menu->grab().save(pngFile);
            menu->close();
            QApplication::quit();
        });
    });
    menu->exec();
}

void TrayIcon::showContextMenu()
{
    if (m_contextMenu == nullptr) {
        return;
    }
    // 先激活本线程窗口，点击菜单外部时才能正常关闭
    if (m_messageWindow != nullptr) {
        SetForegroundWindow(reinterpret_cast<HWND>(m_messageWindow->winId()));
    }
    m_contextMenu->exec(QCursor::pos());
}
