// 真识别后端（票 06）：sherpa-onnx 的 C API + SenseVoice-small / Qwen3-ASR。
//
// 只在 worker 线程里被创建、调用、销毁；`Engine` 不认识 sherpa 类型，这里也不认识界面。
// 模型路径由 `ModelStore` 给；这里只负责"把一段 16k/单声道/int16 变成文字"。
#pragma once

#include "dictation/Engine.h"

#include <QVector>

struct SherpaOnnxOfflineRecognizer;

namespace jiwei
{
namespace dictation
{

class SherpaRecognizer : public Recognizer
{
public:
    ~SherpaRecognizer() override;

    bool load(const ModelSpec &spec, const ModelPaths &paths, QString *error) override;
    bool transcribe(const QByteArray &pcm16, QString *text, QString *error) override;
    void unload() override;

private:
    const SherpaOnnxOfflineRecognizer *m_recognizer = nullptr;
    /// 装载的是哪一族：只有"结果清洗"这类族差异会用到（Qwen3 静音会吐 "None"）。
    ModelFamily m_family = ModelFamily::Other;
    /// 分块转 float 的复用缓冲（C3）：0.5 s 一块，不再为整段 30 s 分配 1.92 MB。
    QVector<float> m_samples;
};

} // namespace dictation
} // namespace jiwei
