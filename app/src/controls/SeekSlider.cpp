#include "controls/SeekSlider.h"

#include <QFontMetrics>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionSlider>

namespace jiwei
{

// ---------------------------------------------------------------- 轨道（下半条带）

SeekSliderTrack::SeekSliderTrack(QWidget *parent) : QSlider(Qt::Horizontal, parent)
{
    setCursor(Qt::PointingHandCursor);
    setStyleSheet(seek_slider::styleSheet());
    // 键盘定位：QSlider 的按键会让滑块动，但它**不在拖动中**，所以不能按拖动那条判据来
    // ——这里直接照着"松手"处理，于是方向键/PageUp/滚轮与鼠标走同一条定位语义。
    connect(this, &QAbstractSlider::actionTriggered, this, [this](int action) {
        if (m_dragging) {
            return; // 鼠标那边走 mouseRelease
        }
        switch (action) {
        case QAbstractSlider::SliderSingleStepAdd:
        case QAbstractSlider::SliderSingleStepSub:
        case QAbstractSlider::SliderPageStepAdd:
        case QAbstractSlider::SliderPageStepSub:
        case QAbstractSlider::SliderMove:
        case QAbstractSlider::SliderToMinimum:
        case QAbstractSlider::SliderToMaximum:
            if (onSeek) {
                onSeek(sliderPosition());
            }
            break;
        default:
            break;
        }
    });
    Theme::onThemeChanged(this, [this]() { setStyleSheet(seek_slider::styleSheet()); });
}

int SeekSliderTrack::valueAtX(int x) const
{
    QStyleOptionSlider option;
    initStyleOption(&option);
    const QRect groove = style()->subControlRect(QStyle::CC_Slider, &option,
                                                 QStyle::SC_SliderGroove, this);
    const int handle = style()->pixelMetric(QStyle::PM_SliderLength, &option, this);
    return seek_slider::positionForX(x, groove, handle, minimum(), maximum());
}

void SeekSliderTrack::applyDrag(int x)
{
    m_dragging = true;
    // 滑块跟手摆到那一点；`setSliderDown(true)` 让外面知道"用户正按着"（模型的位置回写
    // 因此不会把滑块拽回去——与视频窗 `isSliderDown()` 那条判据同一件事）。
    setSliderDown(true);
    setValue(valueAtX(x));
    // 手指在哪儿，读数就在哪儿：按下与拖动也算"悬停位置"（否则点一下之后读数不出现）
    if (onHover) {
        onHover(x, true);
    }
    if (onPreview) {
        onPreview(value());
    }
}

void SeekSliderTrack::finishDrag()
{
    if (!m_dragging) {
        return;
    }
    m_dragging = false;
    setSliderDown(false);
    if (onSeek) {
        onSeek(value()); // 点一下 = 按下即松手，走同一条
    }
}

void SeekSliderTrack::debugClickAt(int x)
{
    applyDrag(x);
    finishDrag();
}

void SeekSliderTrack::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || maximum() <= minimum()) {
        QSlider::mousePressEvent(event); // 时长还没量出来：不装作能定位
        return;
    }
    applyDrag(event->position().toPoint().x());
    event->accept();
}

void SeekSliderTrack::mouseMoveEvent(QMouseEvent *event)
{
    const int x = event->position().toPoint().x();
    if (onHover) {
        onHover(x, true);
    }
    if (m_dragging) {
        applyDrag(x);
        event->accept();
        return;
    }
    QSlider::mouseMoveEvent(event);
}

void SeekSliderTrack::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging) {
        setValue(valueAtX(event->position().toPoint().x()));
        finishDrag();
        event->accept();
        return;
    }
    QSlider::mouseReleaseEvent(event);
}

void SeekSliderTrack::leaveEvent(QEvent *event)
{
    if (onHover) {
        onHover(0, false);
    }
    QSlider::leaveEvent(event);
}

// ---------------------------------------------------------------- 本体（读数带 + 轨道带）

void SeekSlider::syncTrackGeometry()
{
    // 轨道在本体里**居中**（见文件头：偏底部那一次被用户点名过），读数气泡画在它上方那条留白里
    m_track->setGeometry(0, trackTop(), width(), seek_slider::kTrackHeight);
}

SeekSlider::SeekSlider(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("jiweiSeekSlider"));
    setFixedHeight(seek_slider::kCompactHeight);
    m_track = new SeekSliderTrack(this);
    m_track->setRange(0, 0);
    syncTrackGeometry();
    // 悬停时要收得到移动（没按键也要）：轨道那半条 + 本体这半条都算
    setMouseTracking(true);
    m_track->setMouseTracking(true);

    m_track->onPreview = [this](int value) {
        emit previewed(value);
        emit hovered(value); // 按下/拖动也算"悬停到这一点"（气泡或标签要跟着走）
        update();
    };
    m_track->onSeek = [this](int value) { emit seekRequested(value); };
    m_track->onHover = [this](int x, bool inside) {
        m_hoverX = inside ? x : -1;
        if (inside) {
            emit hovered(valueAtX(x));
        } else if (!m_track->isSliderDown()) {
            emit hovered(-1);
        }
        update();
    };
}

int SeekSlider::valueAtX(int x)
{
    // 尺寸变化事件可能还没到（控件还没被布局过：测试与探针会碰到），按需对齐一次再算
    if (m_track->width() != width()) {
        syncTrackGeometry();
    }
    // 轨道与本体的 x 是同一列（轨道横跨整宽），所以直接借轨道那一条口径
    return m_track->valueAtX(x);
}

QString SeekSlider::readoutTextFor(int value) const
{
    if (!m_formatter) {
        return QString();
    }
    return m_formatter(qint64(value));
}

void SeekSlider::mouseMoveEvent(QMouseEvent *event)
{
    // 鼠标在本体上半条（读数那条留白）时也出读数：那一条也是这颗控件的地盘
    m_hoverX = event->position().toPoint().x();
    emit hovered(valueAtX(m_hoverX));
    update();
    QWidget::mouseMoveEvent(event);
}

void SeekSlider::leaveEvent(QEvent *event)
{
    // 拖动中不清：那一下鼠标常常滑出控件，读数该跟着手
    if (!m_track->isSliderDown()) {
        m_hoverX = -1;
        emit hovered(-1);
        update();
    }
    QWidget::leaveEvent(event);
}

void SeekSlider::resizeEvent(QResizeEvent *event)
{
    syncTrackGeometry();
    QWidget::resizeEvent(event);
}

void SeekSlider::paintEvent(QPaintEvent *)
{
    if (!readoutVisible()) {
        return;
    }
    const QString text = readoutTextFor(valueAtX(m_hoverX));
    if (text.isEmpty()) {
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font();
    font.setPixelSize(10);
    painter.setFont(font);

    const QFontMetrics metrics(font);
    const int textWidth = metrics.horizontalAdvance(text);
    const int pillWidth = qMin(width(), textWidth + 10);
    const int left = qBound(0, m_hoverX - pillWidth / 2, qMax(0, width() - pillWidth));
    // 气泡紧贴"轨道上方那条留白"的下沿：与滑块之间留着 `kReadoutGap`（≥4px），
    // 而轨道在本体里居中——两件事因此同时成立（居中 + 不贴）。
    const QRectF pill(left, trackTop() - seek_slider::kReadoutGap - seek_slider::kReadoutHeight,
                      pillWidth, seek_slider::kReadoutHeight);

    // 底色用卡片色、描边用边框色：两颗滑块所在的两处底色不同（视频控件条 / 卡片上的行），
    // 而这两样在两张主题下都读得清——与 `MenuPanel` 那类浮层同一条取色口径。
    painter.setPen(QPen(Theme::color(ThemeColor::BorderColor), 1));
    painter.setBrush(Theme::color(ThemeColor::CardBackground));
    painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
    painter.setPen(Theme::color(ThemeColor::TextPrimary));
    painter.drawText(pill, Qt::AlignCenter, text);
}

} // namespace jiwei
