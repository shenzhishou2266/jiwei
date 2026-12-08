#include "update/Manifest.h"

#include "update/Version.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace jiwei::update
{

ManifestParseError parseUpdateManifest(const QByteArray &body, UpdateManifest &out, QString *error)
{
    const auto fail = [error](ManifestParseError kind, const QString &text) {
        if (error != nullptr) {
            *error = text;
        }
        return kind;
    };

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ManifestParseError::InvalidJson, QStringLiteral("清单不是合法 JSON 对象"));
    }
    const QJsonObject object = document.object();
    const QJsonValue versionValue = object.value(QStringLiteral("version"));
    if (versionValue.isUndefined() || versionValue.isNull()) {
        return fail(ManifestParseError::MissingVersion, QStringLiteral("清单缺少 version"));
    }
    if (!versionValue.isString()) {
        return fail(ManifestParseError::WrongType, QStringLiteral("version 不是字符串"));
    }
    Version parsed;
    if (!parseVersion(versionValue.toString(), parsed)) {
        return fail(ManifestParseError::InvalidVersion,
                    QStringLiteral("version 不是严格三段版本号"));
    }

    UpdateManifest manifest;
    manifest.version = versionValue.toString();

    const QJsonValue notesValue = object.value(QStringLiteral("notes"));
    if (!notesValue.isUndefined() && !notesValue.isNull()) {
        if (!notesValue.isString()) {
            return fail(ManifestParseError::WrongType, QStringLiteral("notes 不是字符串"));
        }
        manifest.notes = notesValue.toString();
        if (manifest.notes.toUtf8().size() > kMaxNotesBytes) {
            return fail(ManifestParseError::NotesTooLarge, QStringLiteral("notes 超过 16KB"));
        }
    }

    const QJsonValue publishedValue = object.value(QStringLiteral("published_at"));
    if (!publishedValue.isUndefined() && !publishedValue.isNull()) {
        if (!publishedValue.isString()) {
            return fail(ManifestParseError::WrongType, QStringLiteral("published_at 不是字符串"));
        }
        manifest.publishedAt = publishedValue.toString();
    }

    const QJsonValue revokedValue = object.value(QStringLiteral("revoked"));
    if (!revokedValue.isUndefined() && !revokedValue.isNull()) {
        if (!revokedValue.isBool()) {
            return fail(ManifestParseError::WrongType, QStringLiteral("revoked 不是布尔值"));
        }
        manifest.revoked = revokedValue.toBool();
    }

    out = manifest;
    return ManifestParseError::None;
}

QString manifestErrorText(ManifestParseError error)
{
    switch (error) {
    case ManifestParseError::None:
        return QString();
    case ManifestParseError::InvalidJson:
        return QStringLiteral("更新信息格式不正确");
    case ManifestParseError::MissingVersion:
    case ManifestParseError::InvalidVersion:
        return QStringLiteral("版本号格式不正确");
    case ManifestParseError::NotesTooLarge:
        return QStringLiteral("更新说明超过长度上限");
    case ManifestParseError::WrongType:
        return QStringLiteral("更新信息格式不正确");
    }
    return QStringLiteral("更新信息格式不正确");
}

} // namespace jiwei::update
