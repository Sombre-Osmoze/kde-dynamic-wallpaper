#include "dynamicwallpaper.h"

#include <libheif/heif.h>
#include <plist/plist.h>

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTimer>

#include <cstring>
#include <vector>

namespace {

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
