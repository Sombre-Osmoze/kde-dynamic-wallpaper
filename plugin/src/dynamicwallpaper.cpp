#include "dynamicwallpaper.h"
#include "schedule.h"

#include <libheif/heif.h>
#include <plist/plist.h>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScreen>
#include <QStandardPaths>
#include <QTime>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace {

// Fallback when no QGuiApplication/screens are available (headless tests).
constexpr int kFallbackFrameSize = 2560;
// Hard safety cap for the decoded-frame cache (all wallpapers combined).
constexpr qint64 kMaxCacheBytes = 512LL * 1024 * 1024;

// Largest physical screen dimension across all screens (device pixels) so
// frames are not upscaled on 4K/HiDPI displays.
int screenAwareMaxFrameSize()
{
    int maxSize = 0;
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        const QList<QScreen *> screens = app->screens();
        for (QScreen *screen : screens) {
            const QSize physical = screen->size() * screen->devicePixelRatio();
            maxSize = std::max(maxSize, std::max(physical.width(), physical.height()));
        }
    }
    return maxSize > 0 ? maxSize : kFallbackFrameSize;
}

using HeifContext = std::unique_ptr<heif_context, decltype(&heif_context_free)>;
using HeifImageHandle = std::unique_ptr<heif_image_handle, decltype(&heif_image_handle_release)>;
using HeifImage = std::unique_ptr<heif_image, decltype(&heif_image_release)>;

// Return the raw XMP block from a HEIF image handle. HEIF stores XMP either as
// a "XMP"-typed block or a "mime"-typed block with content "application/rdf+xml".
QByteArray readXmpBlock(heif_image_handle *handle)
{
    const int count = heif_image_handle_get_number_of_metadata_blocks(handle, nullptr);
    if (count <= 0) {
        return {};
    }
    std::vector<heif_item_id> metadataIds(static_cast<size_t>(count));
    heif_image_handle_get_list_of_metadata_block_IDs(handle, nullptr, metadataIds.data(), count);

    for (const heif_item_id metadataId : metadataIds) {
        const char *type = heif_image_handle_get_metadata_type(handle, metadataId);
        const char *contentType = heif_image_handle_get_metadata_content_type(handle, metadataId);
        const bool isXmp = (type && std::strcmp(type, "XMP") == 0)
            || (contentType && std::strcmp(contentType, "application/rdf+xml") == 0);
        if (!isXmp) {
            continue;
        }
        const size_t size = heif_image_handle_get_metadata_size(handle, metadataId);
        QByteArray metadata(static_cast<qsizetype>(size), Qt::Uninitialized);
        if (heif_image_handle_get_metadata(handle, metadataId, metadata.data()).code == heif_error_Ok) {
            return metadata;
        }
    }
    return {};
}

// Parse a binary plist (the decoded `apple_desktop:h24` payload) into a `ti`
// schedule array: [{ "t": day fraction 0..1, "i": frame index }, ...].
QJsonArray parseSchedule(const QByteArray &schedulePlist)
{
    plist_t root = nullptr;
    plist_from_bin(schedulePlist.constData(), static_cast<uint32_t>(schedulePlist.size()), &root);
    if (!root) {
        return {};
    }

    QJsonArray schedule;
    if (plist_t timeEntries = plist_dict_get_item(root, "ti")) {
        const uint32_t count = plist_array_get_size(timeEntries);
        for (uint32_t position = 0; position < count; ++position) {
            const plist_t entry = plist_array_get_item(timeEntries, position);
            const plist_t timeNode = plist_dict_get_item(entry, "t");
            const plist_t indexNode = plist_dict_get_item(entry, "i");
            double time = 0.0;
            uint64_t frameIndex = 0;
            plist_get_real_val(timeNode, &time);
            plist_get_uint_val(indexNode, &frameIndex);

            QJsonObject slot;
            slot.insert(QStringLiteral("t"), time);
            slot.insert(QStringLiteral("i"), static_cast<qint64>(frameIndex));
            schedule.append(slot);
        }
    }
    plist_free(root);
    return schedule;
}

// Decode one frame (top-level image at `index`) to RGB and scale it down to
// `maxSize` so we never keep full 8K frames in memory. Safe to call off the
// GUI thread (each call has its own libheif context).
QImage decodeFrame(const QByteArray &path, int index, int maxSize)
{
    HeifContext context(heif_context_alloc(), heif_context_free);
    if (heif_context_read_from_file(context.get(), path.constData(), nullptr).code
        != heif_error_Ok) {
        return {};
    }

    const int frameCount = heif_context_get_number_of_top_level_images(context.get());
    if (index < 0 || index >= frameCount) {
        return {};
    }
    std::vector<heif_item_id> imageIds(static_cast<size_t>(frameCount));
    heif_context_get_list_of_top_level_image_IDs(context.get(), imageIds.data(), frameCount);

    heif_image_handle *rawHandle = nullptr;
    heif_context_get_image_handle(context.get(), imageIds[static_cast<size_t>(index)], &rawHandle);
    HeifImageHandle handle(rawHandle, heif_image_handle_release);
    if (!handle) {
        return {};
    }

    QImage result;
    heif_image *rawImage = nullptr;
    if (heif_decode_image(handle.get(), &rawImage, heif_colorspace_RGB,
                          heif_chroma_interleaved_RGB, nullptr).code == heif_error_Ok
        && rawImage) {
        HeifImage image(rawImage, heif_image_release);
        const int width = heif_image_get_width(image.get(), heif_channel_interleaved);
        const int height = heif_image_get_height(image.get(), heif_channel_interleaved);
        size_t stride = 0;
        const uint8_t *plane =
            heif_image_get_plane_readonly2(image.get(), heif_channel_interleaved, &stride);
        if (plane && width > 0 && height > 0) {
            result = QImage(width, height, QImage::Format_RGB888);
            const size_t rowBytes = static_cast<size_t>(width) * 3;
            for (int row = 0; row < height; ++row) {
                std::memcpy(result.scanLine(row), plane + static_cast<size_t>(row) * stride,
                            rowBytes);
            }
        }
    }

    if (!result.isNull() && maxSize > 0
        && (result.width() > maxSize || result.height() > maxSize)) {
        result = result.scaled(maxSize, maxSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return result;
}

// A cached frame is usable if it exists, is non-empty and has the PNG signature.
bool isUsableCachedFrame(const QString &filePath)
{
    QFile file(filePath);
    if (!file.exists() || file.size() <= 0 || !file.open(QIODevice::ReadOnly)) {
        return false;
    }
    static const QByteArray pngSignature = QByteArray::fromHex("89504e470d0a1a0a");
    return file.read(pngSignature.size()) == pngSignature;
}

// Bump the modification time so the cache cap evicts the least recently used
// frames first.
void touchCachedFrame(const QString &filePath)
{
    QFile file(filePath);
    if (file.open(QIODevice::ReadWrite)) {
        file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    }
}

// Write the PNG to a temp file and rename it into place so an aborted write
// can never leave a truncated file that a later run would reuse.
bool saveFrameAtomically(const QImage &image, const QString &filePath)
{
    const QString temporaryPath = filePath + QStringLiteral(".tmp");
    if (!image.save(temporaryPath, "PNG")) {
        QFile::remove(temporaryPath);
        return false;
    }
    QFile::remove(filePath);
    if (!QFile::rename(temporaryPath, filePath)) {
        QFile::remove(temporaryPath);
        return false;
    }
    return true;
}

} // namespace

DynamicWallpaper::DynamicWallpaper(QObject *parent)
    : QObject(parent)
{
    // TODO: time mode -> minute-resolution timer is fine; solar mode will need
    // sun-position updates via QtPositioning instead of a fixed cadence.
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &DynamicWallpaper::advance);
    timer->start(60'000);
}

QUrl DynamicWallpaper::source() const { return m_source; }
DynamicWallpaper::Mode DynamicWallpaper::mode() const { return m_mode; }
DynamicSnapshot DynamicWallpaper::snapshot() const { return m_snapshot; }
int DynamicWallpaper::frameCount() const { return m_frameCount; }
QJsonArray DynamicWallpaper::schedule() const { return m_schedule; }
QString DynamicWallpaper::error() const { return m_error; }

void DynamicWallpaper::setError(const QString &error)
{
    if (m_error == error) {
        return;
    }
    m_error = error;
    emit errorChanged();
}

QString DynamicWallpaper::cacheDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
        + QStringLiteral("/kde-dynamic-wallpaper");
}

QString DynamicWallpaper::frameCachePath(int index, int maxSize) const
{
    const QString sourceHash = QString::number(qHash(m_source.toLocalFile()), 16);
    return QStringLiteral("%1/%2-%3-%4.png")
        .arg(cacheDir(), sourceHash, QString::number(index), QString::number(maxSize));
}

void DynamicWallpaper::pruneCache()
{
    QDir dir(cacheDir());
    if (!dir.exists()) {
        return;
    }

    const QFileInfoList entries = dir.entryInfoList({QStringLiteral("*.png")}, QDir::Files);
    qint64 totalBytes = 0;
    for (const QFileInfo &entry : entries) {
        totalBytes += entry.size();
    }
    if (totalBytes <= kMaxCacheBytes) {
        return;
    }

    // Keep caches of other wallpapers too (reused on activity switch); evict
    // the least recently modified files until the total is under the cap.
    QFileInfoList oldestFirst = entries;
    std::sort(oldestFirst.begin(), oldestFirst.end(),
              [](const QFileInfo &left, const QFileInfo &right) {
                  return left.lastModified() < right.lastModified();
              });
    for (const QFileInfo &entry : oldestFirst) {
        if (totalBytes <= kMaxCacheBytes) {
            break;
        }
        totalBytes -= entry.size();
        QFile::remove(entry.absoluteFilePath());
    }
}

QUrl DynamicWallpaper::frameUrl(int index)
{
    if (m_frameUrls.contains(index)) {
        return m_frameUrls.value(index);
    }
    if (m_source.isEmpty()) {
        return {};
    }

    const int maxSize = screenAwareMaxFrameSize();
    const QString filePath = frameCachePath(index, maxSize);
    if (isUsableCachedFrame(filePath)) {
        touchCachedFrame(filePath);
        const QUrl url = QUrl::fromLocalFile(filePath);
        m_frameUrls.insert(index, url);
        return url;
    }

    const QByteArray path = QFile::encodeName(m_source.toLocalFile());
    const QImage image = decodeFrame(path, index, maxSize);
    if (image.isNull()) {
        return {};
    }
    QDir().mkpath(cacheDir());
    if (!saveFrameAtomically(image, filePath)) {
        return {};
    }

    const QUrl url = QUrl::fromLocalFile(filePath);
    m_frameUrls.insert(index, url);
    return url;
}

void DynamicWallpaper::ensureTargetFrames()
{
    if (m_targetBottom < 0 || m_targetTop < 0) {
        return;
    }

    const int maxSize = screenAwareMaxFrameSize();
    for (const int index : {m_targetBottom, m_targetTop}) {
        if (m_frameUrls.contains(index)) {
            continue;
        }
        const QString filePath = frameCachePath(index, maxSize);
        if (isUsableCachedFrame(filePath)) {
            touchCachedFrame(filePath);
            m_frameUrls.insert(index, QUrl::fromLocalFile(filePath));
        }
    }

    if (m_frameUrls.contains(m_targetBottom) && m_frameUrls.contains(m_targetTop)) {
        return;
    }
    if (m_decodingIndex >= 0) {
        // A serialised decode is in flight; it will call back into here.
        return;
    }

    const int nextIndex = !m_frameUrls.contains(m_targetBottom) ? m_targetBottom : m_targetTop;
    startDecode(nextIndex);
}

void DynamicWallpaper::startDecode(int index)
{
    m_decodingIndex = index;

    const int maxSize = screenAwareMaxFrameSize();
    const QByteArray path = QFile::encodeName(m_source.toLocalFile());
    const QString directory = cacheDir();
    const QString filePath = frameCachePath(index, maxSize);
    const quint64 generation = m_generation;

    auto *watcher = new QFutureWatcher<QUrl>(this);
    connect(watcher, &QFutureWatcher<QUrl>::finished, this,
            [this, watcher, index, generation]() {
                watcher->deleteLater();
                if (generation != m_generation) {
                    return;
                }
                m_decodingIndex = -1;
                const QUrl url = watcher->result();
                if (!url.isEmpty()) {
                    m_frameUrls.insert(index, url);
                }
                ensureTargetFrames();
                tryApplySnapshot();
            });

    // Decode off the GUI thread: a single 8K frame takes seconds on ARM.
    // Decodes are serialised (one in flight) to halve the transient 8K peak.
    watcher->setFuture(QtConcurrent::run([path, index, directory, filePath, maxSize]() -> QUrl {
        QDir().mkpath(directory);
        const QImage image = decodeFrame(path, index, maxSize);
        if (image.isNull() || !saveFrameAtomically(image, filePath)) {
            return {};
        }
        return QUrl::fromLocalFile(filePath);
    }));
}

void DynamicWallpaper::tryApplySnapshot()
{
    if (m_targetBottom < 0 || m_targetTop < 0) {
        return;
    }
    if (!m_frameUrls.contains(m_targetBottom) || !m_frameUrls.contains(m_targetTop)) {
        return;
    }

    m_snapshot.bottom = m_frameUrls.value(m_targetBottom);
    m_snapshot.top = m_frameUrls.value(m_targetTop);
    m_snapshot.blendFactor = m_targetBlend;
    emit snapshotChanged();
}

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
    ++m_generation;
    m_frameCount = 0;
    m_schedule = {};
    m_frameUrls.clear();
    m_decodingIndex = -1;
    m_targetBottom = -1;
    m_targetTop = -1;
    setError({});

    if (m_source.isEmpty() || !m_source.isLocalFile()
        || !QFileInfo::exists(m_source.toLocalFile())) {
        setError(QStringLiteral("Wallpaper not found: %1").arg(m_source.toString()));
        emit frameCountChanged();
        emit scheduleChanged();
        return;
    }

    const QByteArray path = QFile::encodeName(m_source.toLocalFile());
    HeifContext context(heif_context_alloc(), heif_context_free);
    if (heif_context_read_from_file(context.get(), path.constData(), nullptr).code
        != heif_error_Ok) {
        setError(QStringLiteral("Cannot read wallpaper: %1").arg(m_source.toString()));
        emit frameCountChanged();
        emit scheduleChanged();
        return;
    }

    m_frameCount = heif_context_get_number_of_top_level_images(context.get());
    pruneCache();

    // Decode the schedule from the XMP `apple_desktop:h24` binary plist.
    heif_image_handle *rawHandle = nullptr;
    heif_context_get_primary_image_handle(context.get(), &rawHandle);
    HeifImageHandle handle(rawHandle, heif_image_handle_release);
    const QByteArray xmpBlock = handle ? readXmpBlock(handle.get()) : QByteArray();
    if (!xmpBlock.isEmpty()) {
        static const QRegularExpression schedulePattern(
            QStringLiteral("apple_desktop:h24=\"([^\"]+)\""));
        const auto match = schedulePattern.match(QString::fromUtf8(xmpBlock));
        if (match.hasMatch()) {
            const QByteArray schedulePlist = QByteArray::fromBase64(match.captured(1).toLatin1());
            m_schedule = parseSchedule(schedulePlist);
        }
    }

    emit frameCountChanged();
    emit scheduleChanged();
    advance();
}

void DynamicWallpaper::advance()
{
    if (m_schedule.isEmpty()) {
        return;
    }

    const double dayFraction = QTime::currentTime().msecsSinceStartOfDay() / 1000.0 / 86400.0;
    const Schedule::Selection selection =
        Schedule::select(Schedule::sortedSlots(m_schedule), dayFraction);

    m_targetBottom = selection.bottomIndex;
    m_targetTop = selection.topIndex;
    m_targetBlend = selection.blendFactor;

    ensureTargetFrames();
    tryApplySnapshot();
}
