// 假识别后端（票 06）：不装模型、不碰 sherpa，给单测与探针一个确定性的 `Recognizer`。
//
// 状态放在一个 `shared_ptr` 里：recognizer 在 worker 线程里被创建/销毁，测试线程要读计数，
// 共享状态比"抓一个会被 reset 的裸指针"稳。
#pragma once

#include "dictation/Engine.h"

#include <QString>
#include <QThread>

#include <atomic>
#include <memory>

namespace jiwei
{
namespace dictation
{

struct FakeRecognizerState
{
    std::atomic<int> loadCalls{0};
    std::atomic<int> transcribeCalls{0};
    std::atomic<int> unloadCalls{0};
    std::atomic<bool> loadResult{true};
    std::atomic<bool> transcribeResult{true};
    std::atomic<int> delayMs{0};
    /// 第几次调用失败（从 1 数；-1 = 不按次数失败）。
    std::atomic<int> failOnCall{-1};
    /// 最近一次 `load` 拿到的模型族（C1：换模型后应当是新的那一族）。
    std::atomic<int> lastFamily{-1};
    /// 依次返回的文本；空了就回显 PCM（测试里用不上）。
    QStringList results;
    std::atomic<int> nextResult{0};
    QString loadError = QStringLiteral("load failed");
    QString transcribeError = QStringLiteral("transcribe failed");
};

class FakeRecognizer : public Recognizer
{
public:
    explicit FakeRecognizer(std::shared_ptr<FakeRecognizerState> state)
        : m_state(std::move(state))
    {
    }

    bool load(const ModelSpec &spec, const ModelPaths &, QString *error) override
    {
        ++m_state->loadCalls;
        m_state->lastFamily.store(static_cast<int>(spec.family));
        if (!m_state->loadResult) {
            if (error != nullptr) {
                *error = m_state->loadError;
            }
            return false;
        }
        return true;
    }

    bool transcribe(const QByteArray &pcm16, QString *text, QString *error) override
    {
        const int call = ++m_state->transcribeCalls;
        const int delay = m_state->delayMs;
        if (delay > 0) {
            QThread::msleep(static_cast<unsigned long>(delay));
        }
        if (!m_state->transcribeResult || m_state->failOnCall == call) {
            if (error != nullptr) {
                *error = m_state->transcribeError;
            }
            return false;
        }
        if (text != nullptr) {
            if (!m_state->results.isEmpty()) {
                const int index = m_state->nextResult.fetch_add(1);
                *text = m_state->results.value(index, m_state->results.last());
            } else {
                *text = QString::fromUtf8(pcm16);
            }
        }
        return true;
    }

    void unload() override { ++m_state->unloadCalls; }

private:
    std::shared_ptr<FakeRecognizerState> m_state;
};

} // namespace dictation
} // namespace jiwei
