// 换主题"每个已上屏控件都重画一次"的契约。
//
// 自绘控件的颜色是在 `paintEvent` 里现取的，所以换主题只需要
// 重绘、不需要重建控件。但 Qt 只换窗口调色板，不保证每个子控件都收到重绘：带
// `WA_OpaquePaintEvent` 的控件（时间线/目标页的 `ScrollSurface`、报表窗的图表区这类）
// 会停在旧像素上——实测是"时间线窗中间那片底色不变，滚动一下才逐步更新"。
//
// 这一条钉住 `Theme::apply()` 的那次统一重绘。判据只能是**真的画了一帧**：样式表替换与
// 调色板变化都不会报错，颜色错了也不会有人知道。
#include "theme/Theme.h"

#include <QPainter>
#include <QPaintEvent>
#include <QtTest>

using namespace jiwei;

namespace
{

/// 模拟"自己画整块不透明底色、颜色现取主题"的控件（与 `controls/ScrollSurface.h` 同形）。
class PaintedSurface : public QWidget
{
public:
    explicit PaintedSurface(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_OpaquePaintEvent, true);
    }

    int paints = 0;

protected:
    void paintEvent(QPaintEvent *) override
    {
        ++paints;
        QPainter painter(this);
        painter.fillRect(rect(), Theme::color(ThemeColor::Background));
    }
};

} // namespace

class ThemeRepaintTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 先落到一个确定的状态：下面每条都从浅色出发切到深色（切换方向不影响判据）
        m_originalDark = Theme::isDark();
        Theme::apply(false);
    }

    void cleanupTestCase() { Theme::apply(m_originalDark); }

    void visibleOpaqueChildrenAreRepaintedOnThemeChange()
    {
        QWidget window;
        window.resize(200, 140);
        auto *surface = new PaintedSurface(&window);
        surface->setGeometry(10, 10, 180, 120);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // 第一次上屏已经画过；从这里开始数"换主题之后"的那一帧
        QTest::qWait(100);
        surface->paints = 0;

        Theme::apply(true);

        // update() 是排队：给事件循环一拍把它画出来
        QTRY_VERIFY_WITH_TIMEOUT(surface->paints > 0, 2000);
    }

private:
    bool m_originalDark = false;
};

QTEST_MAIN(ThemeRepaintTest)
#include "ThemeRepaintTest.moc"
