#include "dictation/ModelCatalog.h"

namespace jiwei
{
namespace dictation
{

const QVector<ModelSpec> &models()
{
    // 目录只有这一份；新增模型在这里加一条。`ModelSpec` 是值，目录不持有磁盘状态。
    static const QVector<ModelSpec> catalog = {
        senseVoiceSmall(),
        qwen3Asr(),
    };
    return catalog;
}

const ModelSpec &defaultAsrModel()
{
    for (const ModelSpec &spec : models()) {
        if (spec.kind == ModelKind::Asr && spec.isDefault) {
            return spec;
        }
    }
    for (const ModelSpec &spec : models()) {
        if (spec.kind == ModelKind::Asr) {
            return spec;
        }
    }
    return senseVoiceSmall();
}

const ModelSpec *modelById(const QString &id)
{
    if (id.isEmpty()) {
        return nullptr;
    }
    for (const ModelSpec &spec : models()) {
        if (spec.id == id) {
            return &spec;
        }
    }
    return nullptr;
}

} // namespace dictation
} // namespace jiwei
