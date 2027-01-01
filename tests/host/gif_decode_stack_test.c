#define _GNU_SOURCE

#include <assert.h>
#include <ctype.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "solar_os_stb_image.h"
#ifdef SOLAR_OS_TEST_VECTOR_ABI
#include "solar_os_native_client.h"
#include "solar_os_native_vector.h"
#endif

typedef struct {
    uint8_t *data;
    size_t length;
} gif_fixture_t;

/* Two highly compressed 480x320 frames with a deep GIF LZW prefix chain. */

static int base64_value(int ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

static gif_fixture_t load_fixture(const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file != NULL);
    assert(fseek(file, 0, SEEK_END) == 0);
    const long encoded_length = ftell(file);
    assert(encoded_length > 0);
    rewind(file);

    char *encoded = malloc((size_t)encoded_length);
    uint8_t *decoded = malloc((size_t)encoded_length);
    assert(encoded != NULL && decoded != NULL);
    assert(fread(encoded, 1, (size_t)encoded_length, file) ==
           (size_t)encoded_length);
    fclose(file);

    uint32_t accumulator = 0;
    unsigned bits = 0;
    size_t decoded_length = 0;
    for (long i = 0; i < encoded_length; i++) {
        if (isspace((unsigned char)encoded[i]) || encoded[i] == '=') {
            continue;
        }
        const int value = base64_value((unsigned char)encoded[i]);
        assert(value >= 0);
        accumulator = (accumulator << 6) | (uint32_t)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            decoded[decoded_length++] =
                (uint8_t)(accumulator >> bits);
            accumulator &= bits == 0 ? 0U : (UINT32_C(1) << bits) - 1U;
        }
    }
    free(encoded);
    return (gif_fixture_t){.data = decoded, .length = decoded_length};
}

static void *decode_on_small_stack(void *argument)
{
    const gif_fixture_t *fixture = argument;
    solar_os_stb_gif_animation_t animation = {0};
    assert(solar_os_stb_decode_gif_rgb(
               fixture->data, fixture->length,
               512U * 512U, 2U * 1024U * 1024U,
               480, 320, NULL, &animation) == ESP_OK);
    assert(animation.width == 480);
    assert(animation.height == 320);
    assert(animation.frame_count == 2);
#ifdef SOLAR_OS_TEST_VECTOR_ABI
    const solar_os_native_vector_api_v1_t *api = solar_os_native_vector_get(
        solar_os_native_vector_get_service, sizeof(*api));
    assert(api);
    solar_os_stb_gif_animation_t via_abi = {0};
    assert(solar_os_stb_decode_gif_rgb(fixture->data, fixture->length,
        512U * 512U, 2U * 1024U * 1024U, 480, 320,
        api->rgba_to_rgb_scaled, &via_abi) == ESP_OK);
    assert(via_abi.width == animation.width && via_abi.height == animation.height &&
        via_abi.frame_count == animation.frame_count && via_abi.channels == animation.channels);
    assert(!memcmp(via_abi.pixels, animation.pixels,
        animation.width * animation.height * animation.channels * animation.frame_count));
    assert(!memcmp(via_abi.delays_ms, animation.delays_ms,
        animation.frame_count * sizeof(*animation.delays_ms)));
    solar_os_stb_gif_animation_free(&via_abi);
    solar_os_stb_gif_animation_free(&animation);
    assert(solar_os_stb_decode_gif_gray(fixture->data, fixture->length,
        512U * 512U, 2U * 1024U * 1024U, 240, 160,
        NULL, &animation) == ESP_OK);
    assert(solar_os_stb_decode_gif_gray(fixture->data, fixture->length,
        512U * 512U, 2U * 1024U * 1024U, 240, 160,
        api->rgba_to_gray_scaled, &via_abi) == ESP_OK);
    assert(!memcmp(via_abi.pixels, animation.pixels,
        animation.width * animation.height * animation.channels * animation.frame_count));
    solar_os_stb_gif_animation_free(&via_abi);
#endif
    solar_os_stb_gif_animation_free(&animation);
    return NULL;
}

int main(void)
{
    gif_fixture_t fixture = load_fixture("deep_animation.gif.b64");
    pthread_attr_t attributes;
    assert(pthread_attr_init(&attributes) == 0);
    /* ARM64 Linux refuses stacks under 128 KiB; use its minimum there. */
    size_t stack = 16384;
    const long minimum = sysconf(_SC_THREAD_STACK_MIN);
    if (minimum > (long)stack) stack = (size_t)minimum;
    assert(pthread_attr_setstacksize(&attributes, stack) == 0);
    pthread_t thread;
    assert(pthread_create(
               &thread, &attributes, decode_on_small_stack, &fixture) == 0);
    assert(pthread_join(thread, NULL) == 0);
    pthread_attr_destroy(&attributes);
    free(fixture.data);
    printf("GIF small-stack decode tests: ok (%zu-byte stack)\n", stack);
    return 0;
}
