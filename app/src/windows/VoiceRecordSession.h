// 一个窗口的**录音这件事**（票 12 收成一处）：录音器 + "谁在录" +
// 录不成时那句话与那次可见反馈 + "点了保存但还在录"的补跑。
//
// （**没有"已录时长"那一栏**：用户点名的形态是"点击之后只把图标变红"，不显示时间——
// 所以这里连那个 200ms 刷一次的定时器也一并去掉了。）
//
// 为什么收成一个类：时间线窗里这段逻辑本来散在窗口的 8 个成员与 9 个方法上（票 09 就是这么长
// 出来的），票 12 要让快速记录窗也有同一套行为——照抄一遍就是**同一口径两份实现**，而这条路上
// 每一样错了都是静默的（录音中那颗按钮不说话、失败时弹出的是另一句话、取消之后数据目录里留下
// 一个没人引用的 m4a）。收成一处之后，两个窗口各自持有一个 `VoiceRecordSession`：
//
//   - **一个窗口一个录音器**（ADR-0035：系统默认麦克风只有一个，而"谁在录"必须是窗口级状态。
//     行内编辑卡会被重建，录音器住在卡片里就会把正录着的那一段弄丢）；
//   - **入口是显式的一个名字**（`voice_recording::EntryPoint`）：添加面板 / 行内编辑卡 /
//     快速记录窗，每一栏按它认"是不是我在录"，另一处正在录时这一颗按不下；
//   - **失败的那句话只有一份**（`voice_recording::failureText` 由后端那一层给，这里只负责
//     记下来 + 弹出来 + 通知调用方）。
//
// **它是窗口的成员但 `QObject` 的 parent 必须是空**：parent 设成窗口的话，窗口的 `~QObject`
// 会在成员已经析构之后再去 delete 它（成员比基类先拆），那是一次用到已释放内存的崩溃。
// 弹框的父窗因此单独用一个 `owner` 参数。
#pragma once

#include "appcontext.h"
#include "audio/VoiceRecorder.h"
#include "controls/ConfirmDialog.h" // 提示框：录音失败那句可见反馈
#include "controls/VoiceRecordBar.h"
#include "windows/LiveInstances.h" // 活实例表：应用级"只有一路在录"靠它（候选 6）
#include "windows/VoiceRecording.h"

#include <QList>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

namespace jiwei
{

class VoiceRecordSession : public QObject
{
public:
    using EntryPoint = voice_recording::EntryPoint;
    /// 录完了：`relativePath` 非空 = 那一段留下来了（相对路径，自产）；空 = 没录成。
    /// `point` 是**按下录音的那一处**（收尾是异步的，所以这个身份得在收尾之前记着）。
    using FinishedHandler = std::function<void(EntryPoint point, const QString &relativePath)>;
    /// 录不成：那句话已经记下、也已经弹过（除非抑制了模态框）。调用方据此补跑保存一类的收尾。
    using FailureHandler = std::function<void(EntryPoint point, const QString &message)>;

    VoiceRecordSession(const AppContext &context, QWidget *owner)
        : m_context(context)
        , m_owner(owner)
    {
        live_instances::add(this); // 一进表就是"别处"眼里的活会话（机制见 windows/LiveInstances.h）
        m_recorder.setStateHandler([this]() { refreshAll(); });
        m_recorder.setFailureHandler([this](const QString &message) { onFailure(message); });
        m_recorder.setFinishedHandler([this](const QString &relativePath) { onFinished(relativePath); });
        // **没有"已录时长"那一栏了**（用户点名的形态：不显示时间）：所以这里也没有那个
        // 每 200ms 刷一次的定时器。录音后端仍在报时长（`elapsedMs`），只是屏幕上不再画它。
    }

    ~VoiceRecordSession() override
    {
        // **第一步就出表**（`live_instances::remove`）：随后那次收尾（`cancel()`）会把回调
        // 打回来，出表在前，别的窗口刷新时就不会碰到一个正在拆的会话。
        live_instances::remove(this);
        // 窗口关掉时把正在录的那一段收掉（"取消不留文件"同一件事：数据目录里不该多出没人引用的
        // m4a）。再把回调摘掉：录音器是本类的成员、在本类析构之后才拆，那时它收尾的 `wait()`
        // 会回调进来碰一个正在拆的会话（与窗口里原先那条注释同一条理由）。
        m_recorder.cancel();
        m_recorder.setFinishedHandler({});
        m_recorder.setFailureHandler({});
        m_recorder.setStateHandler({});
    }

    /// 录音器本体：探针要注入"没有麦克风"那一档、也要读后端的报错号与原文。
    VoiceRecorder &recorder() { return m_recorder; }

    /// 录完了（相对路径非空 = 那一段留下来了）/ 录不成 之后要干什么——由窗口给：会话只会说
    /// "这一段该挂到哪一份待存列表上"这件事（别的都在本类里）。
    void setFinishedHandler(FinishedHandler handler) { m_onFinished = std::move(handler); }
    void setFailureHandler(FailureHandler handler) { m_onFailure = std::move(handler); }

    /// 把一栏登记进来。**同一个入口只留最新那一栏**（行内编辑卡会被换成新的，
    /// 旧那一栏随后自己销毁——`QPointer` 会把它置空）。
    void registerBar(VoiceRecordBar *bar, EntryPoint point)
    {
        for (Bar &entry : m_bars) {
            if (entry.point == point) {
                entry.bar = bar;
                refresh();
                return;
            }
        }
        m_bars.append(Bar{bar, point});
        refresh();
    }

    /// 某一处那一栏（探针按它取屏幕上**真的那颗按钮**；窗口不另存一份，免得两处各说一套）。
    VoiceRecordBar *bar(EntryPoint point) const
    {
        for (const Bar &entry : m_bars) {
            if (entry.point == point) {
                return entry.bar;
            }
        }
        return nullptr;
    }

    /// 开始录一段（`point` 说清是哪一处按的）。已在录时不重复开——系统默认麦克风只有一个。
    ///
    /// **另一个窗口正在录时也不开**（ADR-0035 那条"一个麦克风"对**两个窗口**同样成立）：
    /// 真开下去第二路会被后端拒掉，用户看到的是一句关于麦克风的、其实与麦克风无关的话。
    /// 那一栏此刻该是**按不下**的（见 `refresh`），所以这里只是"万一被绕过了"的兜底。
    void start(EntryPoint point)
    {
        if (m_recorder.isRecording() || otherIsRecording()) {
            return;
        }
        m_target = point;
        // 失败是**同步**报回来的（没有麦克风 / 后端不支持 m4a / 目录建不出来）：那几句话由
        // `onFailure` 一处给，这里不再自己拼一份。
        if (!m_recorder.start(m_context.dataPath)) {
            m_target = EntryPoint::None;
            refreshAll();
            return;
        }
        refreshAll();
    }

    /// 停止并**留着**这一段：收尾之后它会成为待存列表里的一项语音附件。
    void stop()
    {
        if (!m_recorder.isRecording()) {
            return;
        }
        // 停止是**异步**的：后端要把文件收尾（实测那一刻文件只有 44 字节而且删不掉），收尾完成
        // 之后才由 `finished` 把那一段交回来。所以这里只发命令。
        m_recorder.stop();
    }

    /// 取消：**丢掉**这一段（收尾之后文件才删得掉）。排队中的"录完再保存"也跟着作废——
    /// 用户已经把这一段取消了，就没有"等它录完再保存"这回事。
    ///
    /// **界面上不再有那颗"取消"按钮**（用户点名的形态）：这条路现在由"取消整条记录"走
    /// ——收起添加面板、取消行内编辑、关掉快速记录窗（三处都调它）。
    void cancel()
    {
        m_pendingSave = nullptr;
        if (!m_recorder.isRecording()) {
            return;
        }
        m_recorder.cancel();
        m_target = EntryPoint::None;
        refreshAll();
    }

    bool isRecording() const { return m_recorder.isRecording(); }
    /// 现在**是哪一个入口**在录（`None` = 没在录）。
    EntryPoint target() const { return m_target; }
    /// 最近一次录音失败的那句话（探针读；界面上也真的弹过）。
    QString lastFailure() const { return m_lastFailure; }

    /// 探针专用：抑制模态框——离屏探针点不了框，弹出来会把进程挂住。**判定与文案照跑**
    /// （与 `AttachmentFileRow::debugSetSuppressSystemActions` 同一手法：抑制的是动作，不是判定）。
    void setSuppressModals(bool suppress) { m_suppressModals = suppress; }

    /// "点了保存但还在录"：先把这一段**停下来留住**（不这样的话用户按下保存那一刻正在录的那段话
    /// 会连同条目一起消失——那不是"没录上"，是"录了但被扔了"），等它成了待存项之后再补跑 `save`。
    /// 录音失败时同样补跑：那段话没录上（已经说了），但**他写的内容要存下来**。
    void finishThenRun(std::function<void()> save)
    {
        if (!m_recorder.isRecording()) {
            if (save) {
                save();
            }
            return;
        }
        m_pendingSave = std::move(save);
        stop();
    }

    /// 按当前状态把每一栏摆一遍（谁在录、另一处按不下）。每次重建列表之后都要调一次：
    /// 编辑卡是新建的，新那一栏得知道自己（或另一处）在录。
    void refresh()
    {
        const bool recording = m_recorder.isRecording();
        const bool other = otherIsRecording();
        for (const Bar &entry : std::as_const(m_bars)) {
            VoiceRecordBar *bar = entry.bar;
            if (bar == nullptr) {
                continue;
            }
            const bool mine = recording && m_target == entry.point;
            bar->setRecording(mine);
            // 另一处正在录时这一颗按不下：两处一起录会打架（第二个会被后端拒掉，用户看到的是
            // "莫名其妙录不上"）。"另一处"既包括**同一个窗口的另一个入口**，也包括**另一个窗口**。
            bar->setRecordEnabled((!recording || mine) && !other);
        }
    }

    /// 本会话的状态变了 → **所有活着的会话**都刷一遍（另一个窗口那一栏要跟着变灰/变亮）。
    void refreshAll()
    {
        for (VoiceRecordSession *session : live_instances::all<VoiceRecordSession>()) {
            session->refresh();
        }
    }

private:
    /// 另一个窗口（另一个会话）此刻在录吗。系统默认麦克风只有一个：两个窗口各持一个录音器
    /// 就能同时开两路采集，第二路会被后端拒掉——所以"只有一路在录"是**应用级**的
    /// （"别处是谁"由 `live_instances::others` 给，机制在 windows/LiveInstances.h）。
    bool otherIsRecording() const
    {
        for (const VoiceRecordSession *session : live_instances::others(this)) {
            if (session->isRecording()) {
                return true;
            }
        }
        return false;
    }

    struct Bar
    {
        QPointer<VoiceRecordBar> bar;
        EntryPoint point = EntryPoint::None;
    };

    /// 录不成（同步失败与后端异步报错都走这里，**唯一落点**）。
    void onFailure(const QString &message)
    {
        const EntryPoint point = m_target;
        m_lastFailure = message;
        m_target = EntryPoint::None;
        refreshAll();
        if (m_onFailure) {
            m_onFailure(point, message);
        }
        if (!m_suppressModals) {
            MessageBoxWindow::information(m_owner, QStringLiteral("录音失败"), message);
        }
        runPendingSave();
    }

    void onFinished(const QString &relativePath)
    {
        const EntryPoint point = m_target;
        m_target = EntryPoint::None;
        refreshAll();
        if (m_onFinished) {
            m_onFinished(point, relativePath);
        }
        runPendingSave();
    }

    void runPendingSave()
    {
        if (!m_pendingSave) {
            return;
        }
        // 先取走再跑：那一次保存自己可能又走进来（例如保存时点开录音）。
        const std::function<void()> save = m_pendingSave;
        m_pendingSave = nullptr;
        save();
    }

    const AppContext &m_context;
    /// 弹框的父窗（**不是 QObject 的 parent**，见文件头那条）。
    QWidget *m_owner = nullptr;
    VoiceRecorder m_recorder;
    EntryPoint m_target = EntryPoint::None;
    QList<Bar> m_bars;
    std::function<void()> m_pendingSave;
    FinishedHandler m_onFinished;
    FailureHandler m_onFailure;
    QString m_lastFailure;
    bool m_suppressModals = false;
};

} // namespace jiwei
