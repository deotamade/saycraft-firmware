/* SPDX-License-Identifier: Apache-2.0 */
#include "opus_ogg.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "encoder/impl/esp_opus_enc.h"
#include "esp_heap_caps.h"
#include "esp_random.h"

enum { FRAME = 320, GRANULES = 960, PRESKIP = 312, PACKET_MAX = 1275 };

static void le(uint8_t *out, uint64_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        out[i] = value & 255;
        value >>= 8;
    }
}

static size_t page(uint8_t *out, const void *packet, size_t size, uint32_t serial,
                   uint32_t sequence, uint64_t granule, uint8_t flags)
{
    size_t segments = size / 255 + 1;
    size_t total = 27 + segments + size;
    memcpy(out, "OggS", 4);
    out[4] = 0;
    out[5] = flags;
    le(out + 6, granule, 8);
    le(out + 14, serial, 4);
    le(out + 18, sequence, 4);
    memset(out + 22, 0, 4);
    out[26] = segments;
    memset(out + 27, 255, segments - 1);
    out[26 + segments] = size % 255;
    memcpy(out + 27 + segments, packet, size);
    uint32_t crc = 0;
    for (size_t i = 0; i < total; ++i) {
        crc ^= (uint32_t)out[i] << 24;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc << 1) ^ ((crc & 0x80000000u) ? 0x04c11db7u : 0);
    }
    le(out + 22, crc, 4);
    return total;
}

esp_err_t opus_ogg_encode(const int16_t *pcm, size_t count, uint8_t **out, size_t *size)
{
    esp_opus_enc_config_t config = ESP_OPUS_ENC_CONFIG_DEFAULT();
    config.sample_rate = 16000;
    config.channel = 1;
    config.bits_per_sample = 16;
    config.bitrate = 16000;
    config.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_20_MS;
    config.application_mode = ESP_OPUS_ENC_APPLICATION_VOIP;
    config.enable_vbr = false;
    config.complexity = 0;

    void *encoder = NULL;
    if (esp_opus_enc_open(&config, sizeof(config), &encoder) != ESP_AUDIO_ERR_OK)
        return ESP_FAIL;

    /* A 20 ms CBR packet at 16 kb/s is 40 bytes. Reserve space for frame headers. */
    enum { CBR_PAGE = 80 };
    size_t frames = (count + PRESKIP / 3 + FRAME - 1) / FRAME;
    uint8_t *buffer = heap_caps_malloc(128 + frames * CBR_PAGE, MALLOC_CAP_SPIRAM);
    esp_err_t result = buffer ? ESP_FAIL : ESP_ERR_NO_MEM;
    if (!buffer) goto finish;
    uint32_t serial = esp_random();
    uint8_t head[19] = "OpusHead";
    head[8] = head[9] = 1;
    le(head + 10, PRESKIP, 2);
    le(head + 12, 16000, 4);
    const uint8_t tags[16] = "OpusTags";
    size_t used = page(buffer, head, sizeof(head), serial, 0, 0, 2);
    used += page(buffer + used, tags, sizeof(tags), serial, 1, 0, 0);
    for (size_t i = 0; i < frames; ++i) {
        int16_t input[FRAME] = {0};
        size_t offset = i * FRAME;
        if (offset < count) {
            size_t available = count - offset;
            memcpy(input, pcm + offset, (available < FRAME ? available : FRAME) * sizeof(*pcm));
        }
        uint8_t packet[PACKET_MAX];
        esp_audio_enc_in_frame_t in = {.buffer = (uint8_t *)input, .len = sizeof(input)};
        esp_audio_enc_out_frame_t encoded = {.buffer = packet, .len = sizeof(packet)};
        if (esp_opus_enc_process(encoder, &in, &encoded) != ESP_AUDIO_ERR_OK ||
            !encoded.encoded_bytes || encoded.encoded_bytes + 28 > CBR_PAGE)
            goto finish;
        bool last = i + 1 == frames;
        uint64_t granule = last ? count * 3 + PRESKIP : (i + 1) * GRANULES;
        used += page(buffer + used, packet, encoded.encoded_bytes, serial, i + 2,
                     granule, last ? 4 : 0);
    }
    *out = buffer;
    *size = used;
    result = ESP_OK;

finish:
    if (result != ESP_OK) free(buffer);
    esp_opus_enc_close(encoder);
    return result;
}
