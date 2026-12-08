#include "PortalTheme.h"

#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

#include <cstring>

namespace crow {

QString avoidPortalThemeWait(int argc, char *argv[])
{
    bool portal = false;
    for (int i = 1; i < argc; ++i)
        portal = portal || std::strcmp(argv[i], "--portal") == 0;
    if (!portal)
        return {};
    const QString theme = qEnvironmentVariable("QT_QPA_PLATFORMTHEME");
    if (theme != QLatin1String("qtengine"))
        return {};
    qputenv("QT_QPA_PLATFORMTHEME", "generic");
    return theme;
}

void applySetAsideTheme(const QString &theme)
{
    if (theme != QLatin1String("qtengine"))
        return;
    const QString configHome = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    QFile file(configHome + QStringLiteral("/qtengine/config.json"));
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject look = QJsonDocument::fromJson(file.readAll()).object().value(QLatin1String("theme")).toObject();
    const QString icons = look.value(QLatin1String("iconTheme")).toString();
    if (!icons.isEmpty())
        QIcon::setThemeName(icons);
    const QJsonObject font = look.value(QLatin1String("font")).toObject();
    const QString family = font.value(QLatin1String("family")).toString();
    if (!family.isEmpty()) {
        QFont f = QGuiApplication::font();
        f.setFamily(family);
        const double size = font.value(QLatin1String("size")).toDouble();
        if (size > 0)
            f.setPointSizeF(size);
        QGuiApplication::setFont(f);
    }
}

} // namespace crow
