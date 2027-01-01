#pragma once
#include <QCoreApplication>

namespace rock {
inline constexpr auto appDisplayName="ROCK / 洛克手碟演奏器";
inline constexpr auto appShortName="洛克手碟演奏器";

inline QString versionLabel(){
    auto version=QCoreApplication::applicationVersion().trimmed();
    if(version.isEmpty())return QStringLiteral("开发版本");
    if(!version.startsWith('v',Qt::CaseInsensitive))version.prepend('v');
    return version;
}
}
