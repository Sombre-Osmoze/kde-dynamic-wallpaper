#include "dynamicwallpaper.h"

#include <libheif/heif.h>
#include <plist/plist.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#include <cstring>
#include <memory>
#include <vector>

namespace {

constexpr int kMaxFrameSize = 2560;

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
// `maxSize` so we never keep full 8K frames in memory.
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

QUrl DynamicWallpaper::frameUrl(int index)
{
    if (m_frameUrls.contains(index)) {
        return m_frameUrls.value(index);
    }
    if (m_source.isEmpty()) {
        return {};
    }

    const QByteArray path = QFile::encodeName(m_source.toLocalFile());
    const QImage image = decodeFrame(path, index, kMaxFrameSize);
    if (image.isNull()) {
        return {};
    }

    const QString directory = cacheDir();
    QDir().mkpath(directory);
    const QString sourceHash = QString::number(qHash(m_source.toLocalFile()), 16);
    const QString filePath =
        QStringLiteral("%1/%2-%3.png").arg(directory, sourceHash, QString::number(index));
    if (!image.save(filePath, "PNG")) {
        return {};
    }

    const QUrl url = QUrl::fromLocalFile(filePath);
    m_frameUrls.insert(index, url);
    return url;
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
    m_frameCount = 0;
    m_schedule = {};
    m_frameUrls.clear();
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
    // TODO: map "now" to the two surrounding `ti` entries and a blend factor.
    //
    // `ti` is NOT sorted by `t` (e.g. [0.1875, 0.0, 0.2292, ...]) — sort/scan by
    // time and handle the midnight wraparound, or the blend factor is wrong.
    // Time mode: day fraction = (seconds since local midnight) / 86400, find
    //            surrounding (t, i), set snapshot.
    // Solar mode: QtPositioning sun azimuth/elevation -> nearest `si` entries.
    //
    // Frame decode is slow (~4s per 8K frame), so never call frameUrl() on the
    // GUI thread here: move it to a worker (QtConcurrent) / QQuickImageProvider
    // with decode-ahead before wiring advance() to the snapshot.
}
