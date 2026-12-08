// 听写按钮（票 03）：输入框内右下角那一颗。
//
// 形态（用户点名）：
//   - 空闲 = 麦克风图标；录音中 = **图标变红**；识别中 = **转圈**；不可用 = 灰掉 + 提示原因。
//   - 没有已录时长、没有波形、没有取消按钮（取消是 Esc，归会话/窗口）。
//   - 图标与「录音」的波形区分（两颗并排时一眼分得开）：这里是麦克风，录音那颗是波形。
//     （用户点名与录音图标互换：听写 = 麦克风，录一段音频 = 波形。）
//
// 它只画与报事件：开始/停止由窗口接（窗口才知道是哪一个输入框、哪个会话）。
#pragma once

#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "theme/Theme.h"

#include <QIcon>
#include <QPushButton>
#include <QString>

#include <functional>

namespace jiwei
{

class DictationButton : public QPushButton
{
public:
    enum class State
    {
        Idle,
        Recording,
        Transcribing,
        Unavailable,
    };

    explicit DictationButton(QWidget *parent = nullptr)
        : QPushButton(parent)
    {
        setObjectName(QStringLiteral("jiweiDictationButton"));
        setDiameter(28);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus); // 点它不该把焦点从输入框抢走

        connect(this, &QPushButton::clicked, this, [this]() {
            if (m_state == State::Recording) {
                if (m_onStop) {
                    m_onStop();
                }
            } else if (m_state == State::Idle) {
                if (m_onStart) {
                    m_onStart();
                }
            }
        });
    }

    /// 按钮直径（底排那颗比同行按钮**稍微大一点**；三处入口按各自行高给：40 / 44）。
    /// 圆角、图标与转圈一起按比例缩放，不另留一套尺寸。
    void setDiameter(int diameter)
    {
        m_diameter = qMax(16, diameter);
        m_iconSize = qMax(14, qRound(m_diameter * 0.64));
        setFixedSize(m_diameter, m_diameter);
        setStyleSheet(QStringLiteral("QPushButton { background-color: %1; border: none;"
                                     " border-radius: %2px; }")
                          .arg(Theme::current().hoverColor.name())
                          .arg(m_diameter / 2));
        render();
        update();
    }

    void setHandlers(std::function<void()> onStart, std::function<void()> onStop)
    {
        m_onStart = std::move(onStart);
        m_onStop = std::move(onStop);
    }

    void setState(State state, const QString &reason = QString())
    {
        m_state = state;
        setEnabled(state != State::Unavailable);
        switch (state) {
        case State::Idle:
            setToolTip(QStringLiteral("语音听写（说完变文字）"));
            setAccessibleName(QStringLiteral("语音听写"));
            break;
        case State::Recording:
            setToolTip(QStringLiteral("停止听写"));
            setAccessibleName(QStringLiteral("停止听写"));
            break;
        case State::Transcribing:
            setToolTip(QStringLiteral("正在识别…"));
            setAccessibleName(QStringLiteral("正在识别"));
            break;
        case State::Unavailable:
            setToolTip(reason.isEmpty() ? QStringLiteral("语音听写不可用") : reason);
            setAccessibleName(QStringLiteral("语音听写不可用"));
            break;
        }
        render();
    }

    State state() const { return m_state; }
    /// 探针：红色 = 正在录。
    bool alert() const { return m_state == State::Recording; }
    /// 探针：正在识别（按钮本身不再转圈——转圈由按钮上方的省略号提示表达，见 `FloatingHint`）。
    bool transcribing() const { return m_state == State::Transcribing; }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        // 识别中不再画转圈：状态改由按钮上方的「识别中. .. ...」提示表达（它不影响布局）。
        QPushButton::paintEvent(event);
    }

private:
    void render()
    {
        const ThemeColor role =
            m_state == State::Recording ? ThemeColor::StatusRed : ThemeColor::TextSecondary;
        setThemedIcon(this, QString::fromUtf8(session_icons::kMicIcon), role, m_iconSize);
        update();
    }

    State m_state = State::Idle;
    int m_diameter = 28;
    int m_iconSize = 18;
    std::function<void()> m_onStart;
    std::function<void()> m_onStop;
};

} // namespace jiwei
