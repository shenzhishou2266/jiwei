// 语音附件的**内联播放条**（票 10 / 规格第 14 条）：`[▶/⏸] [0:03 / 1:05] [可定位进度]`。
//
// 需求那一格原话：语音是"内联播放条：播放/暂停 + **可拖的进度** + 时长"，而且"**同一时间只有一条
// 在响**——点另一条时前一条自动停"。票里另加一条硬约束："'当前在响的是谁'要收在**一处**，
// 不许散在各个行控件里（卡片会被复用、被退役，散着必出问题）"。
//
// **按钮上是图标、不是字**（后来的形态修正）：`[播放/暂停]` 那对汉字与 14px 的图标挤在同一颗
// 26 高的按钮里会互相压住；现在画的是 ▶ / ⏸，中文退到提示与无障碍名里（探针按稳定图标名断言）。
// **进度条与视频播放窗是同一颗控件**（`controls/SeekSlider.h`）：拖、点一下跳过去、悬停读时间
// 三件事都在那里，这一行只把两个信号接到模型上。**读数画在时间标签里**（不是气泡）：
// 这一行只有 28 高，本体里放不下气泡，而它本来就有一颗常驻的时间标签。
// **正在响的那一条不换底色、也没有左侧色条**（用户点名的第三版）："在放哪一条"由那颗按钮的
// 图标（▶ / ⏸）表达，行本身的底色与别条一样。
//
// **几何、悬停底、右键菜单开合与两件共同动作**（复制路径 / 打开所在目录）来自**共用的行底盘**
// （`controls/AttachmentRowChassis.h`，架构审查候选 4）：两种附件行在同一张卡片上必须一样高、
// 一样的行距，而那一条此前只写在两处注释里——现在两边读同一处常量、走同一支实现。
//
// 所以这一行**不持有播放状态、也不持有播放器**：它只拿一个**身份**（`id` = 那一段语音在磁盘上的
// 绝对位置，也就是"这一条语音"的稳定身份）与一个**应用级** `MediaPlayback` 模型，
// 把模型报的状态画出来（`media_playback::presentationFor`）、把点击与拖动报回去。
// 于是：卡片被复用、被退役、列表整批重建，播放都不会中断——状态根本不在控件里。
//
// **为什么 id 用绝对位置**：行的身份（`timelineRowKey`）里附件本来就是按路径算的，语音的自产
// 路径（`recordings/<id>.m4a`）在数据目录里唯一；把它解析成绝对位置再当 id，探针与端到端脚本
// 就能直接拿磁盘上的那个路径去断言"在响的是哪一条"（而不用去猜界面上的第几行）。
//
// **探针可读性**：这类控件带 Q_OBJECT（探针要按类型找到它，与 `AttachmentFileRow` 同一条理由），
// 屏幕上的字（时间标签）与图标名（`icon=play|pause`，从呈现口径算）读控件本身（对象名
// `jiweiVoicePlayButton` / `jiweiVoiceTimeLabel`），播放状态读模型（`MediaPlayback::currentId()`）
// ——控件属性里不另抄一份会漂的副本。
#pragma once

#include "controls/AttachmentActionsMenu.h" // 右键菜单的"表 → 控件"那一小段（与附件行共用）
#include "controls/AttachmentRowChassis.h" // 两类附件行共用的一条底盘（候选 4）
#include "controls/HoverEffects.h"
#include "controls/MenuPanel.h"        // 右键菜单（与附件行同一套外观）
#include "controls/SeekSlider.h"       // 可定位进度条（与视频播放窗**同一颗**）
#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "theme/Theme.h"
#include "windows/MediaFacts.h" // 时长读容器头（不装载解码器）
#include "windows/MediaFactsMemo.h" // 容器头的会话内备忘（与播放模型命中同一份，候选 4）
#include "windows/MediaPlayback.h"
#include "windows/MissingAttachment.h" // 右键动作表（与"其它文件"那一行同一张）

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QStyle>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace voice_player_row
{

// 一行的版式来自**共用的行底盘**（`controls/AttachmentRowChassis.h`）：本体 36 高、行距 8、
// 左右内缩 8——与"其它文件"那一行逐字相同是**结构性事实**（两边读同一处常量），不是靠注释
// 自觉。这里只留这条播放条自己的：26x26 的方形圆角图标按钮（它以前是 52x26 的"图标 +
// 播放/暂停两个字"，52 与 26 都是为那两个汉字算的；文字退场之后就该是 26 见方——留一个
// 52 宽的空盒子只会让人以为那里还有字）、14px 的图标与 84 宽的时间标签。
constexpr int kButtonWidth = 26;
constexpr int kButtonHeight = 26;
constexpr int kIconSize = 14;
constexpr int kTimeLabelWidth = 84;

} // namespace voice_player_row

/// 语音附件那一行（见文件头）。`id` = 这一条语音的稳定身份；`path` = 磁盘上的真实位置。
class VoicePlayerRow : public QWidget
{
    Q_OBJECT

public:
    /// `path` = 这一段语音在磁盘上的**绝对位置**，它同时是这一条的身份（`voiceId()`）：
    /// 构造参数里**不重复收一个 id**——"身份 = 这段音频的绝对位置"这件事因此只有一个写法，
    /// 不会出现"传进去的 id 与 path 不是同一个东西"。
    ///
    /// `mediaFacts`（候选 4）是**容器头的会话内备忘**：时长问它、**不再自己 probe**——
    /// 于是这一段音频在建行那一次与点播放那一次（`MediaPlayback::resetFor`）命中同一份。
    /// 为空 = 退回"每次都读一遍"（没有备忘的场合）。
    ///
    /// `owner` 是**起播的那扇窗**（决定票 07）的稳定 token；播放模型记下它，关窗才停。
    explicit VoicePlayerRow(const QString &path, media_playback::MediaPlayback *playback,
                            media_playback::MediaPlaybackOwner *owner,
                            media_facts::MediaFactsMemo *mediaFacts = nullptr,
                            QWidget *parent = nullptr)
        : QWidget(parent), m_id(path), m_path(path), m_playback(playback), m_owner(owner)
    {
        setObjectName(QStringLiteral("jiweiVoicePlayerRow"));
        setFixedHeight(attachment_row_chassis::kRowHeight + attachment_row_chassis::kRowGap);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setToolTip(path);
        // 时长**挂上就量**（读容器头，不装载解码器，见 `windows/MediaFacts.h`）：
        // 播放器只装着一条，不问文件的话其余每一行都会写着 `--:--`。这一问走**备忘**
        // （见 `windows/MediaFactsMemo.h`）：卡片重建、点播放都不再把它读第二遍。
        m_fileDuration = mediaFacts != nullptr ? mediaFacts->durationMs(path)
                                               : media_facts::probeDurationMs(path);

        auto *layout = new QHBoxLayout(this);
        // 下边距就是行距：内容因此**垂直居中在本体那 36 里**（与 `AttachmentFileRow` 同一条）
        layout->setContentsMargins(attachment_row_chassis::kPaddingX, 0,
                                   attachment_row_chassis::kPaddingX,
                                   attachment_row_chassis::kRowGap);
        layout->setSpacing(8);

        m_button = new HoverScaleButton(this);
        m_button->setObjectName(QStringLiteral("jiweiVoicePlayButton"));
        m_button->setFixedSize(voice_player_row::kButtonWidth, voice_player_row::kButtonHeight);
        m_button->setIconSize(QSize(voice_player_row::kIconSize, voice_player_row::kIconSize));
        m_button->setCursor(Qt::PointingHandCursor);
        layout->addWidget(m_button);

        m_timeLabel = new QLabel(this);
        m_timeLabel->setObjectName(QStringLiteral("jiweiVoiceTimeLabel"));
        m_timeLabel->setFixedWidth(voice_player_row::kTimeLabelWidth);
        m_timeLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px; background: transparent; border: none;")
                .arg(Theme::current().textSecondary.name()));
        layout->addWidget(m_timeLabel);

        m_progress = new SeekSlider(this);
        m_progress->setObjectName(QStringLiteral("jiweiVoiceProgress"));
        m_progress->setPageStep(5000);
        // 读数文案与这一行的时间标签**同一份口径**（`positionText` 的右半边）：
        // 悬停读数只写"那一点对应的时间"，不写"/ 总长"——那是标签那一栏的事。
        m_progress->setTimeFormatter([](qint64 ms) { return formatMediaTime(ms); });
        layout->addWidget(m_progress, 1);

        connect(m_button, &QPushButton::clicked, this, [this]() { toggleFromUi(); });
        // 进度：**拖动中只更新读数，松手才定位**（这一条语义在 `SeekSlider` 里，两处一样）。
        // 视频窗那一颗只是把两个信号接到别的落点（`MediaFacts` 之外什么都不用改）。
        connect(m_progress, &SeekSlider::previewed, this, [this](int value) {
            m_dragging = true;
            m_dragPosition = value;
            updateTimeLabel();
        });
        connect(m_progress, &SeekSlider::seekRequested, this, [this](int value) {
            m_dragging = false;
            m_dragPosition = value;
            m_hoverValue = -1;
            if (m_playback != nullptr) {
                m_playback->seek(m_id, value);
            }
        });
        // **这一行的读数写在时间标签里**（不是气泡）：那一行只有 28 高，本体里放不下气泡
        // （`SeekSlider::readoutFits()` 为假），而它本来就有一颗常驻的时间标签——
        // 悬停到哪就把它写到哪，离开就回到当前播放位置。读数这件事两处都有，只是画在不同地方。
        connect(m_progress, &SeekSlider::hovered, this, [this](int value) {
            m_hoverValue = value;
            updateTimeLabel();
        });

        // 一起登记主题变化：自绘的底按角色现取颜色（滑块样式表由 `SeekSlider`
        // 自己按它的那三个数重算——与 `AttachmentFileRow` 同一条做法）。
        // 按钮的 QSS 与时间标签的颜色不在 `presentation` 里，所以这里显式重刷一次，
        // 再把呈现态判等清掉——否则换主题后非当前行会停在旧主题色上。
        Theme::onThemeChanged(this, [this]() {
            if (m_timeLabel != nullptr) {
                m_timeLabel->setStyleSheet(
                    QStringLiteral("color: %1; font-size: 12px; background: transparent;"
                                   " border: none;")
                        .arg(Theme::current().textSecondary.name()));
            }
            m_hasRendered = false;
            render();
        });

        bindVoicePlayback();
        render();
    }

    /// 这一条语音的稳定身份（探针与端到端脚本按它断言"在响的是哪一条"）。
    QString voiceId() const { return m_id; }
    /// 探针：挂上时从容器头量到的时长（`--debug-voice-recording` 核对待存预览那一条）。
    qint64 fileDurationMs() const { return m_fileDuration; }
    QString voicePath() const { return m_path; }
    /// 探针：屏幕上那两颗控件（它读的是**真的画出来的东西**，不是属性里的副本）。
    QPushButton *playButton() const { return m_button; }
    QLabel *timeLabel() const { return m_timeLabel; }
    /// 那一颗**可定位进度条**（与视频播放窗同一颗控件）：探针读它的取值/范围，
    /// 也用它那两个探针口（`debugSeekToValue` / `readoutTextForX`）。
    SeekSlider *progressSlider() const { return m_progress; }
    /// "从条目移除"该做什么由调用方定（卡片上是真的改盘上那条记录、添加面板与编辑卡是丢掉一个
    /// 待存项 / 少一项）——这一行只负责报事件，与 `AttachmentFileRow` 同一条做法。
    ///
    /// **票 12 补回来的**：票 10 把这处形态从"图标 + 文件名"那一行换成播放条时，顺手把右键菜单
    /// 丢了——于是"把一段语音从条目里移除"在界面上没有入口（探针报告里 `rowRemove candidates=0`
    /// 就是那件事的证词）。现在它用**与附件行同一张动作表**（`attachmentActions(false)`：
    /// 打开 / 打开所在目录 / 复制路径 / 从条目移除——语音没有"重新定位"：文件丢了的语音成的是
    /// "其它文件"那一行，票 08）。
    void setRemoveHandler(std::function<void()> handler) { m_removeHandler = std::move(handler); }

    /// 右键菜单。**只有这一份**：右键走它、探针也走它（触发的是同一批 `QAction`）——另写一份
    /// "探针专用的动作"就验不到真的那一份（与 `AttachmentFileRow::buildContextMenu` 同一条约定）。
    ///
    /// **不设父控件**：菜单里"从条目移除"会当场重建列表，这一行控件在那之后就被退役销毁了；
    /// 菜单若是它的子控件，会在自己的 `exec()` 里被连带销毁。无父 + `WA_DeleteOnClose` 自己收尾。
    MenuPanel *buildContextMenu()
    {
        // 与"其它文件"那一行**同一份实现**（`controls/AttachmentActionsMenu.h`）：动作表、
        // 分隔线位置与稳定名字都取自那里；这里只给"这一处能不能重新定位"（**不能**——丢了的语音
        // 成的是"其它文件"那一行，那一行才有重新定位）与自己的落点。
        return attachment_actions_menu::build(false,
                                              [this](missing_attachment::AttachmentAction action) {
                                                  runAction(action);
                                              });
    }

    /// 探针：走一次右键菜单里"从条目移除"那一条（与用户点击同一条路径）。
    void debugRemoveFromMenu()
    {
        MenuPanel *menu = buildContextMenu();
        attachment_actions_menu::triggerRemove(menu);
        menu->close();
        delete menu;
    }

    /// 探针专用：抑制"系统动作"（这一行只有"打开所在目录"那一档）——离屏探针里不该真的
    /// 拉起资源管理器，也点不了模态框。**抑制的是动作，判定照跑**。
    /// 与 `AttachmentFileRow::debugSetSuppressSystemActions` 同名同义（候选 4 起两行对齐：
    /// "打开所在目录"是同一支实现，"能不能被抑制"因此也是同一个开关）。
    void debugSetSuppressSystemActions(bool suppress) { m_suppressed = suppress; }

    /// 探针：走一次"点一下那颗按钮"（与用户点击同一个槽）。
    void debugClickPlayPause() { m_button->click(); }
    /// 探针：把进度**拖到** `positionMs` 松开（走的是 `sliderMoved` + `sliderReleased` 那两条
    /// 真实信号；`sliderMoved` 是受保护的信号、外面发不出来，所以这里只驱动那两个槽）。
    void debugSeekTo(qint64 positionMs);
    /// 探针要看的"这一行此刻长什么样"（图标名 + 无障碍名 + 时间标签 + 进度取值/范围 + 在不在放）。
    QString debugSummary() const;
    /// 探针：这一行此刻画的**是不是"在放"**（与那颗按钮上的图标同一个判据）。
    ///
    /// 按钮上已经不写字了，所以"数一数有几行知道自己在放"不能再去读 `playButton()->text()`
    /// （那恒为空，会得到"一行都不知道"的假结论）——要问呈现口径。
    bool debugShowsPlaying() const;
    /// 探针：这一行**真正重画过几次**（不是收到多少次模型信号）。用来钉住"非当前行不跟着每拍重画"。
    int debugRenderCount() const { return m_renderCount; }

protected:
    void contextMenuEvent(QContextMenuEvent *event) override
    {
        // 不转给父级：卡片的右键菜单是"编辑 / 删除整条记录"，在这一行上弹那个会让人点错东西
        attachment_row_chassis::execContextMenu(buildContextMenu(), event);
    }

    /// 本体矩形（几何在行底盘里）：控件比本体高 `kRowGap`（下边距），本体始终在上方。
    QRect bodyRect() const { return attachment_row_chassis::bodyRect(this); }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        // **正在响的那一条不再换底色、也没有左侧色条**（用户点名："不需要背景变蓝色，
        // 就和平常一样"）。"哪一条在响"现在只由那颗按钮的图标表达（▶ / ⏸）——与
        // "同一时间只有一条在响"那条验收不冲突：模型那边照旧，屏幕上少一层提示而已。
        attachment_row_chassis::paintBody(this, painter);
    }

private:
    /// 订阅那个唯一的模型：状态一变就照着重新画一遍。
    ///
    /// `connect` 的接收者是 `this`——行控件被销毁时 Qt 自动断开，所以模型那边不必知道
    /// "有哪几行还在"（也就没有"退役的行还挂着一份回调"这种悬空）。
    void bindVoicePlayback()
    {
        if (m_playback == nullptr) {
            return;
        }
        connect(m_playback, &media_playback::MediaPlayback::changed, this,
                [this]() { render(); });
    }

    /// 把模型的状态画到这一行上。**唯一的呈现入口**（构造、模型变化、主题变化都走它）。
    ///
    /// **不是每拍都重画**：位置回调每秒约十次，但只有**当前那一条**的进度会变；其余每一行的
    /// 呈现态在整段播放里是常量。先比一份上一拍的呈现态，一样就直接返回——否则一屏 N 条语音
    /// 会在每一次位置回调里各做一遍图标光栅化、样式表、时间文案与整行重绘。
    void render()
    {
        const media_playback::MediaPlaybackModel model =
            m_playback != nullptr ? m_playback->snapshot() : media_playback::MediaPlaybackModel{};
        const media_playback::MediaPlaybackPresentation state =
            media_playback::presentationFor(m_id, model, m_fileDuration);
        if (m_hasRendered && media_playback::samePresentation(state, m_lastRendered)) {
            return;
        }
        m_lastRendered = state;
        m_hasRendered = true;
        ++m_renderCount;

        // 按钮上是**图标**（▶ / ⏸），不是"播放/暂停"四个字：四个字与 14px 的图标挤在同一颗
        // 26 高的按钮里，两者会互相压住（真机上实测）。中文退到**提示**与**无障碍名**里，
        // 于是"它现在说播放还是暂停"仍然问得到（探针读稳定图标名 `icon=play|pause`）。
        m_button->setAccessibleName(state.buttonText);
        m_button->setToolTip(state.tooltip);
        setThemedIcon(m_button,
                      QString::fromUtf8(state.playing ? session_icons::kPauseIcon
                                                      : session_icons::kPlayIcon),
                      state.playing ? ThemeColor::AccentColor : ThemeColor::TextSecondary,
                      voice_player_row::kIconSize);
        m_button->setStyleSheet(
            QStringLiteral("QPushButton { background-color: %1; color: %2; border: none;"
                           " border-radius: 8px; font-size: 12px; }")
                .arg(Theme::color(ThemeColor::HoverColor).name(),
                     state.playing ? Theme::color(ThemeColor::AccentColor).name()
                                   : Theme::current().textSecondary.name()));

        // 拖动中不要被模型的位置回写拽回去（用户正按着滑块；与视频播放窗 `isSliderDown()` 同一条）
        if (!m_dragging && !m_progress->isSliderDown()) {
            const QSignalBlocker blocker(m_progress);
            m_progress->setRange(0, int(state.progressMax));
            m_progress->setValue(int(state.progressValue));
        } else if (m_progress->maximum() != int(state.progressMax)) {
            const QSignalBlocker blocker(m_progress);
            m_progress->setRange(0, int(state.progressMax));
        }
        updateTimeLabel(state);
        update(); // 底是自绘的
    }

    /// 拖动/悬停时只重算读数：那一件事由用户的手驱动，不经过 `render()` 的呈现态判等。
    void updateTimeLabel()
    {
        const media_playback::MediaPlaybackModel model =
            m_playback != nullptr ? m_playback->snapshot() : media_playback::MediaPlaybackModel{};
        updateTimeLabel(media_playback::presentationFor(m_id, model, m_fileDuration));
    }

    void updateTimeLabel(const media_playback::MediaPlaybackPresentation &state)
    {
        if (m_timeLabel == nullptr) {
            return;
        }
        // 拖动中那个数字跟着**手指**走（松手之前滑块上就是用户拖到的地方）；
        // 没在拖但鼠标悬在滑块上时，跟着**悬停位置**走（这一行的读数就在这里）。
        const qint64 shown = m_dragging ? m_dragPosition
                                        : (m_hoverValue >= 0 ? m_hoverValue
                                                             : (m_progress != nullptr
                                                                    ? m_progress->value()
                                                                    : state.progressValue));
        m_timeLabel->setText(media_playback::positionText(shown, state.durationMs));
    }

    void toggleFromUi()
    {
        if (m_playback != nullptr) {
            // 时长用这一行已经量到的那一份（容器头备忘），模型因此不再读第二遍。
            m_playback->toggle(m_owner, m_id, m_path, media_playback::MediaKind::Audio,
                               m_fileDuration);
        }
    }

    /// 右键菜单那一项 → 干什么。菜单与探针都走这里（"哪一项触发哪件事"只有这一份实现）。
    ///
    /// "打开"对语音就是**就地播放/暂停**（这条轨道上已经有那颗按钮了，再交给系统播放器是第二套
    /// 播放方式）；"复制路径"与"打开所在目录"两件共同动作在**共用的行底盘**里
    /// （与"其它文件"那一行同一支：抑制 + "文件与所在目录都不在了"的反馈）；"重新定位"
    /// 这一行不给（`attachmentActions(false)` 里没有它——文件丢了的语音成的是"其它文件"那一行）。
    void runAction(missing_attachment::AttachmentAction action)
    {
        switch (action) {
        case missing_attachment::AttachmentAction::Open: toggleFromUi(); break;
        case missing_attachment::AttachmentAction::RevealInFolder:
            attachment_row_chassis::revealInFolder(this, m_path, m_suppressed);
            break;
        case missing_attachment::AttachmentAction::CopyPath:
            attachment_row_chassis::copyPathToClipboard(m_path);
            break;
        case missing_attachment::AttachmentAction::Relocate: break; // 这一行不给（见上）
        case missing_attachment::AttachmentAction::Remove:
            attachment_row_chassis::runRemoveAction(m_removeHandler);
            break;
        }
    }

    QString m_id;
    QString m_path;
    media_playback::MediaPlayback *m_playback = nullptr;
    media_playback::MediaPlaybackOwner *m_owner = nullptr;
    QPushButton *m_button = nullptr;
    QLabel *m_timeLabel = nullptr;
    SeekSlider *m_progress = nullptr;
    std::function<void()> m_removeHandler;
    /// 探针抑制"系统动作"（这一行只有"打开所在目录"那一档；见 debugSetSuppressSystemActions）。
    bool m_suppressed = false;
    bool m_dragging = false;
    qint64 m_dragPosition = 0;
    /// 鼠标悬在进度条上时那一点的位置（-1 = 没悬停）。这一行的读数写在时间标签里（见构造函数）。
    qint64 m_hoverValue = -1;
    /// 这一段音频的长度（读容器头量的，**构造时算一次**）：播放器只装着一条，这一行不在放时
    /// 只能靠它知道时长（见 `windows/MediaFacts.h` 里为什么不去装载解码器）。
    qint64 m_fileDuration = -1;
    /// 上一拍**真正画过**的呈现态。`hasRendered` 区分"还没画过"（构造时的第一次必须画）
    /// 与"画过、但这一拍与上一拍一样"（直接返回，见 `render`）。
    media_playback::MediaPlaybackPresentation m_lastRendered;
    bool m_hasRendered = false;
    /// 探针：这一行真正走了多少次呈现（不是收到多少次模型信号）。
    int m_renderCount = 0;
};

/// 探针那两个方法在这里实现（它们要 `media_playback` 的呈现口径，头文件里那一半只需要前向声明）。
inline void VoicePlayerRow::debugSeekTo(qint64 positionMs)
{
    if (m_progress == nullptr) {
        return;
    }
    // 走**与用户拖到那里松手同一条路**（定位判定仍然只有 `MediaPlayback::seek` 一处：
    // 控件只发 `seekRequested`，这一行把它接到模型上）。
    m_progress->debugSeekToValue(int(positionMs));
}

inline bool VoicePlayerRow::debugShowsPlaying() const
{
    const media_playback::MediaPlaybackModel model =
        m_playback != nullptr ? m_playback->snapshot() : media_playback::MediaPlaybackModel{};
    return media_playback::presentationFor(m_id, model, m_fileDuration).playing;
}

inline QString VoicePlayerRow::debugSummary() const
{
    const media_playback::MediaPlaybackModel model =
        m_playback != nullptr ? m_playback->snapshot() : media_playback::MediaPlaybackModel{};
    const media_playback::MediaPlaybackPresentation state =
        media_playback::presentationFor(m_id, model, m_fileDuration);
    // `icon` 是**屏幕上画的那一张**（探针与端到端按它断言）；`label` 是退到无障碍名里的那句中文
    // （它不该再出现在屏幕上，留着是为了报告里仍看得出"业务上现在是播放还是暂停"）。
    return QStringLiteral("icon=%1 label=%2 playing=%3 time=%4 progress=%5 range=%6..%7 state=%8 "
                          "readout=%9 renders=%10")
        .arg(state.playing ? QStringLiteral("pause") : QStringLiteral("play"))
        .arg(state.buttonText)
        .arg(state.playing ? 1 : 0)
        .arg(m_timeLabel != nullptr ? m_timeLabel->text() : QString())
        .arg(m_progress != nullptr ? m_progress->value() : 0)
        .arg(m_progress != nullptr ? m_progress->minimum() : 0)
        .arg(m_progress != nullptr ? m_progress->maximum() : 0)
        .arg(QString::fromLatin1(media_playback::stateName(model.state)))
        .arg(m_progress != nullptr ? m_progress->readoutTextForX(m_progress->width() / 2)
                                   : QString())
        .arg(m_renderCount);
}

} // namespace jiwei
