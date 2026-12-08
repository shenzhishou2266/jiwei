// 两扇"从时间线点开的小窗"（图片查看 / 视频播放）换主题时**当场**跟着变。
//
// 这两扇窗都是 `new XWindow(owner)` 建出来的：它们自己设了 `Qt::Window`，因此是顶层窗口；
// 且从"关打开页不关查看器"起**都不再留在 owner 的控件树里**（owner 只作居中参考）。
// `Theme::apply()` 按"顶层窗口 + 各自的孩子"重染样式表时，带父窗的窗口会被走到两遍——
// 第二遍拿第一遍换好的新色当旧色再换一次，于是暗色下控件条变成浅灰
// （`#ffffff → #1c1c1e → #f3f4f6`，因为浅色的 heatmapCell 正好是 `#1c1c1e`）。
// 同一批窗口原先还有另一处："图片上下的留白"是 `QGraphicsView` 打开时取下来的一支刷子，
// 重染样式表不会碰它，换主题后那片留白停在旧色上。
//
// 同一扇播放窗另有一条全屏契约（也在本文件里钉住）：进全屏后控件条**浮在画面上**、
// 视频区就是整屏（画面相对整屏按比例居中，不会因为底部留出一行而偏上）；无操作 2.8 秒
// 或鼠标离开控件条就收起，指针一动再亮回来；退出全屏回到"底部占一行"。
//
// 判据是**真的画出来的像素**（`grab()` 走一遍绘制），不是样式表字符串：颜色错了不会报错。
#include "theme/Theme.h"
#include "windows/ImageViewerWindow.h"
#include "windows/VideoPlayerWindow.h"

#include <QCursor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVideoWidget>
#include <QtTest>

#include <memory>

using namespace jiwei;

namespace
{

QColor pixelAt(QWidget &window, int logicalX, int logicalY)
{
    const QImage shot = window.grab().toImage();
    const double dpr = window.width() > 0 ? double(shot.width()) / window.width() : 1.0;
    return shot.pixelColor(qRound(logicalX * dpr), qRound(logicalY * dpr));
}

} // namespace

class ThemeWindowsTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_originalDark = Theme::isDark();
        Theme::apply(false);
    }

    void cleanupTestCase() { Theme::apply(m_originalDark); }

    // 控件条（图片下方）的底色跟着当前主题走。
    void imageViewerChromeFollowsTheme()
    {
        QWidget owner;
        owner.resize(300, 200);
        owner.show();
        QVERIFY(QTest::qWaitForWindowExposed(&owner));
        const std::unique_ptr<ImageViewerWindow> viewer = makeViewer(owner);
        QVERIFY(viewer != nullptr);

        const auto check = [&viewer]() {
            const QColor card = Theme::color(ThemeColor::CardBackground);
            // 控件条左下是 16px 的内边距：不在任何子控件上，读到的是控件条自己的底色。
            QCOMPARE(pixelAt(*viewer, 3, viewer->height() - 3), card);
            QCOMPARE(pixelAt(*viewer, viewer->width() / 2, viewer->height() - 3), card);
        };
        // "复制"是彩色底 + 白字：换主题后文字**仍然是白的**（浅色的 cardBackground 也是
        // #ffffff，参与重染就会被换成暗色，变成深字压深蓝底）。
        const auto checkWhiteText = [&viewer]() {
            QPushButton *copyButton = nullptr;
            for (QPushButton *button : viewer->findChildren<QPushButton *>()) {
                if (button->text() == QStringLiteral("复制")) {
                    copyButton = button;
                    break;
                }
            }
            QVERIFY(copyButton != nullptr);
            const QImage shot = viewer->grab().toImage();
            const double dpr = double(shot.width()) / viewer->width();
            const QPoint origin = copyButton->mapTo(viewer.get(), QPoint(0, 0));
            int white = 0;
            for (int x = 0; x < copyButton->width(); ++x) {
                for (int y = 0; y < copyButton->height(); ++y) {
                    const QColor c = shot.pixelColor(qRound((origin.x() + x) * dpr),
                                                     qRound((origin.y() + y) * dpr));
                    if (c.red() > 235 && c.green() > 235 && c.blue() > 235) {
                        ++white;
                    }
                }
            }
            QVERIFY2(white > 20, qPrintable(QStringLiteral("白色文字像素只有 %1").arg(white)));
        };

        Theme::apply(false);
        QTest::qWait(50);
        check();
        checkWhiteText();
        Theme::apply(true);
        QTest::qWait(50);
        check();
        checkWhiteText();
        Theme::apply(false);
        QTest::qWait(50);
        check();
        checkWhiteText();
    }

    // 图片区上下的留白（`QGraphicsView` 的底色）也是当前主题的页面底色。
    void imageViewerLetterboxFollowsTheme()
    {
        QWidget owner;
        owner.resize(300, 200);
        owner.show();
        QVERIFY(QTest::qWaitForWindowExposed(&owner));
        const std::unique_ptr<ImageViewerWindow> viewer = makeViewer(owner);
        QVERIFY(viewer != nullptr);

        const auto check = [&viewer]() {
            // 图片区是第 0 行（控件条在下面）；宽图居中后上下各留一片，y=5 一定在留白里。
            QCOMPARE(pixelAt(*viewer, 5, 5), Theme::color(ThemeColor::Background));
        };

        Theme::apply(false);
        QTest::qWait(50);
        check();
        Theme::apply(true);
        QTest::qWait(50);
        check();
        Theme::apply(false);
        QTest::qWait(50);
        check();
    }

    // 打开它的页面（时间线 / 快速记录 / 板窗）先关掉，查看窗不跟着消失：
    // 它只认自己的 ✕ 和应用退出（用户报的"关时间线，图片查看器也被关掉"）。
    void imageViewerOutlivesItsOwner()
    {
        auto owner = std::make_unique<QWidget>();
        owner->resize(300, 200);
        owner->show();
        QVERIFY(QTest::qWaitForWindowExposed(owner.get()));
        const std::unique_ptr<ImageViewerWindow> viewer = makeViewer(*owner);
        QVERIFY(viewer != nullptr);

        const QPointer<ImageViewerWindow> guard(viewer.get());
        owner.reset(); // 关掉并销毁打开它的那一扇窗
        QCoreApplication::processEvents();
        QVERIFY(!guard.isNull());
        QVERIFY(guard->isVisible());
    }

    // 候选 08：解码还在工作线程上就关窗，结果不能回填到已析构的窗口。
    void imageViewerCloseWhileDecodingIsSafe()
    {
        const QString path = QDir::tempPath() + QStringLiteral("/jiwei-viewer-cancel.png");
        QImage big(6000, 4000, QImage::Format_RGB32);
        big.fill(QColor(0x40, 0x80, 0xC0));
        QVERIFY(big.save(path, "PNG"));

        auto *viewer = new ImageViewerWindow(path, QStringLiteral("."), QString(), nullptr);
        viewer->setAttribute(Qt::WA_DeleteOnClose);
        const QPointer<ImageViewerWindow> guard(viewer);
        viewer->show();
        // 窗口先上屏；24MP 的解码这时还在工作线程上。
        QVERIFY(viewer->isVisible());
        QVERIFY(viewer->openVisibleUs() >= 0);
        viewer->close(); // 不等解码
        QTRY_VERIFY_WITH_TIMEOUT(guard.isNull(), 3000);
        // 给工作线程足够时间把解码跑完：它只应丢掉结果，不再碰任何控件。
        QTest::qWait(500);
        QVERIFY(guard.isNull());
        QFile::remove(path);
    }

    // 与图片查看窗同一条：关掉打开它的时间线/板窗，播放窗继续开着。
    void videoPlayerOutlivesItsOwner()
    {
        auto owner = std::make_unique<QWidget>();
        owner->resize(300, 200);
        owner->show();
        QVERIFY(QTest::qWaitForWindowExposed(owner.get()));

        media_playback::MediaPlayback playback;
        const std::unique_ptr<VideoPlayerWindow> player = std::make_unique<VideoPlayerWindow>(
            QStringLiteral("this-file-does-not-exist.mp4"), owner.get(), &playback);
        player->show();
        QVERIFY(QTest::qWaitForWindowExposed(player.get()));

        const QPointer<VideoPlayerWindow> guard(player.get());
        owner.reset();
        QCoreApplication::processEvents();
        QVERIFY(!guard.isNull());
        QVERIFY(guard->isVisible());
    }

    // 播放窗下方控件条的底色跟着当前主题走（视频区本身是固定黑，不参与）。
    void videoPlayerControlBarFollowsTheme()
    {
        QWidget owner;
        owner.resize(300, 200);
        owner.show();
        QVERIFY(QTest::qWaitForWindowExposed(&owner));

        media_playback::MediaPlayback playback;
        VideoPlayerWindow player{QStringLiteral("this-file-does-not-exist.mp4"), &owner, &playback};
        player.show();
        QVERIFY(QTest::qWaitForWindowExposed(&player));
        QTest::qWait(100);

        const auto check = [&player]() {
            // 控件条左下的 10px 内边距：不在任何子控件上，读到的就是控件条自己的底色。
            QCOMPARE(pixelAt(player, 3, player.height() - 3),
                     Theme::color(ThemeColor::CardBackground));
        };

        Theme::apply(false);
        QTest::qWait(50);
        check();
        Theme::apply(true);
        QTest::qWait(50);
        check();
        Theme::apply(false);
        QTest::qWait(50);
        check();
    }

    // 全屏：控件条无操作后收起、鼠标一动亮回来；退出全屏必须一直留着。
    void videoFullscreenAutoHidesControls()
    {
        QWidget owner;
        owner.resize(300, 200);
        owner.show();
        QVERIFY(QTest::qWaitForWindowExposed(&owner));

        media_playback::MediaPlayback playback;
        VideoPlayerWindow player{QStringLiteral("this-file-does-not-exist.mp4"), &owner, &playback};
        player.show();
        QVERIFY(QTest::qWaitForWindowExposed(&player));

        auto *bar = player.findChild<QWidget *>(QStringLiteral("videoControlBar"));
        auto *timer = player.findChild<QTimer *>(QStringLiteral("videoControlsTimer"));
        auto *video = player.findChild<QVideoWidget *>();
        QVERIFY(bar != nullptr);
        QVERIFY(timer != nullptr);
        QVERIFY(video != nullptr);
        timer->setInterval(500); // 测试里不真等 2.8 秒

        player.debugToggleFullscreen();
        // 点击的同一拍控件条必须还在（随后才按无操作计时收起）
        QVERIFY(bar->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(player.isFullScreen(), 3000);
        // 全屏时控件条浮在画面上：视频区就是整屏（画面按比例相对整屏居中，不会上偏）
        QTRY_COMPARE_WITH_TIMEOUT(video->height(), player.height(), 2000);
        // 全屏里没有任何操作 → 收起（视频区因此铺满整屏）
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 3000);
        QCOMPARE(video->height(), player.height());

        // 鼠标一动 → 亮回来，并重新开始计时（走真实指针；视频画面由原生子窗承载，
        // 实际运行时靠"指针位置变了"这条轮询兜底）
        const QPoint center(player.width() / 2, player.height() / 2);
        QCursor::setPos(player.mapToGlobal(QPoint(20, 20)));
        QTest::qWait(150);
        QCursor::setPos(player.mapToGlobal(center));
        QTRY_VERIFY_WITH_TIMEOUT(bar->isVisible(), 3000);

        // 退出全屏：控件条必须一直在（不能把操作入口也一起收掉），并回到"底部占一行"
        player.debugToggleFullscreen();
        QTRY_VERIFY_WITH_TIMEOUT(!player.isFullScreen(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(bar->isVisible(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(video->height(), player.height() - 68, 2000);
        QTest::qWait(400);
        QVERIFY(bar->isVisible());
    }

private:
    /// 以 owner 为打开来源建一扇图片查看窗（与"从时间线点开图片"同一条路径），并等它上屏。
    /// owner 只用于居中，查看窗不归它所有。
    std::unique_ptr<ImageViewerWindow> makeViewer(QWidget &owner)
    {
        // 宽图：按窗口宽度适配后，上下各留下一片背景（正是用户说的"图片上方和下方区域"）。
        QImage wide(1600, 200, QImage::Format_ARGB32);
        wide.fill(QColor(0x93, 0xC5, 0xFD));
        auto viewer = std::make_unique<ImageViewerWindow>(wide, QStringLiteral("."), QString(),
                                                          &owner);
        viewer->show();
        if (!QTest::qWaitForWindowExposed(viewer.get())) {
            return nullptr;
        }
        QTest::qWait(100);
        return viewer;
    }

    bool m_originalDark = false;
};

QTEST_MAIN(ThemeWindowsTest)
#include "ThemeWindowsTest.moc"
