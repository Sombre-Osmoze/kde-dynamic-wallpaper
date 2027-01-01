#pragma once

#include <QJsonArray>
#include <QObject>
#include <QUrl>
#include <QVector>

/**
 * A cross-fade point between two frames.
 *
 * Mirrors Plasma's `DayNightSnapshot` but generalizes the two-frame
 * light/dark blend to an arbitrary N-frame schedule.
 */
struct DynamicSnapshot {
    Q_GADGET
    Q_PROPERTY(QUrl bottom READ bottom CONSTANT)
    Q_PROPERTY(QUrl top READ top CONSTANT)
    Q_PROPERTY(qreal blendFactor READ blendFactor CONSTANT)

public:
    QUrl bottom;      // current frame
    QUrl top;         // next frame (or empty at the last slot)
    qreal blendFactor = 0.0;  // 0..1 cross-fade from bottom -> top
};

/**
 * Loads a macOS dynamic wallpaper (.heic) and drives the day schedule.
 *
 * A macOS dynamic wallpaper is a multi-image HEIC whose schedule lives in XMP
 * `apple_desktop:h24` — a base64 binary plist with:
 *   - `ti` -> [ { "t": day fraction 0..1, "i": frame index }, ... ]
 *   - `si` -> solar azimuth/elevation pairs (solar wallpapers)
 *   - `ap` -> { "d": dark index, "l": light index }
 *
 * The engine extracts each frame (via libheif), parses the schedule, and
 * emits `snapshotChanged` as the day advances so QML can cross-fade.
 */
class DynamicWallpaper : public QObject {
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(Mode mode READ mode WRITE setMode NOTIFY modeChanged)
    Q_PROPERTY(DynamicSnapshot snapshot READ snapshot NOTIFY snapshotChanged)
    Q_PROPERTY(int frameCount READ frameCount NOTIFY frameCountChanged)
    Q_PROPERTY(QJsonArray schedule READ schedule NOTIFY scheduleChanged)

public:
    enum Mode {
        Time,   // `ti` schedule, clock-based
        Solar,  // `si` schedule, sun-position-based (TODO: QtPositioning)
    };
    Q_ENUM(Mode)

    explicit DynamicWallpaper(QObject *parent = nullptr);

    QUrl source() const;
    void setSource(const QUrl &source);

    Mode mode() const;
    void setMode(Mode mode);

    DynamicSnapshot snapshot() const;
    int frameCount() const;
    QJsonArray schedule() const;

signals:
    void sourceChanged();
    void modeChanged();
    void snapshotChanged();
    void frameCountChanged();
    void scheduleChanged();

private:
    void reload();
    void advance();  // pick current/next frame + blend factor for "now"

    QUrl m_source;
    Mode m_mode = Time;
    DynamicSnapshot m_snapshot;
    int m_frameCount = 0;
    QJsonArray m_schedule;
    QVector<QUrl> m_frames;  // extracted frame files (order = schedule index)
};
