#include "dynamicwallpaper.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

DynamicWallpaper::DynamicWallpaper(QObject *parent)
    : QObject(parent)
{
    // TODO: drive `advance()` on a schedule (minute-resolution timer for
    // time mode; sun-position updates for solar mode).
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &DynamicWallpaper::advance);
    timer->start(60'000);
}

QUrl DynamicWallpaper::source() const { return m_source; }
DynamicWallpaper::Mode DynamicWallpaper::mode() const { return m_mode; }
DynamicSnapshot DynamicWallpaper::snapshot() const { return m_snapshot; }
int DynamicWallpaper::frameCount() const { return m_frameCount; }
QJsonArray DynamicWallpaper::schedule() const { return m_schedule; }

void DynamicWallpaper::setSource(const QUrl &source)
{
    if (m_source == source) {
        return;
    }
    m_source = source;
    emit sourceChanged();
    reload();
}

void DynamicWallpaper::setMode(Mode mode)
{
    if (m_mode == mode) {
        return;
    }
    m_mode = mode;
    emit modeChanged();
    advance();
}

void DynamicWallpaper::reload()
{
    // TODO: implement.
    //
    // 1. Open the HEIC via libheif, count the top-level images.
    // 2. Decode each frame to a cached QImage/temp file (order == index).
    // 3. Parse `apple_desktop:h24` (XMP -> base64 -> bplist) into
    //    `m_schedule` and `m_frames`. bplist parser: libplist or hand-rolled.
    // 4. Emit frameCountChanged / scheduleChanged, then advance().
    //
    // Frame extraction reference: lib/dynamic_wallpaper.py (ctypes path
    // proved libheif's C API enumerates all 16 frames; use it natively here).
    m_frames.clear();
    m_schedule = QJsonArray();
    m_frameCount = 0;
    emit frameCountChanged();
    emit scheduleChanged();
    advance();
}

void DynamicWallpaper::advance()
{
    // TODO: implement schedule interpolation.
    //
    // Time mode:  map "now" to a day fraction (0..1), find the two surrounding
    //             `ti` entries, set bottom/top and blendFactor = position
    //             between them.
    // Solar mode: compute sun azimuth/elevation (QtPositioning), find nearest
    //             `si` entries, interpolate.
    //
    // Then emit snapshotChanged().
}
