#include "epd_parallel_waveform.h"

#include <string.h>

#include "cJSON.h"

#define XCL (1U << 8)
#define PROFILE_MAX_DURATION_US 5000000U

static bool integer(const cJSON *item, unsigned min, unsigned max, unsigned *out)
{
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= min && item->valuedouble <= max))
        return false;
    *out = (unsigned)item->valuedouble;
    return item->valuedouble == *out;
}

static bool boolean(const cJSON *root, const char *key, bool *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (item && !cJSON_IsBool(item)) return false;
    *out = cJSON_IsTrue(item);
    return true;
}

static bool sequence(const cJSON *root, const char *key, epd_parallel_sequence_t *out)
{
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsArray(list)) return false;
    const cJSON *item;
    cJSON_ArrayForEach(item, list) {
        unsigned count, signals, data = 0;
        int fields = cJSON_GetArraySize(item);
        if (out->count >= EPD_PARALLEL_MAX_RUNS || !cJSON_IsArray(item) ||
            (fields != 2 && fields != 3) ||
            !integer(cJSON_GetArrayItem(item, 0), 1, UINT16_MAX, &count) ||
            !integer(cJSON_GetArrayItem(item, 1), 0, 127, &signals) ||
            (fields == 3 && !integer(cJSON_GetArrayItem(item, 2), 0, 255, &data))) return false;
        out->runs[out->count++] = (epd_parallel_run_t){count, (signals << 8) | data};
        out->samples += count;
    }
    return true;
}

static bool waveform(const cJSON *root, const char *key, unsigned codes,
                     epd_parallel_waveform_t *out)
{
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsArray(list)) return false;
    const cJSON *phase;
    cJSON_ArrayForEach(phase, list) {
        if (out->count == EPD_PARALLEL_MAX_PHASES || !cJSON_IsArray(phase) ||
            cJSON_GetArraySize(phase) != (int)codes) return false;
        for (unsigned i = 0; i < codes; i++) {
            unsigned code;
            if (!integer(cJSON_GetArrayItem(phase, i), 0, 3, &code)) return false;
            out->phases[out->count][i] = code;
        }
        out->count++;
    }
    return out->count != 0;
}

static size_t aligned_transfer_bytes(size_t samples)
{
    return (samples * sizeof(uint16_t) + EPD_PARALLEL_DMA_ALIGNMENT - 1U) &
        ~(size_t)(EPD_PARALLEL_DMA_ALIGNMENT - 1U);
}

static esp_err_t read_profile(const cJSON *root, epd_parallel_profile_t *p)
{
    unsigned schema, width, height, hz, power_timeout, vcom_settle, power_off, signals, low, high;
#define FIELD(key, min, max, out) integer(cJSON_GetObjectItemCaseSensitive(root, key), min, max, &out)
    if (!cJSON_IsObject(root) || !FIELD("schema", 1, 1, schema) ||
        !FIELD("width", 8, 2040, width) || width % 8U ||
        !FIELD("height", 1, 2040, height) ||
        !FIELD("sample_hz", 1000000, 40000000, hz) ||
        !FIELD("power_timeout_ms", 1, 1000, power_timeout) ||
        !FIELD("vcom_settle_ms", 0, 1000, vcom_settle) ||
        !FIELD("power_off_ms", 0, 1000, power_off) ||
        !FIELD("pixel_signals", 0, 126, signals) || (signals & 1U) ||
        !FIELD("pixel_low_samples", 1, 32, low) || !FIELD("pixel_high_samples", 1, 32, high) ||
        !boolean(root, "first_pixel_msb", &p->first_pixel_msb) ||
        !boolean(root, "reverse_x", &p->reverse_x) || !boolean(root, "reverse_y", &p->reverse_y) ||
        !sequence(root, "frame_start", &p->frame_start) || !sequence(root, "row_start", &p->row_start) ||
        !sequence(root, "row_end", &p->row_end) || !sequence(root, "frame_end", &p->frame_end) ||
        !waveform(root, "recovery", 2, &p->recovery) || !waveform(root, "update", 4, &p->update))
        return ESP_ERR_INVALID_ARG;
#undef FIELD

    const uint64_t row_samples = p->row_start.samples + width / 4U * (low + high) + p->row_end.samples;
    const uint64_t frame_samples = p->frame_start.samples + row_samples * height + p->frame_end.samples;
    const size_t phases = p->recovery.count > p->update.count ? p->recovery.count : p->update.count;
    const uint64_t total_samples = frame_samples * phases;
    /* The leading and trailing zero samples establish and restore a quiet bus. */
    if (total_samples + 2U > EPD_PARALLEL_DMA_MAX_BYTES / sizeof(uint16_t) ||
        (total_samples + 2U) * 1000000U > (uint64_t)hz * PROFILE_MAX_DURATION_US)
        return ESP_ERR_INVALID_SIZE;
    p->width = width;
    p->height = height;
    p->sample_hz = hz;
    p->power_timeout_ms = power_timeout;
    p->vcom_settle_ms = vcom_settle;
    p->power_off_ms = power_off;
    p->pixel_word = signals << 8;
    p->pixel_low = low;
    p->pixel_high = high;
    p->max_transfer_bytes = aligned_transfer_bytes(total_samples + 2U);
    return ESP_OK;
}

esp_err_t epd_parallel_profile_parse(const char *json, size_t size, epd_parallel_profile_t *profile)
{
    if (!json || !profile || size == 0 || size > EPD_PARALLEL_PROFILE_BYTES ||
        json[size - 1U] != '\0' || memchr(json, '\0', size - 1U)) return ESP_ERR_INVALID_ARG;
    *profile = (epd_parallel_profile_t){0};
    cJSON *root = cJSON_ParseWithLengthOpts(json, size, NULL, true);
    const esp_err_t err = root ? read_profile(root, profile) : ESP_ERR_INVALID_ARG;
    cJSON_Delete(root);
    return err;
}

static uint16_t *emit_sequence(uint16_t *dst, const epd_parallel_sequence_t *sequence)
{
    for (size_t i = 0; i < sequence->count; i++) {
        const epd_parallel_run_t run = sequence->runs[i];
        for (unsigned j = 0; j < run.samples; j++) *dst++ = run.word;
    }
    return dst;
}

/* Four previous and four next pixels index the four packed source drive codes. */
static void build_lut(uint8_t *lut, const uint8_t *codes, bool recovery, bool msb_first)
{
    for (unsigned index = 0; index < 256; index++) {
        unsigned word = 0;
        for (unsigned bit = 0; bit < 4; bit++) {
            const unsigned next = (index >> bit) & 1U;
            const unsigned old = recovery ? 0U : (index >> (bit + 4U)) & 1U;
            const unsigned slot = msb_first ? 3U - bit : bit;
            word |= codes[old * 2U + next] << (2U * slot);
        }
        lut[index] = word;
    }
}

static unsigned pixels(const uint8_t *row, unsigned group, bool reverse)
{
    unsigned nibble = (row[group / 2U] >> (group % 2U * 4U)) & 15U;
    if (reverse) nibble = ((nibble & 1U) << 3U) | ((nibble & 2U) << 1U) |
        ((nibble & 4U) >> 1U) | ((nibble & 8U) >> 3U);
    return nibble;
}

size_t epd_parallel_encode(const epd_parallel_profile_t *p, const uint8_t *previous,
                           const uint8_t *image, uint16_t *samples)
{
    const epd_parallel_waveform_t *waveform = previous ? &p->update : &p->recovery;
    const unsigned stride = p->width / 8U;
    const unsigned groups = p->width / 4U;
    uint16_t *dst = samples;
    *dst++ = 0;
    for (size_t phase = 0; phase < waveform->count; phase++) {
        uint8_t lut[256];
        build_lut(lut, waveform->phases[phase], !previous, p->first_pixel_msb);
        dst = emit_sequence(dst, &p->frame_start);
        for (unsigned y = 0; y < p->height; y++) {
            const size_t offset = (size_t)(p->reverse_y ? p->height - 1U - y : y) * stride;
            const uint8_t *row = image + offset;
            const uint8_t *old = previous ? previous + offset : NULL;
            dst = emit_sequence(dst, &p->row_start);
            for (unsigned x = 0; x < groups; x++) {
                const unsigned group = p->reverse_x ? groups - 1U - x : x;
                const unsigned next = pixels(row, group, p->reverse_x);
                const unsigned prior = old ? pixels(old, group, p->reverse_x) : 0U;
                const uint16_t word = p->pixel_word | lut[prior * 16U + next];
                for (unsigned i = 0; i < p->pixel_low; i++) *dst++ = word;
                for (unsigned i = 0; i < p->pixel_high; i++) *dst++ = word | XCL;
            }
            dst = emit_sequence(dst, &p->row_end);
        }
        dst = emit_sequence(dst, &p->frame_end);
    }
    const size_t used = (uint8_t *)dst - (uint8_t *)samples;
    const size_t bytes = aligned_transfer_bytes((dst - samples) + 1U);
    memset(dst, 0, bytes - used);
    return bytes;
}
