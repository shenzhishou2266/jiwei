#include "pages/SettingsPage.h"
#include "pages/StatsPage.h"
#include "probes/ProbeScreen.h"

#include "windows/BoardWindow.h"  // 连拍时优先量可见的分析板
#include "MainWindow.h"           // 没有详情/板窗时量主窗口
#include "pages/goals_dialogs.h"  // GoalDetailDialog

#include <QApplication>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMetaObject>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <QWidget>

namespace jiwei
{
namespace probes
{
namespace screen
{
namespace
{

/// 一帧的平均亮度（qGray，抽样步长 2/4 像素，够用且快）。
int meanLuma(const QImage &image, const QRect &rect)
{
    const QRect area = rect.intersected(image.rect());
    if (area.isEmpty()) {
        return -1;
    }
    long long sum = 0;
    long long count = 0;
    for (int y = area.top(); y <= area.bottom(); y += 2) {
        for (int x = area.left(); x <= area.right(); x += 4) {
            sum += qGray(image.pixel(x, y));
            ++count;
        }
    }
    return count > 0 ? int(sum / count) : -1;
}

} // namespace

QString repeatFileName(const QString &base, int index)
{
    const int dot = base.lastIndexOf(QLatin1Char('.'));
    const int slash = base.lastIndexOf(QLatin1Char('/'));
    if (dot <= slash) {
        return QStringLiteral("%1.%2").arg(base).arg(index);
    }
    return QStringLiteral("%1.%2%3").arg(base.left(dot)).arg(index).arg(base.mid(dot));
}

void grabPageContent(MainWindow &window, const QString &pageName, const QString &target)
{
    if (pageName == QStringLiteral("settings")) {
        if (SettingsPage *settings = window.findChild<SettingsPage *>()) {
            settings->grabFull().save(target);
        }
    } else if (pageName == QStringLiteral("stats")) {
        if (StatsPage *stats = window.findChild<StatsPage *>()) {
            stats->grabFull().save(target);
        }
    } else if (pageName == QStringLiteral("goals")) {
        // 目标页（showPage 是私有槽，走元对象调用；页面顺序见 buildPages）
        QMetaObject::invokeMethod(&window, "showPage", Q_ARG(int, 2));
        window.grab().save(target);
    } else {
        // 首页（番茄钟/计时器）等内容固定在窗口内：直接抓主窗口
        window.grab().save(target);
    }
}

void startFlashBurst(const QString &report, int frameCount, int intervalMs)
{
    auto *frames = new QStringList;
    auto *timer = new QTimer(QApplication::instance());
    timer->setInterval(intervalMs);
    QObject::connect(timer, &QTimer::timeout, QApplication::instance(),
                     [frames, report, timer, frameCount, intervalMs]() {
                         QScreen *screen = QGuiApplication::primaryScreen();
                         const QImage full = screen->grabWindow(0).toImage();
                         const int index = frames->size();
                         // 详情对话框优先；没有就量主窗口（启动阶段只有主窗口）
                         QWidget *target = nullptr;
                         QString targetName = QStringLiteral("none");
                         for (QWidget *top : QApplication::topLevelWidgets()) {
                             if (auto *d = qobject_cast<jiwei::GoalDetailDialog *>(top);
                                 d != nullptr && d->isVisible()) {
                                 target = d;
                                 targetName = QStringLiteral("dialog");
                                 break;
                             }
                         }
                         if (target == nullptr) {
                             for (QWidget *top : QApplication::topLevelWidgets()) {
                                 if (auto *b = qobject_cast<jiwei::BoardWindow *>(top);
                                     b != nullptr && b->isVisible()) {
                                     target = b;
                                     targetName = QStringLiteral("board");
                                     break;
                                 }
                             }
                         }
                         if (target == nullptr) {
                             for (QWidget *top : QApplication::topLevelWidgets()) {
                                 if (auto *m = qobject_cast<jiwei::MainWindow *>(top);
                                     m != nullptr && m->isVisible()) {
                                     target = m;
                                     targetName = QStringLiteral("main");
                                     break;
                                 }
                             }
                         }
                         if (target == nullptr) {
                             *frames << QStringLiteral("f%1 t=%2ms screen=%3")
                                            .arg(index)
                                            .arg(index * intervalMs)
                                            .arg(meanLuma(full, full.rect()));
                         } else {
                             const qreal dpr =
                                 full.width() > 0
                                     ? qreal(full.width()) / qreal(screen->geometry().width())
                                     : 1.0;
                             const QRect rect = target->frameGeometry();
                             const QRect deviceRect(int(rect.x() * dpr), int(rect.y() * dpr),
                                                    int(rect.width() * dpr),
                                                    int(rect.height() * dpr));
                             const QImage image = full.copy(deviceRect);
                             const int barBottom = qMin(image.height(), int(32 * dpr));
                             const QRgb center = image.pixel(image.width() / 2, image.height() / 2);
                             *frames << QStringLiteral(
                                            "f%1 t=%2ms %3 titlebar=%4 client=%5 center=%6,%7,%8")
                                            .arg(index)
                                            .arg(index * intervalMs)
                                            .arg(targetName)
                                            .arg(meanLuma(image, QRect(0, 0, image.width(), barBottom)))
                                            .arg(meanLuma(image, QRect(0, barBottom, image.width(),
                                                                       image.height() - barBottom)))
                                            .arg(qRed(center))
                                            .arg(qGreen(center))
                                            .arg(qBlue(center));
                             // 上屏头几帧的窗口特写留档：白闪/白边一眼可见
                             if (index < 8) {
                                 image.save(QStringLiteral("%1-f%2-%3.png")
                                                .arg(report, QString::number(index), targetName));
                             }
                         }
                         if (index < 8) {
                             full.save(QStringLiteral("%1-f%2-screen.png").arg(report).arg(index));
                         }
                         if (index + 1 >= frameCount) {
                             timer->stop();
                             QFile out(report);
                             if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                                 out.write(frames->join(QLatin1Char('\n')).toUtf8());
                                 out.write("\n");
                             }
                             QCoreApplication::exit(0);
                         }
                     });
    timer->start();
}

} // namespace screen
} // namespace probes
} // namespace jiwei
