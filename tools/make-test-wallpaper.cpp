// make-test-wallpaper — generate a macOS dynamic wallpaper (.heic) with a
// per-frame glyph, so the schedule and cross-fade alignment can be tested.
//
// Each frame is a distinct background colour with a fixed white border (the
// border stays single if the two cross-faded layers are pixel-aligned) and a
// centred label "FRAME n / t=…". The h24 schedule is time-of-day (ti) with 16
// evenly spaced slots; `ap` is { dark: 15, light: 7 }.
//
// Build (Void / Qt6):
//   g++ -std=gnu++17 -fPIC tools/make-test-wallpaper.cpp -o make-test-wallpaper \
//     -isystem /usr/include/qt6 -isystem /usr/include/qt6/QtCore -isystem /usr/include/qt6/QtGui \
//     $(pkg-config --cflags --libs Qt6Core Qt6Gui libheif libplist-2.0)
//
// Usage:
//   ./make-test-wallpaper /tmp/time-test.heic
#include <libheif/heif.h>
#include <plist/plist.h>

#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QFont>

#include <QByteArray>
#include <QString>

#include <cstdio>
#include <cstring>
#include <memory>

namespace {
constexpr int kFrames = 16;
constexpr int kWidth = 640;
constexpr int kHeight = 360;

using HeifContext = std::unique_ptr<heif_context, decltype(&heif_context_free)>;

QImage makeFrame(int index)
{
    const double t = static_cast<double>(index) / kFrames;
    QImage image(kWidth, kHeight, QImage::Format_RGB888);
    QPainter painter(&image);

    painter.fillRect(image.rect(), QColor::fromHsv(index * 360 / kFrames, 200, 210));

    // Fixed border — doubles up if the two cross-faded layers are misaligned.
    painter.setPen(QPen(Qt::white, 6));
    painter.drawRect(image.rect().adjusted(3, 3, -3, -3));

    QFont font = painter.font();
    font.setPixelSize(48);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(image.rect(), Qt::AlignCenter,
                     QStringLiteral("FRAME %1\nt = %2").arg(index).arg(t, 0, 'f', 2));

    painter.end();
    return image;
}

bool encodeFrame(heif_context *ctx, heif_encoder *encoder, const QImage &image,
                 heif_image_handle **outHandle)
{
    heif_image *heif = nullptr;
    if (heif_image_create(kWidth, kHeight, heif_colorspace_RGB, heif_chroma_interleaved_RGB, &heif)
            .code != heif_error_Ok) {
        return false;
    }
    heif_image_add_plane(heif, heif_channel_interleaved, kWidth, kHeight, 8);

    int stride = 0;
    uint8_t *plane = heif_image_get_plane(heif, heif_channel_interleaved, &stride);
    if (!plane) {
        heif_image_release(heif);
        return false;
    }
    const int rowBytes = kWidth * 3;
    for (int y = 0; y < kHeight; ++y) {
        std::memcpy(plane + static_cast<size_t>(y) * stride, image.constScanLine(y),
                    static_cast<size_t>(rowBytes));
    }

    const heif_error error = heif_context_encode_image(ctx, heif, encoder, nullptr, outHandle);
    heif_image_release(heif);
    return error.code == heif_error_Ok;
}

QByteArray makeXmp()
{
    plist_t root = plist_new_dict();
    plist_t ti = plist_new_array();
    for (int i = 0; i < kFrames; ++i) {
        plist_t entry = plist_new_dict();
        plist_dict_set_item(entry, "t", plist_new_real(static_cast<double>(i) / kFrames));
        plist_dict_set_item(entry, "i", plist_new_uint(static_cast<uint64_t>(i)));
        plist_array_append_item(ti, entry);
    }
    plist_dict_set_item(root, "ti", ti);

    plist_t ap = plist_new_dict();
    plist_dict_set_item(ap, "d", plist_new_uint(15));
    plist_dict_set_item(ap, "l", plist_new_uint(7));
    plist_dict_set_item(root, "ap", ap);

    char *bin = nullptr;
    uint32_t length = 0;
    plist_to_bin(root, &bin, &length);
    const QByteArray bplist(bin, static_cast<int>(length));
    plist_to_bin_free(bin);
    plist_free(root);

    const QByteArray b64 = bplist.toBase64();
    return QByteArrayLiteral(
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
        "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description rdf:about=\"\" "
        "xmlns:apple_desktop=\"http://ns.apple.com/namespace/1.0/\" "
        "apple_desktop:h24=\"") + b64 + QByteArrayLiteral("\"/>"
        "</rdf:RDF></x:xmpmeta>");
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <output.heic>\n", argv[0]);
        return 2;
    }
    const char *output = argv[1];

    HeifContext ctx(heif_context_alloc(), heif_context_free);
    heif_encoder *encoder = nullptr;
    if (heif_context_get_encoder_for_format(ctx.get(), heif_compression_HEVC, &encoder).code
        != heif_error_Ok) {
        std::fprintf(stderr, "no HEVC encoder\n");
        return 1;
    }

    heif_image_handle *primary = nullptr;
    for (int i = 0; i < kFrames; ++i) {
        const QImage image = makeFrame(i);
        heif_image_handle *handle = nullptr;
        if (!encodeFrame(ctx.get(), encoder, image, &handle)) {
            std::fprintf(stderr, "encode frame %d failed\n", i);
            heif_encoder_release(encoder);
            return 1;
        }
        if (i == 0) {
            heif_context_set_primary_image(ctx.get(), handle);
            primary = handle;
        }
    }

    const QByteArray xmp = makeXmp();
    heif_context_add_XMP_metadata(ctx.get(), primary, xmp.constData(), xmp.size());
    heif_encoder_release(encoder);

    if (heif_context_write_to_file(ctx.get(), output).code != heif_error_Ok) {
        std::fprintf(stderr, "write failed\n");
        return 1;
    }
    std::printf("wrote %s (%d frames)\n", output, kFrames);
    return 0;
}
