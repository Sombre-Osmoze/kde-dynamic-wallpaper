#include "dynamicwallpaper.h"

#include <QQmlExtensionPlugin>
#include <qqml.h>

class DynamicWallpaperPlugin : public QQmlExtensionPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QQmlExtensionInterface_iid)

public:
    void registerTypes(const char *uri) override
    {
        Q_ASSERT(QLatin1String(uri) == QLatin1String("org.osmoze.plasma.wallpapers.dynamic"));
        qmlRegisterType<DynamicWallpaper>(uri, 1, 0, "DynamicWallpaper");
        qmlRegisterUncreatableType<DynamicSnapshot>(
            uri, 1, 0, "DynamicSnapshot", QStringLiteral("snapshot is read-only"));
    }
};

#include "plugin.moc"
