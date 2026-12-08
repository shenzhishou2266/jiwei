// 录音条（票 09 / 需求第 6 条）：**一颗圆形图标按钮**（一个波形）。
//
// 它**不认识麦克风、也不认识数据目录**：按下按钮只是回调——"要做什么"由窗口定（与
// `controls/ImageStrip.h`、`windows/AttachmentFileRow.h` 同一条做法）。于是两个入口
// （添加面板、行内编辑卡）共用同一个控件，而"谁在录"那个状态只有一个出处：
// 窗口 + `audio/VoiceRecorder`（控件里再记一个布尔就会出现"卡片重建之后它还说自己录着"）。
//
// **形态（用户点名的第三版）**：只有这一颗按钮——
//   - 图标**永远是那个波形**（点击之后**不换图标**；用户点名与听写的麦克风图标互换）；
//   - 录着的时候**图标变红**（`ThemeColor::StatusRed`），**不是背景变**（背景一直是它本来的浅底）；
//   - **没有已录时长、也没有取消按钮**：录完再点一次就是停止，成为待存项；
//     不要这一段就在预览里把它移除（与"移除一项待存附件"同一条路），或者取消整条记录
//     （关面板 / 取消编辑）——那条路仍然会把文件丢掉（`VoiceRecordSession::cancel`）。
// "录音 / 停止"这两句话退到**提示**与**无障碍名**里（见 `windows/VoiceRecording.h`），
// 探针按稳定名字断言：`icon=waveform` + `alert=0|1`（红色 = 正在录）。
//
// **探针可读性**：按钮按对象名找（`QPushButton` 自带 Q_OBJECT，`findChild<T*>` 用得了）——
// 探针要报的是"屏幕上现在是什么、哪个能点"，所以读控件本身（图标名与红色由口径算），
// 不往属性里抄一份会漂的副本。
#pragma once

#include "controls/HoverEffects.h"
#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "theme/Theme.h"
#include "windows/VoiceRecording.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QWidget>

#include <functional>

namespace jiwei
{

namespace voice_record_bar
{

/// 按钮直径：与同一行里那颗"添加附件"**等高**，于是这一行不长高
/// （快速记录窗与添加面板的底部行都是 36 高）。
inline constexpr int kDiameter = 36;
inline constexpr int kIconSize = 20;

} // namespace voice_record_bar

class VoiceRecordBar : public QWidget
{
public:
    explicit VoiceRecordBar(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("jiweiVoiceRecordBar"));
        Theme::setTransparentBackground(this);
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        m_record = new HoverScaleButton(this);
        m_record->setObjectName(QStringLiteral("jiweiVoiceRecordButton"));
        m_record->setFixedSize(voice_record_bar::kDiameter, voice_record_bar::kDiameter);
        m_record->setCursor(Qt::PointingHandCursor);
        m_record->setToolTip(voice_recording::recordTooltip());
        m_record->setIconSize(QSize(voice_record_bar::kIconSize, voice_record_bar::kIconSize));
        // 文字退到无障碍名里：屏幕上画的是图标，但"它现在说录音还是停止"仍问得到
        m_record->setAccessibleName(voice_recording::recordButtonText(false));
        // 圆底：与同一行那颗"添加附件"同一套外观（悬停变色、无边框），只是本体是**正圆**
        m_record->setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                              " border-radius: %2px; }")
                                    .arg(Theme::current().hoverColor.name())
                                    .arg(voice_record_bar::kDiameter / 2));
        connect(m_record, &QPushButton::clicked, this, [this]() {
            // 同**一颗**按钮：空闲时是"录音"、录着时是"停止"（`m_recording` 由 `setRecording`
            // 摆，与图标颜色、无障碍名同一个判据）。
            if (m_recording) {
                if (m_onStop) {
                    m_onStop();
                }
            } else if (m_onStart) {
                m_onStart();
            }
        });
        layout->addWidget(m_record);

        // 初始那一眼（空闲）：图标与颜色由**同一个**函数摆，构造与状态变化不会分家
        render();
    }

    /// 两颗落点：开始 / 停止（**同一颗按钮**）。
    void setHandlers(std::function<void()> onStart, std::function<void()> onStop)
    {
        m_onStart = std::move(onStart);
        m_onStop = std::move(onStop);
    }

    /// 录着还是没录（`recordButtonText` / `recordTooltipFor` / `recordIconAlerts` 是唯一判据）。
    void setRecording(bool recording)
    {
        m_recording = recording;
        m_record->setAccessibleName(voice_recording::recordButtonText(recording));
        m_record->setToolTip(voice_recording::recordTooltipFor(recording));
        render();
    }

    /// 另一处正在录时这一颗**按不下**：系统默认麦克风只有一个，两处一起录会打架
    /// （第二处会被后端拒掉，用户看到的是"莫名其妙录不上"）。
    void setRecordEnabled(bool enabled) { m_record->setEnabled(enabled); }

    /// 探针（`--debug-voice-recording`）点的是**这颗真的按钮**：与用户点击同一条路径。
    QPushButton *recordButton() const { return m_record; }
    bool isRecording() const { return m_recording; }
    /// 探针：现在画的是哪张图标（**永远是 `mic`**——用户点名"不换图标"）。
    const char *recordIconName() const { return voice_recording::recordIconName(); }
    /// 探针：图标此刻是不是红的（红色 = 正在录；**背景不变**）。
    bool recordIconAlerts() const { return voice_recording::recordIconAlerts(m_recording); }

private:
    /// 图标与颜色（**唯一的呈现入口**：构造、状态变化、换主题都走它）。
    ///
    /// 红色用**语义色**（`StatusRed`）而不是主题角色：它在两张主题下都是红，
    /// 而"正在录"这一眼必须跨主题一致（与"完成一次"那颗按钮同一条取色口径）。
    void render()
    {
        const bool alert = voice_recording::recordIconAlerts(m_recording);
        setThemedIcon(m_record, QString::fromUtf8(session_icons::kDictationIcon),
                      alert ? ThemeColor::StatusRed : ThemeColor::TextSecondary,
                      voice_record_bar::kIconSize);
    }

    QPushButton *m_record = nullptr;
    bool m_recording = false;
    std::function<void()> m_onStart;
    std::function<void()> m_onStop;
};

} // namespace jiwei
