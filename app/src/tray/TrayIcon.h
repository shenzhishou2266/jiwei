// 纯 Win32 托盘图标。
// Shell_NotifyIconW + 隐藏消息窗；从 qrc 中的 .ico 字节解析 HICON，不经 GDI+ 文件路径。
#pragma once

#include <QObject>

class QMenu;

class TrayIcon : public QObject
{
    Q_OBJECT

public:
    /// 从 qrc 内置图标创建托盘；toolTip 为悬停提示。
    explicit TrayIcon(const QString &toolTip, QObject *parent = nullptr);
    ~TrayIcon() override;

    /// 右键菜单（菜单生命周期由调用方管理）。
    void setContextMenu(QMenu *menu);

    /// 系统托盘气泡（ADR-0154）：标题 / 正文由 `AlarmBalloonText` 派生；静音，
    /// 声音由闹钟自己的提示音负责。托盘不在时不做事。
    void showBalloon(const QString &title, const QString &text);

    /// 调试（--tray-menu-shot <png>）：弹出托盘右键菜单并离屏截图
    /// （核对菜单在明暗两套主题下的样子；菜单弹到光标处，截图即菜单本体）。
    void debugShotContextMenu(const QString &pngFile);

    /// Shell_NotifyIconW 是否真的加上了（自启会话据此决定要不要回退显示主窗）。
    bool isActive() const { return m_added; }

signals:
    /// 托盘图标左键单击。
    void leftClicked();
    /// 用户点了托盘气泡本体（NIN_BALLOONUSERCLICK）；点关闭 / 等它自己消失不算。
    void balloonClicked();

private:
    void showContextMenu();

    QWidget *m_messageWindow = nullptr;
    QMenu *m_contextMenu = nullptr;
    void *m_iconHandle = nullptr;
    bool m_added = false;
};
