// 听写的切段（票 03）：引擎单段上限 30 秒，所以一段话要按停顿切开。
//
// 规则（与 OpenChamber 同一套形状）：
//   - 15 秒之后找**第一个停顿**切（连续安静 ≥200ms）；
//   - 30 秒是**硬上限**（连续说话、一直没停顿）；
//   - 纯静音段（整段峰值 <300）直接丢，不送识别——防模型在静音上编句子。
//
// 纯函数式：喂 16k/单声道/int16 PCM，交出"可以提交的段"。不碰麦克风、不碰引擎，所以
// 15/30 秒这两条边界不必真等半分钟就能钉住。
#pragma once

#include <QByteArray>
#include <QList>
#include <QQueue>

namespace jiwei
{
namespace dictation
{

class Segmenter
{
public:
    static constexpr int kSampleRate = 16000;
    static constexpr int kSoftLimitMs = 15000;
    static constexpr int kHardLimitMs = 30000;
    static constexpr int kPauseMs = 200;
    static constexpr int kFrameMs = 50;
    static constexpr int kSilencePeak = 300;

    /// 16k / 单声道 / int16：一秒 32,000 字节；一段的硬上限就是这 30 秒的字节数。
    /// Session 的背压上限（C3）直接用它，所以“一段多大”只有这一份口径。
    static constexpr int kBytesPerSecond = kSampleRate * 2;
    static constexpr int kMaxSegmentBytes = kBytesPerSecond * kHardLimitMs / 1000;

    /// 单段硬上限。默认 30 秒（`kHardLimitMs`）；模型自己吃不下 30 秒时由引擎给出更小的值
    /// （Qwen3-ASR 是 20 秒，见 ADR-0160）。软上限（15 秒后找停顿）不变。
    /// 取值会被夹在 `kSoftLimitMs` 与 `kHardLimitMs` 之间。
    void setHardLimitMs(int milliseconds);
    int hardLimitMs() const { return m_hardLimitMs; }

    void reset();

    /// 喂一段 PCM；返回这次攒出来的完整段（可能 0 段）。
    QList<QByteArray> append(const QByteArray &pcm);

    /// 停止时把尾巴交出来（静音段丢弃）。
    QList<QByteArray> flush();

    /// 当前未提交的那一段有多长（毫秒）。
    int pendingMs() const { return m_pending.size() / 32; }

private:
    void processFrame(const QByteArray &frame, QList<QByteArray> &out);
    void cut(QList<QByteArray> &out);

    QByteArray m_pending;
    QByteArray m_frame;
    QQueue<int> m_peaks; // 最近约 10 秒每帧的峰值（噪声底）
    int m_quietRunMs = 0;
    bool m_hasSpeech = false;
    int m_hardLimitMs = kHardLimitMs;
};

} // namespace dictation
} // namespace jiwei
