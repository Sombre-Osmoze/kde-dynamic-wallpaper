#include "dynamicwallpaper.h"
#include "schedule.h"

#include <libheif/heif.h>
#include <plist/plist.h>

#include <QByteArray>
#include <QColorSpace>
#include <QDateTime>
#include <QDebug>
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

// Largest physical screen size across all screens (device pixels). Frames are
// scaled to cover this so PreserveAspectCrop never has to upscale them.
QSize screenAwareFrameSize()
{
    QSize size;
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        const QList<QScreen *> screens = app->screens();
        for (QScreen *screen : screens) {
            const QSize physical = screen->size() * screen->devicePixelRatio();
            size.setWidth(std::max(size.width(), physical.width()));
            size.setHeight(std::max(size.height(), physical.height()));
        }
    }
    if (size.isEmpty()) {
        size = QSize(kFallbackFrameSize, kFallbackFrameSize);
    }
    return size;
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

// Read the HEIC colour profile (embedded ICC preferred, else nclx) and map it
// to a QColorSpace. Returns an invalid QColorSpace when the file carries none.
QColorSpace heifColorSpace(const heif_image *image, const heif_image_handle *handle)
{
    size_t iccSize = heif_image_get_raw_color_profile_size(image);
    if (iccSize == 0 && handle) {
        iccSize = heif_image_handle_get_raw_color_profile_size(handle);
    }
    if (iccSize > 0) {
        QByteArray icc(static_cast<qsizetype>(iccSize), Qt::Uninitialized);
        heif_error error = heif_image_get_raw_color_profile(image, icc.data());
        if (error.code != heif_error_Ok && handle) {
            error = heif_image_handle_get_raw_color_profile(handle, icc.data());
        }
        if (error.code == heif_error_Ok) {
            const QColorSpace space = QColorSpace::fromIccProfile(icc);
            if (space.isValid()) {
                return space;
            }
        }
    }

    heif_color_profile_nclx *nclx = nullptr;
    if (heif_image_get_nclx_color_profile(image, &nclx).code != heif_error_Ok) {
        nclx = nullptr;
    }
    if (!nclx && handle
        && heif_image_handle_get_nclx_color_profile(handle, &nclx).code != heif_error_Ok) {
        nclx = nullptr;
    }
    if (!nclx) {
        return {};
    }

    using Primaries = QColorSpace::Primaries;
    using Transfer = QColorSpace::TransferFunction;
    Primaries primaries = Primaries::SRgb;  // unspecified / BT.709 / BT.601
    switch (nclx->color_primaries) {
    case heif_color_primaries_ITU_R_BT_2020_2_and_2100_0:
        primaries = Primaries::Bt2020;
        break;
    case heif_color_primaries_SMPTE_RP_431_2:  // DCI-P3 (DCI white)
    case heif_color_primaries_SMPTE_EG_432_1:  // Display P3 (D65)
        primaries = Primaries::DciP3D65;
        break;
    default:
        break;
    }

    Transfer transfer = Transfer::SRgb;  // unspecified / BT.709 / BT.601
    switch (nclx->transfer_characteristics) {
    case heif_transfer_characteristic_linear:
        transfer = Transfer::Linear;
        break;
    case heif_transfer_characteristic_ITU_R_BT_2020_2_10bit:
    case heif_transfer_characteristic_ITU_R_BT_2020_2_12bit:
        transfer = Transfer::Bt2020;
        break;
    case heif_transfer_characteristic_ITU_R_BT_2100_0_PQ:
        transfer = Transfer::St2084;
        break;
    case heif_transfer_characteristic_ITU_R_BT_2100_0_HLG:
        transfer = Transfer::Hlg;
        break;
    default:
        break;
    }

    const QColorSpace space(primaries, transfer);
    heif_nclx_color_profile_free(nclx);
    return space;
}

// Decode one frame (top-level image at `index`) to RGB and scale it to cover
// `targetSize` (KeepAspectRatioByExpanding) so we never keep full 8K frames in
// memory and the wallpaper is never upscaled. Safe to call off the GUI thread
// (each call has its own libheif context).
QImage decodeFrame(const QByteArray &path, int index, const QSize &targetSize)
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
        if (!result.isNull()) {
            const QColorSpace sourceSpace = heifColorSpace(image.get(), handle.get());
            if (sourceSpace.isValid()) {
                const QColorSpace srgb(QColorSpace::SRgb);
                if (sourceSpace != srgb) {
                    result.setColorSpace(sourceSpace);
                    result.convertToColorSpace(srgb);
                } else {
                    result.setColorSpace(srgb);
                }
            }
        }
    }

    if (!result.isNull() && !targetSize.isEmpty()
        && (result.width() > targetSize.width() || result.height() > targetSize.height())) {
        result = result.scaled(targetSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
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

QString DynamicWallpaper::source() const { return m_source; }
DynamicWallpaper::Mode DynamicWallpaper::mode() const { return m_mode; }
bool DynamicWallpaper::crossfade() const { return m_crossfade; }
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
    if (!m_error.isEmpty()) {
        qWarning() << "kde-dynamic-wallpaper:" << m_error;
    }
    emit errorChanged();
}

QString DynamicWallpaper::cacheDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
        + QStringLiteral("/kde-dynamic-wallpaper");
}

// Accepts a plain local path (spaces and special characters preserved as-is),
// a file:// URL (percent-decoded), or a ~/… path.
QString DynamicWallpaper::localFilePath() const
{
    if (m_source.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        return QUrl(m_source).toLocalFile();
    }
    if (m_source.startsWith(QStringLiteral("~/"))) {
        return QDir::homePath() + m_source.mid(1);
    }
    return m_source;
}

QString DynamicWallpaper::frameCachePath(int index, const QSize &size) const
{
    const QString sourceHash = QString::number(qHash(localFilePath()), 16);
    return QStringLiteral("%1/%2-%3-%4x%5.png")
        .arg(cacheDir(), sourceHash, QString::number(index), QString::number(size.width()),
             QString::number(size.height()));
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

    const QSize frameSize = screenAwareFrameSize();
    const QString filePath = frameCachePath(index, frameSize);
    if (isUsableCachedFrame(filePath)) {
        touchCachedFrame(filePath);
        const QUrl url = QUrl::fromLocalFile(filePath);
        m_frameUrls.insert(index, url);
        return url;
    }

    const QByteArray path = QFile::encodeName(localFilePath());
    const QImage image = decodeFrame(path, index, frameSize);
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

    const QSize frameSize = screenAwareFrameSize();
    for (const int index : {m_targetBottom, m_targetTop}) {
        if (m_frameUrls.contains(index)) {
            continue;
        }
        const QString filePath = frameCachePath(index, frameSize);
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

    const QSize frameSize = screenAwareFrameSize();
    const QByteArray path = QFile::encodeName(localFilePath());
    const QString directory = cacheDir();
    const QString filePath = frameCachePath(index, frameSize);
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
    watcher->setFuture(QtConcurrent::run([path, index, directory, filePath, frameSize]() -> QUrl {
        QDir().mkpath(directory);
        const QImage image = decodeFrame(path, index, frameSize);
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

void DynamicWallpaper::setSource(const QString &source)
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

void DynamicWallpaper::setCrossfade(bool crossfade)
{
    if (m_crossfade == crossfade) {
        return;
    }
    m_crossfade = crossfade;
    emit crossfadeChanged();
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

    // Clear the current image so the old wallpaper isn't shown while the new
    // one decodes.
    m_snapshot.bottom = QUrl();
    m_snapshot.top = QUrl();
    m_snapshot.blendFactor = 0.0;
    emit snapshotChanged();

    if (m_source.isEmpty() || localFilePath().isEmpty()
        || !QFileInfo::exists(localFilePath())) {
        setError(QStringLiteral("Wallpaper not found: %1").arg(m_source));
        emit frameCountChanged();
        emit scheduleChanged();
        return;
    }

    const QByteArray path = QFile::encodeName(localFilePath());
    HeifContext context(heif_context_alloc(), heif_context_free);
    if (heif_context_read_from_file(context.get(), path.constData(), nullptr).code
        != heif_error_Ok) {
        setError(QStringLiteral("Cannot read wallpaper: %1").arg(m_source));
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

    if (m_crossfade) {
        m_targetBottom = selection.bottomIndex;
        m_targetTop = selection.topIndex;
        m_targetBlend = selection.blendFactor;
    } else {
        // Snap to the nearest frame — no blending, so misaligned wallpapers
        // don't show a double-exposure.
        const int nearest =
            selection.blendFactor < 0.5 ? selection.bottomIndex : selection.topIndex;
        m_targetBottom = nearest;
        m_targetTop = nearest;
        m_targetBlend = 0.0;
    }

    ensureTargetFrames();
    tryApplySnapshot();
}
