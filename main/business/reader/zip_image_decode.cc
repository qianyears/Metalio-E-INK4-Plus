#include <algorithm>
#include <cstring>
#include <esp_log.h>
#include "zip_image_decode.h"
#include "reader_types.h"
#include "infra/image/image_stream.h"

static constexpr const char* TAG = "ZipImage";

static size_t ReadZipImage(void* context, uint8_t* bytes, size_t count) {
    auto& zip = *static_cast<ZipReader*>(context);
    if (bytes) {
        return zip.EntryStreamRead(bytes, count);
    }
    uint8_t discard[64];
    size_t consumed = 0;
    while (consumed < count) {
        const size_t got = zip.EntryStreamRead(discard, std::min(count - consumed, sizeof(discard)));
        if (!got) {
            break;
        }
        consumed += got;
    }
    return consumed;
}

bool DecodeZipEntryImageToL8(ZipReader& zip, const char* entry_name, int max_w, int max_h, RasterImage& out,
                             const std::atomic<bool>* abort) {
    out.Reset();
    auto* context = const_cast<std::atomic<bool>*>(abort);
    if (!entry_name || max_w <= 0 || max_h <= 0 || ReaderImageCancelled(context) || !zip.OpenEntryStream(entry_name)) {
        return false;
    }
    uint8_t head[8];
    if (zip.EntryStreamRead(head, sizeof(head)) != sizeof(head) || ReaderImageCancelled(context)) {
        zip.CloseEntryStream();
        return false;
    }
    // 重新打开会关闭当前流并从条目起点读取。
    if (!zip.OpenEntryStream(entry_name)) {
        return false;
    }
    const ImageDecodeInput input{&zip, ReadZipImage};
    bool ok = false;
    if (head[0] == 0xFF && head[1] == 0xD8) {
        ok = DecodeJpegStreamToL8(input, max_w, max_h, out, ReaderImageCancelled, context);
        if (!ok && !ReaderImageCancelled(context) && zip.OpenEntryStream(entry_name)) {
            const size_t size = zip.EntryStreamUncompSize();
            ok = size <= 4 * 1024 * 1024 &&
                 DecodeBufferedImageToL8(input, size, max_w, max_h, out, ReaderImageCancelled, context);
        }
    } else if (std::memcmp(head, "\x89PNG\r\n\x1a\n", 8) == 0) {
        ok = DecodePngStreamToL8(input, max_w, max_h, out, ReaderImageCancelled, context);
    } else {
        ESP_LOGW(TAG, "operation=decode_zip result=unsupported");
    }
    if (zip.EntryStreamError() || ReaderImageCancelled(context)) {
        if (zip.EntryStreamError()) {
            ESP_LOGW(TAG, "operation=decode_zip result=read_error");
        }
        out.Reset();
        std::vector<uint8_t>().swap(out.pixels);
        ok = false;
    }
    zip.CloseEntryStream();
    return ok;
}
