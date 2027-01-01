#include "dynamicwallpaper.h"

#include <libheif/heif.h>
#include <plist/plist.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

#include <cstring>
#include <vector>

namespace {

constexpr int kMaxFrameSize = 2560;

// Return the raw XMP block from a HEIF image handle. HEIF stores XMP either as
// a "XMP"-typed block or a "mime"-typed block with content "application/rdf+xml".
QByteArray readXmpBlock(heif_image_handle *handle)
{
    const int count = heif_image_handle_get_number_of_metadata_blocks(handle, nullptr);
    if (count <= 0) {
        return {};
    }
    std::vector<heif_item_id> ids(static_cast<size_t>(count));
    heif_image_handle_get_list_of_metadata_block_IDs(handle, nullptr, ids.data(), count);

    for (const heif_item_id id : ids) {
        const char *type = heif_image_handle_get_metadata_type(handle, id);
        const char *contentType = heif_image_handle_get_metadata_content_type(handle, id);
        const bool isXmp = (type && std::strcmp(type, "XMP") == 0)
            || (contentType && std::strcmp(contentType, "application/rdf+xml") == 0);
        if (!isXmp) {
            continue;
        }
        const size_t size = heif_image_handle_get_metadata_size(handle, id);
        QByteArray data(static_cast<qsizetype>(size), Qt::Uninitialized);
        if (heif_image_handle_get_metadata(handle, id, data.data()).code == heif_error_Ok) {
            return data;
        }
    }
    return {};
}

// Parse a binary plist (the decoded `apple_desktop:h24` payload) into a `ti`
// schedule array: [{ "t": day fraction 0..1, "i": frame index }, ...].
QJsonArray parseSchedule(const QByteArray &bplist)
{
    plist_t root = nullptr;
    plist_from_bin(bplist.constData(), static_cast<uint32_t>(bplist.size()), &root);
    if (!root) {
        return {};
    }

    QJsonArray out;
    if (plist_t ti = plist_dict_get_item(root, "ti")) {
        const uint32_t n = plist_array_get_size(ti);
        for (uint32_t i = 0; i < n; ++i) {
            const plist_t entry = plist_array_get_item(ti, i);
            const plist_t tNode = plist_dict_get_item(entry, "t");
            const plist_t iNode = plist_dict_get_item(entry, "i");
            double t = 0.0;
            uint64_t index = 0;
            plist_get_real_val(tNode, &t);
            plist_get_uint_val(iNode, &index);

            QJsonObject o;
            o.insert(QStringLiteral("t"), t);
            o.insert(QStringLiteral("i"), static_cast<qint64>(index));
            out.append(o);
        }
    }
    plist_free(root);
    return out;
}

// Decode one frame (top-level image at `index`) to RGB and scale it down to
// `maxSize` so we never keep full 8K frames in memory.
QImage decodeFrame(const QByteArray &path, int index, int maxSize)
{
    heif_context *ctx = heif_context_alloc();
    if (heif_context_read_from_file(ctx, path.constData(), nullptr).code != heif_error_Ok) {
        heif_context_free(ctx);
        return {};
    }

    const int count = heif_context_get_number_of_top_level_images(ctx);
    if (index < 0 || index >= count) {
        heif_context_free(ctx);
        return {};
    }
    std::vector<heif_item_id> ids(static_cast<size_t>(count));
    heif_context_get_list_of_top_level_image_IDs(ctx, ids.data(), count);

    heif_image_handle *handle = nullptr;
    heif_context_get_image_handle(ctx, ids[static_cast<size_t>(index)], &handle);
    if (!handle) {
        heif_context_free(ctx);
        return {};
    }

    QImage result;
    heif_image *img = nullptr;
    if (heif_decode_image(handle, &img, heif_colorspace_RGB,
                          heif_chroma_interleaved_RGB, nullptr).code == heif_error_Ok
        && img) {
        const int w = heif_image_get_width(img, heif_channel_interleaved);
        const int h = heif_image_get_height(img, heif_channel_interleaved);
        size_t stride = 0;
        const uint8_t *plane =
            heif_image_get_plane_readonly2(img, heif_channel_interleaved, &stride);
        if (plane && w > 0 && h > 0) {
            result = QImage(w, h, QImage::Format_RGB888);
            const size_t rowBytes = static_cast<size_t>(w) * 3;
            for (int y = 0; y < h; ++y) {
                std::memcpy(result.scanLine(y), plane + static_cast<size_t>(y) * stride, rowBytes);
            }
        }
        heif_image_release(img);
    }
    heif_image_handle_release(handle);
    heif_context_free(ctx);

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
    const QImage img = decodeFrame(path, index, kMaxFrameSize);
    if (img.isNull()) {
        return {};
    }

    const QString dir = cacheDir();
    QDir().mkpath(dir);
    const QString key = QString::number(qHash(m_source.toLocalFile()), 16);
    const QString file = QStringLiteral("%1/%2-%3.png").arg(dir, key, QString::number(index));
    if (!img.save(file, "PNG")) {
        return {};
    }

    const QUrl url = QUrl::fromLocalFile(file);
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
    m_schedule = QJsonArray();
    m_frameUrls.clear();

    const QByteArray path = QFile::encodeName(m_source.toLocalFile());
    heif_context *ctx = heif_context_alloc();
    if (heif_context_read_from_file(ctx, path.constData(), nullptr).code != heif_error_Ok) {
        heif_context_free(ctx);
        emit frameCountChanged();
        emit scheduleChanged();
        return;
    }

    m_frameCount = heif_context_get_number_of_top_level_images(ctx);

    // Decode the schedule from the XMP `apple_desktop:h24` binary plist.
    heif_image_handle *handle = nullptr;
    heif_context_get_primary_image_handle(ctx, &handle);
    const QByteArray xmp = handle ? readXmpBlock(handle) : QByteArray();
    if (!xmp.isEmpty()) {
        static const QRegularExpression h24(QStringLiteral("apple_desktop:h24=\"([^\"]+)\""));
        const auto match = h24.match(QString::fromUtf8(xmp));
        if (match.hasMatch()) {
            const QByteArray bplist = QByteArray::fromBase64(match.captured(1).toLatin1());
            m_schedule = parseSchedule(bplist);
        }
    }
    heif_image_handle_release(handle);
    heif_context_free(ctx);

    emit frameCountChanged();
    emit scheduleChanged();
    advance();
}

void DynamicWallpaper::advance()
{
    // TODO: map "now" to the two surrounding `ti` entries and a blend factor.
    //
    // Time mode:  day fraction = (seconds since local midnight) / 86400,
    //             walk m_schedule to find surrounding (t, i), set snapshot.
    // Solar mode: QtPositioning sun azimuth/elevation -> nearest `si` entries.
    //
    // Frame decode is on-demand here (libheif) to avoid holding 16×8K frames
    // in memory; expose via a QQuickImageProvider or cached temp files.
}
