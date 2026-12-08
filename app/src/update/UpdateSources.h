// 更新源与发布页面的**编译期常量**（ADR-0142 / ADR-0143）。
//
// 清单只读一个稳定 URL；页面地址不来自清单，所以清单被篡改也改不了跳转目标。
// 换 owner / 仓库名时只改这里一处。
#pragma once

#include <QString>

namespace jiwei::update
{

inline const QString kReleasesOwner = QStringLiteral("shenzhishou2266");
inline const QString kReleasesRepo = QStringLiteral("jiwei");

inline const QString kReleasesPageUrl =
    QStringLiteral("https://github.com/%1/%2/releases").arg(kReleasesOwner, kReleasesRepo);

inline const QString kUpdateManifestUrl =
    QStringLiteral("https://github.com/%1/%2/releases/latest/download/version.json")
        .arg(kReleasesOwner, kReleasesRepo);

} // namespace jiwei::update
