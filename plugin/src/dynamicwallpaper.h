#pragma once

#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <cstdint>

/**
 * A cross-fade point between two frames.
 *
 * Mirrors Plasma's `DayNightSnapshot` but generalizes the two-frame
 * light/dark blend to an arbitrary N-frame schedule.
 */
struct DynamicSnapshot {
    Q_GADGET
    QML_VALUE_TYPE(dynamicSnapshot)
    Q_PROPERTY(QUrl bottom MEMBER bottom CONSTANT)
    Q_PROPERTY(QUrl top MEMBER top CONSTANT)
    Q_PROPERTY(qreal blendFactor MEMBER blendFactor CONSTANT)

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
    QML_ELEMENT
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(Mode mode READ mode WRITE setMode NOTIFY modeChanged)
    Q_PROPERTY(bool crossfade READ crossfade WRITE setCrossfade NOTIFY crossfadeChanged)
    Q_PROPERTY(DynamicSnapshot snapshot READ snapshot NOTIFY snapshotChanged)
    Q_PROPERTY(int frameCount READ frameCount NOTIFY frameCountChanged)
    Q_PROPERTY(QJsonArray schedule READ schedule NOTIFY scheduleChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    enum class Mode : std::uint8_t {
        Time,   // `ti` schedule, clock-based
        Solar,  // `si` schedule, sun-position-based (TODO: QtPositioning)
    };
    Q_ENUM(Mode)

    explicit DynamicWallpaper(QObject *parent = nullptr);

    QString source() const;
    void setSource(const QString &source);

    Mode mode() const;
    void setMode(Mode mode);

    bool crossfade() const;
    void setCrossfade(bool crossfade);

    DynamicSnapshot snapshot() const;
    int frameCount() const;
    QJsonArray schedule() const;
    QString error() const;

    // Decode frame `index` on demand, cache it to disk, and return a file URL.
    // NOTE: this decodes synchronously on the caller's thread (~4s/frame) —
    // used for direct requests; the schedule path decodes on a worker.
    Q_INVOKABLE QUrl frameUrl(int index);

signals:
    void sourceChanged();
    void modeChanged();
    void crossfadeChanged();
    void snapshotChanged();
    void frameCountChanged();
    void scheduleChanged();
    void errorChanged();

private:
    void reload();
    void advance();  // pick current/next frame + blend factor for "now"
    void ensureTargetFrames();
    void startDecode(int index);
    void tryApplySnapshot();
    void setError(const QString &error);
    QString cacheDir() const;
    QString localFilePath() const;
    QString frameCachePath(int index, const QSize &size) const;
    void pruneCache();

    QString m_source;
    Mode m_mode = Mode::Time;
    bool m_crossfade = true;
    DynamicSnapshot m_snapshot;
    int m_frameCount = 0;
    QJsonArray m_schedule;
    QString m_error;
    QHash<int, QUrl> m_frameUrls;  // frame index -> cached file URL
    int m_decodingIndex = -1;      // frame index currently being decoded (serialised)
    int m_targetBottom = -1;
    int m_targetTop = -1;
    qreal m_targetBlend = 0.0;
    quint64 m_generation = 0;      // bumped on reload to drop stale decodes
};
