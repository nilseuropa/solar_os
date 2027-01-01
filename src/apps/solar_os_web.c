#include "solar_os_web.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_err.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "solar_os_gfx.h"
#include "solar_os_http_client.h"
#include "solar_os_keys.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_mjpeg.h"
#include "solar_os_plumb.h"
#include "solar_os_plumb_service.h"
#include "solar_os_queue.h"
#include "solar_os_stb_image.h"
#include <errno.h>
#include "solar_os_storage.h"
#include "solar_os_config.h"
#include "solar_os_task.h"
#include "solar_os_text_search.h"
#include "solar_os_tui_widgets.h"
#include "solar_os_utf8.h"
#include "solar_os_webp_decoder.h"
#include "solar_os_network.h"

#define WEB_URL_MAX 256
#define WEB_STATUS_MAX 96
#define WEB_HTML_MAX (96U * 1024U)
#define WEB_LINE_COUNT 768
#define WEB_LINE_MAX 96
#define WEB_LINK_COUNT 64
#define WEB_LINK_TITLE_MAX 64
#define WEB_CONTROL_COUNT 32
#define WEB_CONTROL_NAME_MAX 48
#define WEB_CONTROL_VALUE_MAX 96
#define WEB_FORM_COUNT 8
#define WEB_IMAGE_COUNT 8
#define WEB_IMAGE_MAX_BYTES (512U * 1024U)
#define WEB_IMAGE_MAX_PIXELS (480U * 320U)
#define WEB_IMAGE_MAX_HEIGHT 112
#define WEB_ITEM_COUNT (WEB_LINK_COUNT + WEB_CONTROL_COUNT)
#define WEB_HISTORY_COUNT 8
#define WEB_TASK_STACK 24576
#define WEB_FILE_TASK_STACK 8192
#define WEB_TASK_PRIORITY (tskIDLE_PRIORITY + 2)
#if !CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(WEB_TASK_STACK);
#else
SOLAR_OS_TASK_REQUIRE_FOREGROUND_STACK(WEB_FILE_TASK_STACK);
#endif
#define WEB_EVENT_QUEUE_LEN 8
#define WEB_TIMEOUT_MS 12000
#define WEB_REDIRECT_MAX 5
#define WEB_MARGIN_X 5
#define WEB_HEADER_HEIGHT 34
#define WEB_NAV_BUTTON_SIZE 28
#define WEB_NAV_MARGIN 3
#define WEB_NAV_CHAR_WIDTH 6
#define WEB_FOOTER_HEIGHT 12
#define WEB_MAX_ZOOM 4
#define WEB_CONTROL_BOX_SIZE 11

typedef enum {
    WEB_LINE_NORMAL,
    WEB_LINE_HEADING,
    WEB_LINE_LINK,
    WEB_LINE_CONTROL,
    WEB_LINE_IMAGE,
    WEB_LINE_STATUS,
} web_line_style_t;

typedef struct {
    char text[WEB_LINE_MAX];
    int16_t link_index;
    int16_t control_index;
    int16_t image_index;
    uint16_t height;
    uint8_t style;
} web_line_t;

typedef struct {
    char href[WEB_URL_MAX];
    char title[WEB_LINK_TITLE_MAX];
} web_link_t;

typedef enum {
    WEB_CONTROL_TEXT,
    WEB_CONTROL_CHECKBOX,
    WEB_CONTROL_RADIO,
    WEB_CONTROL_SUBMIT,
    WEB_CONTROL_HIDDEN,
} web_control_type_t;

typedef struct {
    web_control_type_t type;
    int16_t form_index;
    bool checked;
    bool visible;
    char name[WEB_CONTROL_NAME_MAX];
    char value[WEB_CONTROL_VALUE_MAX];
    char label[WEB_CONTROL_VALUE_MAX];
} web_control_t;

typedef struct {
    char action[WEB_URL_MAX];
    char method[8];
} web_form_t;

typedef enum {
    WEB_IMAGE_DECODE_NONE,
    WEB_IMAGE_DECODE_STB,
    WEB_IMAGE_DECODE_WEBP,
} web_image_decoder_t;

typedef struct {
    char src[WEB_URL_MAX];
    char alt[WEB_LINK_TITLE_MAX];
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    uint16_t draw_width;
    uint16_t draw_height;
    bool attempted;
    bool loaded;
    bool truncated;
    uint8_t channels;
    int status_code;
    web_image_decoder_t decoder;
} web_image_t;

typedef enum {
    WEB_ITEM_LINK,
    WEB_ITEM_CONTROL,
} web_item_type_t;

typedef struct {
    web_item_type_t type;
    int16_t index;
    int16_t line_index;
} web_item_t;

typedef struct {
    char url[WEB_URL_MAX];
    int scroll;
    int selected_item;
} web_history_entry_t;

typedef enum {
    WEB_EVENT_STATUS,
    WEB_EVENT_ERROR,
    WEB_EVENT_DONE,
} web_event_type_t;

typedef struct {
    web_event_type_t type;
    int status_code;
    uint32_t bytes_read;
    bool truncated;
    char message[WEB_STATUS_MAX];
} web_event_t;

typedef struct {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t sequence;
    uint32_t dropped_frames;
    uint32_t decode_errors;
    uint32_t bytes_read;
    uint8_t channels;
    web_image_decoder_t decoder;
} web_mjpeg_frame_t;

typedef struct {
    bool mjpeg;
    uint8_t *frame_buffer;
    solar_os_mjpeg_parser_t parser;
    uint32_t decoded_frames;
    uint32_t dropped_frames;
    uint32_t decode_errors;
    uint32_t bytes_read;
} web_http_worker_t;

typedef struct {
    bool active;
    bool suspended;
    bool loading;
    bool stopping;
    bool loaded;
    bool redraw;
    bool html_truncated;
    bool color_images;
    volatile bool stop_requested;
    volatile bool task_done;
    TaskHandle_t task;
    QueueHandle_t events;
    QueueHandle_t mjpeg_frames;
    solar_os_http_request_t *request;
    uint8_t *html;
    size_t html_len;
    web_line_t *lines;
    size_t line_count;
    web_link_t *links;
    size_t link_count;
    web_control_t *controls;
    size_t control_count;
    web_form_t *forms;
    size_t form_count;
    web_image_t *images;
    size_t image_count;
    web_item_t *items;
    size_t item_count;
    int scroll;
    int selected_item;
    bool editing;
    int edit_control;
    solar_os_tui_input_state_t edit_input;
    char edit_original[WEB_CONTROL_VALUE_MAX];
    int status_code;
    uint32_t bytes_read;
    size_t wrap_cols;
    int zoom;
    bool direct_image_document;
    bool mjpeg_stream;
    bool reflowing;
    size_t preserved_control_count;
    size_t preserved_image_count;
    web_history_entry_t back_history[WEB_HISTORY_COUNT];
    size_t back_history_count;
    web_history_entry_t forward_history[WEB_HISTORY_COUNT];
    size_t forward_history_count;
    bool restore_pending;
    int restore_scroll;
    int restore_selected_item;
    bool pointer_visible;
    int pointer_x;
    int pointer_y;
    bool address_editing;
    bool address_selected;
    solar_os_tui_input_state_t address_input;
    char address[WEB_URL_MAX];
    char url[WEB_URL_MAX];
    char base_url[WEB_URL_MAX];
    /* Address after redirects; the worker sets it before WEB_EVENT_DONE. */
    char final_url[WEB_URL_MAX];
    char status[WEB_STATUS_MAX];
    solar_os_text_search_state_t search;
} web_state_t;

static const char *TAG = "solar_os_web";
static web_state_t *web_state;
SOLAR_OS_APP_STATIC_SRAM_EXCEPTION("cold request-lock handle")
static SemaphoreHandle_t web_request_lock;
#define web (*web_state)

static bool web_resolve_url(const char *base, const char *href, char *out, size_t out_len);
static const char *web_current_base_url(void);
static esp_err_t web_mjpeg_decode_frame(const uint8_t *jpeg,
                                        size_t jpeg_len,
                                        void *user);

typedef struct {
    solar_os_gfx_font_t regular_font;
    solar_os_gfx_font_t bold_font;
    uint8_t char_width;
    uint8_t line_height;
    uint8_t baseline;
} web_text_metrics_t;

typedef struct {
    int button_width;
    int address_x;
    int address_width;
    int go_x;
} web_toolbar_layout_t;

static web_toolbar_layout_t web_toolbar_layout(int width)
{
    const int button_width = width < 200 ? 20 : WEB_NAV_BUTTON_SIZE;
    const int address_x = WEB_NAV_MARGIN + 3 * (button_width + WEB_NAV_MARGIN);
    const int go_x = width - WEB_NAV_MARGIN - button_width;
    return (web_toolbar_layout_t) {
        .button_width = button_width,
        .address_x = address_x,
        .address_width = go_x - WEB_NAV_MARGIN - address_x,
        .go_x = go_x,
    };
}

static bool web_request_active(void)
{
    return web.loading || web.stopping ||
        (web.mjpeg_stream && web.task != NULL && !web.task_done);
}

static size_t web_input_window_start(const char *text, size_t cursor, size_t visible)
{
    size_t start = cursor;
    size_t remaining = visible > 0 ? visible - 1U : 0U;
    while (start > 0) {
        const size_t previous = solar_os_utf8_grapheme_previous(text, start);
        const size_t span = solar_os_tui_text_columns(NULL, text, previous, start);
        if (span > remaining) break;
        start = previous;
        remaining -= span;
    }
    return start;
}

static size_t web_address_window_start(int field_width)
{
    const size_t visible = field_width > 8 ?
        (size_t)((field_width - 8) / WEB_NAV_CHAR_WIDTH) : 1U;
    return web.address_editing && !web.address_selected ?
        web_input_window_start(web.address, web.address_input.cursor, visible) : 0U;
}

static web_text_metrics_t web_text_metrics(void)
{
    static const web_text_metrics_t metrics[] = {
        {SOLAR_OS_GFX_FONT_MONO_12, SOLAR_OS_GFX_FONT_BOLD_12, 6, 14, 10},
        {SOLAR_OS_GFX_FONT_MONO_14, SOLAR_OS_GFX_FONT_BOLD_14, 7, 16, 12},
        {SOLAR_OS_GFX_FONT_MONO_16, SOLAR_OS_GFX_FONT_BOLD_16, 8, 18, 14},
        {SOLAR_OS_GFX_FONT_MONO_18, SOLAR_OS_GFX_FONT_BOLD_18, 9, 20, 15},
        {SOLAR_OS_GFX_FONT_MONO_20, SOLAR_OS_GFX_FONT_BOLD_20, 10, 22, 17},
    };
    int zoom = web.zoom;
    if (zoom < 0) {
        zoom = 0;
    } else if (zoom > WEB_MAX_ZOOM) {
        zoom = WEB_MAX_ZOOM;
    }
    return metrics[zoom];
}

static size_t web_wrap_cols_for_gfx(solar_os_gfx_t *gfx)
{
    const web_text_metrics_t metrics = web_text_metrics();
    if (gfx == NULL || solar_os_gfx_width(gfx) <= 2U * WEB_MARGIN_X ||
        metrics.char_width == 0U) {
        return WEB_LINE_MAX - 1U;
    }
    const size_t cols =
        (solar_os_gfx_width(gfx) - 2U * WEB_MARGIN_X) / metrics.char_width;
    return cols < WEB_LINE_MAX ? cols : WEB_LINE_MAX - 1U;
}

static void *web_malloc(size_t size, const char *tag)
{
    return solar_os_memory_alloc(size, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, tag);
}

static void *web_calloc(size_t count, size_t size, const char *tag)
{
    return solar_os_memory_calloc(count,
                                  size,
                                  SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                                  tag);
}

static web_state_t *web_alloc_state(void)
{
    bool lock_created = false;
    if (web_request_lock == NULL) {
        web_request_lock = xSemaphoreCreateMutex();
        if (web_request_lock == NULL) {
            return NULL;
        }
        lock_created = true;
    }
    web_state_t *state = web_calloc(1, sizeof(web_state_t), "web.state");
    if (state == NULL && lock_created) {
        vSemaphoreDelete(web_request_lock);
        web_request_lock = NULL;
    }
    return state;
}

static void web_publish_request(solar_os_http_request_t *request)
{
    xSemaphoreTake(web_request_lock, portMAX_DELAY);
    web.request = request;
    xSemaphoreGive(web_request_lock);
}

static void web_release_request(solar_os_http_request_t *request)
{
    if (request == NULL) {
        return;
    }

    xSemaphoreTake(web_request_lock, portMAX_DELAY);
    if (web.request == request) {
        web.request = NULL;
    }
    xSemaphoreGive(web_request_lock);
    (void)solar_os_http_request_destroy(request);
}

static void web_cancel_request(void)
{
    xSemaphoreTake(web_request_lock, portMAX_DELAY);
    if (web.request != NULL) {
        (void)solar_os_http_request_cancel(web.request);
    }
    xSemaphoreGive(web_request_lock);
}

static void web_free_state(void)
{
    solar_os_memory_free(web_state);
    web_state = NULL;
    if (web_request_lock != NULL) {
        vSemaphoreDelete(web_request_lock);
        web_request_lock = NULL;
    }
}

static void web_free_image_data(web_image_t *image)
{
    if (image == NULL || image->pixels == NULL) {
        return;
    }

    switch (image->decoder) {
    case WEB_IMAGE_DECODE_WEBP:
        solar_os_webp_free(image->pixels);
        break;
    case WEB_IMAGE_DECODE_STB:
    case WEB_IMAGE_DECODE_NONE:
    default:
        solar_os_stb_image_free(image->pixels);
        break;
    }

    image->pixels = NULL;
    image->width = 0;
    image->height = 0;
    image->draw_width = 0;
    image->draw_height = 0;
    image->loaded = false;
    image->channels = 0;
    image->decoder = WEB_IMAGE_DECODE_NONE;
}

static void web_free_mjpeg_frame(web_mjpeg_frame_t *frame)
{
    if (frame == NULL || frame->pixels == NULL) {
        return;
    }
    if (frame->decoder == WEB_IMAGE_DECODE_WEBP) {
        solar_os_webp_free(frame->pixels);
    } else {
        solar_os_stb_image_free(frame->pixels);
    }
    frame->pixels = NULL;
}

static bool web_publish_mjpeg_frame(web_mjpeg_frame_t *frame,
                                    web_http_worker_t *worker)
{
    if (frame == NULL || frame->pixels == NULL || worker == NULL ||
        web.mjpeg_frames == NULL || web.stop_requested) {
        return false;
    }

    web_mjpeg_frame_t stale = {0};
    if (xQueueReceive(web.mjpeg_frames, &stale, 0) == pdPASS) {
        web_free_mjpeg_frame(&stale);
        worker->dropped_frames++;
        frame->dropped_frames = worker->dropped_frames +
            worker->parser.dropped_frames;
    }
    if (xQueueSend(web.mjpeg_frames, frame, 0) != pdPASS) {
        return false;
    }
    frame->pixels = NULL;
    return true;
}

static void web_discard_pending_mjpeg_frame(void)
{
    if (web.mjpeg_frames == NULL) {
        return;
    }
    web_mjpeg_frame_t frame;
    while (xQueueReceive(web.mjpeg_frames, &frame, 0) == pdPASS) {
        web_free_mjpeg_frame(&frame);
    }
}

static const char *web_file_url_path(const char *url)
{
    if (url == NULL || strncasecmp(url, "file://", 7) != 0) {
        return NULL;
    }
    const char *path = url + 7;
    if (strncasecmp(path, "localhost/", 10) == 0) {
        path += 9;
    }
    return path[0] == '/' ? path : NULL;
}

static bool web_url_supported(const char *url)
{
    return url != NULL &&
        (strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0 ||
         web_file_url_path(url) != NULL);
}

static void web_init_line(web_line_t *line, web_line_style_t style)
{
    if (line == NULL) {
        return;
    }

    memset(line, 0, sizeof(*line));
    line->link_index = -1;
    line->control_index = -1;
    line->image_index = -1;
    line->height = web_text_metrics().line_height;
    line->style = (uint8_t)style;
}

static void web_set_status(const char *status)
{
    strlcpy(web.status, status != NULL ? status : "", sizeof(web.status));
    web.redraw = true;
}

static bool web_send_event(const web_event_t *event)
{
    if (event == NULL || web.events == NULL) {
        return false;
    }
    while (!web.stop_requested) {
        if (xQueueSend(web.events, event, pdMS_TO_TICKS(100)) == pdPASS) {
            return true;
        }
    }
    return false;
}

static void web_send_message(web_event_type_t type, const char *message)
{
    web_event_t event = {
        .type = type,
    };
    if (message != NULL) {
        strlcpy(event.message, message, sizeof(event.message));
    }
    (void)web_send_event(&event);
}

static void web_reset_document(void)
{
    web_discard_pending_mjpeg_frame();
    web.html_len = 0;
    web.html_truncated = false;
    web.line_count = 0;
    web.link_count = 0;
    web.control_count = 0;
    web.form_count = 0;
    web.image_count = 0;
    web.item_count = 0;
    web.scroll = 0;
    web.selected_item = -1;
    web.editing = false;
    web.edit_control = -1;
    web.edit_input.cursor = 0;
    web.edit_original[0] = '\0';
    web.status_code = -1;
    web.bytes_read = 0;
    web.direct_image_document = false;
    web.mjpeg_stream = false;
    web.reflowing = false;
    web.preserved_control_count = 0;
    web.preserved_image_count = 0;
    web.base_url[0] = '\0';
    web.final_url[0] = '\0';
    web.search.input_active = false;
    web.search.match_valid = false;

    if (web.html != NULL) {
        web.html[0] = '\0';
    }
    if (web.lines != NULL) {
        memset(web.lines, 0, sizeof(web.lines[0]) * WEB_LINE_COUNT);
    }
    if (web.links != NULL) {
        memset(web.links, 0, sizeof(web.links[0]) * WEB_LINK_COUNT);
    }
    if (web.controls != NULL) {
        memset(web.controls, 0, sizeof(web.controls[0]) * WEB_CONTROL_COUNT);
    }
    if (web.forms != NULL) {
        memset(web.forms, 0, sizeof(web.forms[0]) * WEB_FORM_COUNT);
    }
    if (web.items != NULL) {
        memset(web.items, 0, sizeof(web.items[0]) * WEB_ITEM_COUNT);
    }
    if (web.images != NULL) {
        for (size_t i = 0; i < WEB_IMAGE_COUNT; i++) {
            web_free_image_data(&web.images[i]);
        }
        memset(web.images, 0, sizeof(web.images[0]) * WEB_IMAGE_COUNT);
    }
}

static bool web_allocate_buffers(void)
{
    web.html = web_malloc(WEB_HTML_MAX + 1U, "web.html");
    web.lines = web_calloc(WEB_LINE_COUNT, sizeof(web.lines[0]), "web.lines");
    web.links = web_calloc(WEB_LINK_COUNT, sizeof(web.links[0]), "web.links");
    web.controls = web_calloc(WEB_CONTROL_COUNT, sizeof(web.controls[0]), "web.controls");
    web.forms = web_calloc(WEB_FORM_COUNT, sizeof(web.forms[0]), "web.forms");
    web.images = web_calloc(WEB_IMAGE_COUNT, sizeof(web.images[0]), "web.images");
    web.items = web_calloc(WEB_ITEM_COUNT, sizeof(web.items[0]), "web.items");
    web.events = solar_os_queue_create(WEB_EVENT_QUEUE_LEN,
                                        sizeof(web_event_t));
    web.mjpeg_frames = solar_os_queue_create(1U, sizeof(web_mjpeg_frame_t));

    if (web.html == NULL ||
        web.lines == NULL ||
        web.links == NULL ||
        web.controls == NULL ||
        web.forms == NULL ||
        web.images == NULL ||
        web.items == NULL ||
        web.events == NULL ||
        web.mjpeg_frames == NULL) {
        return false;
    }
    web_reset_document();
    return true;
}

static void web_free_buffers(void)
{
    web_discard_pending_mjpeg_frame();
    if (web.mjpeg_frames != NULL) {
        solar_os_queue_delete(web.mjpeg_frames);
        web.mjpeg_frames = NULL;
    }
    if (web.events != NULL) {
        solar_os_queue_delete(web.events);
        web.events = NULL;
    }
    if (web.html != NULL) {
        solar_os_memory_free(web.html);
        web.html = NULL;
    }
    if (web.lines != NULL) {
        solar_os_memory_free(web.lines);
        web.lines = NULL;
    }
    if (web.links != NULL) {
        solar_os_memory_free(web.links);
        web.links = NULL;
    }
    if (web.controls != NULL) {
        solar_os_memory_free(web.controls);
        web.controls = NULL;
    }
    if (web.forms != NULL) {
        solar_os_memory_free(web.forms);
        web.forms = NULL;
    }
    if (web.images != NULL) {
        for (size_t i = 0; i < WEB_IMAGE_COUNT; i++) {
            web_free_image_data(&web.images[i]);
        }
        solar_os_memory_free(web.images);
        web.images = NULL;
    }
    if (web.items != NULL) {
        solar_os_memory_free(web.items);
        web.items = NULL;
    }
}

static bool web_append_html(const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0 || web.html == NULL) {
        return true;
    }

    web.bytes_read += (uint32_t)len;
    const size_t remaining = WEB_HTML_MAX - web.html_len;
    const size_t copy_len = len < remaining ? len : remaining;
    if (copy_len > 0) {
        memcpy(web.html + web.html_len, data, copy_len);
        web.html_len += copy_len;
        web.html[web.html_len] = '\0';
    }
    if (copy_len < len) {
        web.html_truncated = true;
    }
    return true;
}

static bool web_http_event_is_redirect_body(const solar_os_http_event_t *event)
{
    if (event == NULL) {
        return false;
    }

    return event->status_code >= 300 && event->status_code < 400;
}

static bool web_content_type_is_mjpeg(const char *value)
{
    static const char type[] = "multipart/x-mixed-replace";
    return value != NULL && strncasecmp(value, type, sizeof(type) - 1U) == 0;
}

static esp_err_t web_prepare_mjpeg_worker(web_http_worker_t *worker)
{
    if (worker == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (worker->mjpeg) {
        return ESP_OK;
    }

    worker->frame_buffer = web_malloc(WEB_IMAGE_MAX_BYTES,
                                      "web.mjpeg.frame");
    if (worker->frame_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t error = solar_os_mjpeg_parser_init(
        &worker->parser,
        worker->frame_buffer,
        WEB_IMAGE_MAX_BYTES);
    if (error != ESP_OK) {
        solar_os_memory_free(worker->frame_buffer);
        worker->frame_buffer = NULL;
        return error;
    }
    worker->mjpeg = true;
    web_send_message(WEB_EVENT_STATUS, "MJPEG stream");
    return ESP_OK;
}

/* Moves the page to the address that answered, where its relative links belong. */
static void web_set_effective_url(const char *url)
{
    char resolved[WEB_URL_MAX];
    if (web_resolve_url(url, url, resolved, sizeof(resolved))) {
        strlcpy(web.base_url, resolved, sizeof(web.base_url));
        strlcpy(web.final_url, resolved, sizeof(web.final_url));
        return;
    }
    /* Too long to show, but relative links only need it up to the query.
     * Without even that they must fail instead of leading elsewhere. */
    const size_t len = strcspn(url, "?#");
    if (len < sizeof(web.base_url)) {
        memcpy(web.base_url, url, len);
        web.base_url[len] = '\0';
    } else {
        strlcpy(web.base_url, "about:invalid", sizeof(web.base_url));
    }
}

static esp_err_t web_http_event(const solar_os_http_event_t *event, void *user_data)
{
    if (event == NULL) {
        return ESP_OK;
    }
    if (web.stop_requested) {
        return ESP_FAIL;
    }

    web_http_worker_t *worker = user_data;
    if (event->type == SOLAR_OS_HTTP_EVENT_HEADER &&
        event->header_name != NULL &&
        strcasecmp(event->header_name, "Content-Type") == 0 &&
        web_content_type_is_mjpeg(event->header_value)) {
        return web_prepare_mjpeg_worker(worker);
    }

    if (event->type == SOLAR_OS_HTTP_EVENT_DATA) {
        if (web_http_event_is_redirect_body(event)) {
            return ESP_OK;
        }
        if (worker != NULL && worker->mjpeg) {
            if (UINT32_MAX - worker->bytes_read < event->data_len) {
                worker->bytes_read = UINT32_MAX;
            } else {
                worker->bytes_read += (uint32_t)event->data_len;
            }
            return solar_os_mjpeg_parser_feed(&worker->parser,
                                              event->data,
                                              event->data_len,
                                              web_mjpeg_decode_frame,
                                              worker,
                                              NULL);
        }
        web_append_html(event->data, event->data_len);
    }
    return ESP_OK;
}

static bool web_line_empty(void)
{
    if (web.line_count == 0) {
        return true;
    }
    const web_line_t *line = &web.lines[web.line_count - 1U];
    return line->text[0] == '\0' &&
        line->link_index < 0 &&
        line->control_index < 0 &&
        line->image_index < 0;
}

static web_line_t *web_current_line(web_line_style_t style)
{
    if (web.lines == NULL) {
        return NULL;
    }
    if (web.line_count == 0) {
        web.line_count = 1;
        web_init_line(&web.lines[0], style);
    }
    return &web.lines[web.line_count - 1U];
}

static void web_newline(web_line_style_t style)
{
    if (web.lines == NULL || web.line_count >= WEB_LINE_COUNT) {
        return;
    }
    if (web.line_count == 0) {
        web.line_count = 1;
        web_init_line(&web.lines[0], style);
        return;
    }
    if (web_line_empty()) {
        web.lines[web.line_count - 1U].style = (uint8_t)style;
        return;
    }

    web_line_t *line = &web.lines[web.line_count++];
    web_init_line(line, style);
}

static void web_append_char(char ch, int current_link, web_line_style_t style)
{
    if (ch == '\0' || web.lines == NULL || web.line_count >= WEB_LINE_COUNT) {
        return;
    }
    if (ch == '\n' || ch == '\r') {
        web_newline(style);
        return;
    }

    web_line_t *line = web_current_line(style);
    if (line == NULL) {
        return;
    }

    size_t len = strlen(line->text);
    if ((ch == ' ' || ch == '\t') &&
        (len == 0 || line->text[len - 1U] == ' ')) {
        return;
    }
    if (ch == '\t') {
        ch = ' ';
    }

    const size_t wrap_cols = web.wrap_cols > 8U && web.wrap_cols < WEB_LINE_MAX ?
        web.wrap_cols : WEB_LINE_MAX - 1U;
    if (len + 1U > wrap_cols) {
        char carry[WEB_LINE_MAX];
        carry[0] = '\0';
        char *last_space = strrchr(line->text, ' ');
        if (last_space != NULL && last_space > line->text) {
            strlcpy(carry, last_space + 1, sizeof(carry));
            *last_space = '\0';
        }

        web_newline(style);
        line = web_current_line(style);
        if (line == NULL) {
            return;
        }
        if (current_link >= 0) {
            line->link_index = (int16_t)current_link;
            line->style = WEB_LINE_LINK;
        }
        if (carry[0] != '\0') {
            strlcpy(line->text, carry, sizeof(line->text));
        }
        len = strlen(line->text);
        if (ch == ' ') {
            return;
        }
    }

    line->text[len++] = ch;
    line->text[len] = '\0';
    if (current_link >= 0 && line->link_index < 0) {
        line->link_index = (int16_t)current_link;
        line->style = WEB_LINE_LINK;
    } else if (line->style == WEB_LINE_NORMAL && style != WEB_LINE_NORMAL) {
        line->style = (uint8_t)style;
    }
}

static void web_append_text(const char *text, int current_link, web_line_style_t style)
{
    if (text == NULL) {
        return;
    }
    for (const char *p = text; *p != '\0'; p++) {
        web_append_char(*p, current_link, style);
    }
}

/* Returns the character an entity stands for, or 0 when it is not a known one. */
static uint32_t web_entity_codepoint(const char *entity, size_t len)
{
    if (len == 2 && strncasecmp(entity, "lt", len) == 0) {
        return '<';
    }
    if (len == 2 && strncasecmp(entity, "gt", len) == 0) {
        return '>';
    }
    if (len == 3 && strncasecmp(entity, "amp", len) == 0) {
        return '&';
    }
    if (len == 4 && strncasecmp(entity, "quot", len) == 0) {
        return '"';
    }
    if (len == 4 && strncasecmp(entity, "nbsp", len) == 0) {
        return ' ';
    }
    if (len < 2 || entity[0] != '#') {
        return 0;
    }

    const bool hex = entity[1] == 'x' || entity[1] == 'X';
    uint32_t value = 0;
    for (size_t i = hex ? 2U : 1U; i < len; i++) {
        const unsigned char ch = (unsigned char)entity[i];
        if (hex ? !isxdigit(ch) : !isdigit(ch)) {
            return 0;
        }
        const uint32_t digit = (uint32_t)(isdigit(ch) ? ch - '0' : tolower(ch) - 'a' + 10);
        value = value * (hex ? 16U : 10U) + digit;
        if (value > 0x10ffffU) {
            return 0;
        }
    }
    /* Control characters and surrogates are not text. */
    if (value < 0x20U || (value >= 0x7fU && value < 0xa0U) ||
        (value >= 0xd800U && value < 0xe000U)) {
        return 0;
    }
    return value;
}

static char web_entity_char(const char *entity, size_t len)
{
    const uint32_t value = web_entity_codepoint(entity, len);
    return value != 0U && value < 0x7fU ? (char)value : '?';
}

static size_t web_utf8_encode(uint32_t value, char out[4])
{
    if (value < 0x80U) {
        out[0] = (char)value;
        return 1;
    }
    const size_t len = value < 0x800U ? 2U : value < 0x10000U ? 3U : 4U;
    for (size_t i = len - 1U; i > 0; i--) {
        out[i] = (char)(0x80U | (value & 0x3fU));
        value >>= 6;
    }
    static const uint8_t lead[] = {0xc0U, 0xe0U, 0xf0U};
    out[0] = (char)(lead[len - 2U] | value);
    return len;
}

static void web_append_entity(const char *html,
                              size_t len,
                              size_t *index,
                              int current_link,
                              web_line_style_t style)
{
    const size_t start = *index + 1U;
    size_t end = start;
    while (end < len && end - start < 12U && html[end] != ';' && html[end] != '<') {
        end++;
    }
    if (end < len && html[end] == ';') {
        web_append_char(web_entity_char(html + start, end - start), current_link, style);
        *index = end;
    } else {
        web_append_char('&', current_link, style);
    }
}

static void web_copy_lower_name(const char *tag, char *name, size_t name_len)
{
    if (name == NULL || name_len == 0) {
        return;
    }
    name[0] = '\0';
    if (tag == NULL) {
        return;
    }

    while (*tag != '\0' && isspace((unsigned char)*tag)) {
        tag++;
    }
    if (*tag == '/') {
        tag++;
    }
    while (*tag != '\0' && isspace((unsigned char)*tag)) {
        tag++;
    }

    size_t used = 0;
    while (*tag != '\0' &&
           !isspace((unsigned char)*tag) &&
           *tag != '/' &&
           *tag != '>' &&
           used + 1U < name_len) {
        name[used++] = (char)tolower((unsigned char)*tag++);
    }
    name[used] = '\0';
}

static const char *web_find_attr(const char *tag, const char *attr)
{
    const size_t attr_len = strlen(attr);
    for (const char *p = tag; *p != '\0'; p++) {
        if (*p == '"' || *p == '\'') {
            /* The value of another attribute may look like this one. */
            p = strchr(p + 1, *p);
            if (p == NULL) {
                return NULL;
            }
            continue;
        }
        if ((p == tag || isspace((unsigned char)p[-1]) ||
             p[-1] == '/' || p[-1] == '"' || p[-1] == '\'') &&
            strncasecmp(p, attr, attr_len) == 0) {
            const char *q = p + attr_len;
            while (*q != '\0' && isspace((unsigned char)*q)) {
                q++;
            }
            if (*q == '=') {
                return q + 1;
            }
        }
    }
    return NULL;
}

/* Copies an attribute, with its entities decoded. Sets cut when it did not fit. */
static bool web_tag_attr_copy(const char *tag, const char *attr, char *out, size_t out_len, bool *cut)
{
    *cut = false;
    if (out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    const char *p = web_find_attr(tag, attr);
    if (p == NULL) {
        return false;
    }
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    char quote = '\0';
    if (*p == '"' || *p == '\'') {
        quote = *p++;
    }

    size_t used = 0;
    while (*p != '\0') {
        if (quote != '\0') {
            if (*p == quote) {
                break;
            }
        } else if (isspace((unsigned char)*p) || *p == '>') {
            break;
        }
        char text[4] = {*p};
        size_t text_len = 1;
        size_t source_len = 1;
        if (*p == '&') {
            const size_t len = strcspn(p + 1, ";&\"' >");
            const uint32_t value = p[1 + len] == ';' ? web_entity_codepoint(p + 1, len) : 0U;
            if (value != 0U) {
                text_len = web_utf8_encode(value, text);
                source_len = len + 2U;
            }
        }
        if (used + text_len >= out_len) {
            *cut = true;
            break;
        }
        memcpy(out + used, text, text_len);
        used += text_len;
        p += source_len;
    }
    out[used] = '\0';
    return used > 0;
}

static bool web_tag_attr(const char *tag, const char *attr, char *out, size_t out_len)
{
    bool cut;
    return web_tag_attr_copy(tag, attr, out, out_len, &cut);
}

/* A cut address leads to another place, so it counts as missing. */
static bool web_tag_url(const char *tag, const char *attr, char *out, size_t out_len)
{
    bool cut;
    if (web_tag_attr_copy(tag, attr, out, out_len, &cut) && !cut) {
        return true;
    }
    if (out != NULL && out_len > 0) {
        out[0] = '\0';
    }
    return false;
}

static bool web_tag_has_attr(const char *tag, const char *attr)
{
    if (tag == NULL || attr == NULL) {
        return false;
    }

    const size_t attr_len = strlen(attr);
    for (const char *p = tag; *p != '\0'; p++) {
        if ((p == tag || isspace((unsigned char)p[-1]) || p[-1] == '/') &&
            strncasecmp(p, attr, attr_len) == 0) {
            const char *q = p + attr_len;
            if (*q == '\0' || isspace((unsigned char)*q) || *q == '=' || *q == '/' || *q == '>') {
                return true;
            }
        }
    }
    return false;
}

static bool web_srcset_first_url(const char *srcset, char *out, size_t out_len)
{
    if (srcset == NULL || out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    while (*srcset != '\0' && isspace((unsigned char)*srcset)) {
        srcset++;
    }
    const char *end = srcset;
    while (*end != '\0' && !isspace((unsigned char)*end)) {
        end++;
    }
    /* A comma inside an address belongs to it; one at its end separates. */
    while (end > srcset && end[-1] == ',') {
        end--;
    }
    const size_t len = (size_t)(end - srcset);
    if (len == 0 || len + 1U > out_len) {
        return false;
    }

    memcpy(out, srcset, len);
    out[len] = '\0';
    return true;
}

static bool web_tag_image_src(const char *tag, char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    static const char *const attrs[] = {
        "src",
        "data-src",
        "data-original",
        "data-lazy-src",
    };
    for (size_t i = 0; i < sizeof(attrs) / sizeof(attrs[0]); i++) {
        if (web_tag_url(tag, attrs[i], out, out_len)) {
            return true;
        }
    }

    /* One more byte than an address shows whether the first one ended. */
    char srcset[WEB_URL_MAX + 1U];
    bool cut;
    if (!web_tag_attr_copy(tag, "srcset", srcset, sizeof(srcset), &cut) ||
        (cut && strpbrk(srcset + strspn(srcset, " \t\r\n"), " \t\r\n") == NULL)) {
        return false;
    }
    return web_srcset_first_url(srcset, out, out_len);
}

static void web_lower_ascii(char *text)
{
    if (text == NULL) {
        return;
    }
    for (; *text != '\0'; text++) {
        *text = (char)tolower((unsigned char)*text);
    }
}

static int web_add_link(const char *href)
{
    if (href == NULL || href[0] == '\0' || web.links == NULL ||
        web.link_count >= WEB_LINK_COUNT) {
        return -1;
    }
    if (href[0] == '#') {
        return -1;
    }

    const int index = (int)web.link_count++;
    strlcpy(web.links[index].href, href, sizeof(web.links[index].href));
    snprintf(web.links[index].title, sizeof(web.links[index].title), "%d", index + 1);
    return index;
}

/* A link's number waits for its first text, so a picture or a block inside the
 * link does not leave the number alone on a line. */
static void web_append_link_number(int *pending_link, web_line_style_t style)
{
    if (*pending_link >= 0) {
        char prefix[16];
        snprintf(prefix, sizeof(prefix), "[%d] ", *pending_link + 1);
        web_append_text(prefix, *pending_link, style);
        *pending_link = -1;
    }
}

/* Labels a link that ended without text with the description of its picture.
 * The label gets its own line, because a line can only select one link. */
static bool web_finish_link(int *pending_link, int image_index)
{
    const int link = *pending_link;
    if (link < 0) {
        return false;
    }
    web_append_link_number(pending_link, WEB_LINE_LINK);
    if (image_index >= 0) {
        web_append_text(web.images[image_index].alt, link, WEB_LINE_LINK);
        web_newline(WEB_LINE_NORMAL);
    }
    return true;
}

static int web_add_form(const char *action, const char *method)
{
    if (web.forms == NULL || web.form_count >= WEB_FORM_COUNT) {
        return -1;
    }

    const int index = (int)web.form_count++;
    web.forms[index].action[0] = '\0';
    if (action != NULL) {
        strlcpy(web.forms[index].action, action, sizeof(web.forms[index].action));
    }
    strlcpy(web.forms[index].method,
            method != NULL && method[0] != '\0' ? method : "get",
            sizeof(web.forms[index].method));
    web_lower_ascii(web.forms[index].method);
    return index;
}

static int web_add_control(web_control_type_t type,
                           int form_index,
                           const char *name,
                           const char *value,
                           const char *label,
                           bool checked,
                           bool visible)
{
    if (web.controls == NULL || web.control_count >= WEB_CONTROL_COUNT) {
        return -1;
    }

    const int index = (int)web.control_count++;
    web_control_t *control = &web.controls[index];
    char preserved_value[WEB_CONTROL_VALUE_MAX];
    preserved_value[0] = '\0';
    const bool preserve_value = web.reflowing &&
        (size_t)index < web.preserved_control_count &&
        control->type == type &&
        control->form_index == form_index &&
        strcmp(control->name, name != NULL ? name : "") == 0;
    const bool preserved_checked = preserve_value && control->checked;
    if (preserve_value) {
        strlcpy(preserved_value, control->value, sizeof(preserved_value));
    }
    memset(control, 0, sizeof(*control));
    control->type = type;
    control->form_index = (int16_t)form_index;
    control->checked = checked;
    control->visible = visible;
    if (name != NULL) {
        strlcpy(control->name, name, sizeof(control->name));
    }
    if (value != NULL) {
        strlcpy(control->value, value, sizeof(control->value));
    }
    if (label != NULL && label[0] != '\0') {
        strlcpy(control->label, label, sizeof(control->label));
    } else if (name != NULL && name[0] != '\0') {
        strlcpy(control->label, name, sizeof(control->label));
    } else if (type == WEB_CONTROL_SUBMIT) {
        strlcpy(control->label, "submit", sizeof(control->label));
    }
    if (preserve_value) {
        strlcpy(control->value, preserved_value, sizeof(control->value));
        control->checked = preserved_checked;
    }

    return index;
}

static void web_add_control_line(int control_index)
{
    if (control_index < 0 || web.lines == NULL || web.line_count >= WEB_LINE_COUNT) {
        return;
    }

    web_newline(WEB_LINE_CONTROL);
    web_line_t *line = web_current_line(WEB_LINE_CONTROL);
    if (line == NULL) {
        return;
    }
    line->control_index = (int16_t)control_index;
    line->style = WEB_LINE_CONTROL;
    line->height = (uint16_t)(web_text_metrics().line_height + 8U);
    web_newline(WEB_LINE_NORMAL);
}

static int web_add_image(const char *src, const char *alt)
{
    if (src == NULL || src[0] == '\0' || web.images == NULL ||
        web.image_count >= WEB_IMAGE_COUNT) {
        return -1;
    }

    const int index = (int)web.image_count++;
    web_image_t *image = &web.images[index];
    if (web.reflowing &&
        (size_t)index < web.preserved_image_count &&
        strcmp(image->src, src) == 0) {
        strlcpy(image->alt, alt != NULL ? alt : "", sizeof(image->alt));
        return index;
    }
    if (web.reflowing && (size_t)index < web.preserved_image_count) {
        web_free_image_data(image);
    }
    memset(image, 0, sizeof(*image));
    strlcpy(image->src, src, sizeof(image->src));
    if (alt != NULL) {
        strlcpy(image->alt, alt, sizeof(image->alt));
    }
    image->status_code = -1;
    return index;
}

static void web_add_image_line(int image_index, int current_link)
{
    if (image_index < 0 || web.lines == NULL || web.line_count >= WEB_LINE_COUNT) {
        return;
    }

    web_newline(WEB_LINE_IMAGE);
    web_line_t *line = web_current_line(WEB_LINE_IMAGE);
    if (line == NULL) {
        return;
    }
    line->image_index = (int16_t)image_index;
    line->link_index = (int16_t)current_link;
    line->style = WEB_LINE_IMAGE;
    line->height = 22;

    const web_image_t *image = &web.images[image_index];
    if (image->alt[0] != '\0') {
        snprintf(line->text, sizeof(line->text), "[image: %s]", image->alt);
    } else {
        strlcpy(line->text, "[image]", sizeof(line->text));
    }
    web_newline(WEB_LINE_NORMAL);
}

static bool web_item_seen(web_item_type_t type, int index)
{
    for (size_t i = 0; i < web.item_count; i++) {
        if (web.items[i].type == type && web.items[i].index == index) {
            return true;
        }
    }
    return false;
}

static void web_rebuild_items(void)
{
    if (web.items == NULL || web.lines == NULL) {
        return;
    }

    web.item_count = 0;
    memset(web.items, 0, sizeof(web.items[0]) * WEB_ITEM_COUNT);
    for (size_t i = 0; i < web.line_count && web.item_count < WEB_ITEM_COUNT; i++) {
        const web_line_t *line = &web.lines[i];
        if (line->link_index >= 0 && !web_item_seen(WEB_ITEM_LINK, line->link_index)) {
            web.items[web.item_count++] = (web_item_t) {
                .type = WEB_ITEM_LINK,
                .index = line->link_index,
                .line_index = (int16_t)i,
            };
        }
        if (line->control_index >= 0 && !web_item_seen(WEB_ITEM_CONTROL, line->control_index)) {
            web.items[web.item_count++] = (web_item_t) {
                .type = WEB_ITEM_CONTROL,
                .index = line->control_index,
                .line_index = (int16_t)i,
            };
        }
    }
}

static bool web_line_selected(const web_line_t *line)
{
    if (line == NULL || web.selected_item < 0 || web.selected_item >= (int)web.item_count) {
        return false;
    }
    const web_item_t *item = &web.items[web.selected_item];
    if (item->type == WEB_ITEM_LINK) {
        return line->link_index == item->index;
    }
    return line->control_index == item->index;
}

static bool web_tag_is_block(const char *name)
{
    return strcmp(name, "p") == 0 ||
        strcmp(name, "div") == 0 ||
        strcmp(name, "section") == 0 ||
        strcmp(name, "article") == 0 ||
        strcmp(name, "header") == 0 ||
        strcmp(name, "footer") == 0 ||
        strcmp(name, "tr") == 0 ||
        strcmp(name, "table") == 0 ||
        strcmp(name, "form") == 0 ||
        strcmp(name, "blockquote") == 0;
}

static bool web_tag_is_heading(const char *name)
{
    return strcmp(name, "h1") == 0 ||
        strcmp(name, "h2") == 0 ||
        strcmp(name, "h3") == 0 ||
        strcmp(name, "h4") == 0 ||
        strcmp(name, "h5") == 0 ||
        strcmp(name, "h6") == 0 ||
        strcmp(name, "title") == 0;
}

static void web_skip_element(const char *html, size_t len, size_t *index, const char *name)
{
    char needle[24];
    snprintf(needle, sizeof(needle), "</%s", name);

    for (size_t i = *index + 1U; i + strlen(needle) < len; i++) {
        if (html[i] == '<' && strncasecmp(html + i, needle, strlen(needle)) == 0) {
            while (i < len && html[i] != '>') {
                i++;
            }
            *index = i < len ? i : len - 1U;
            return;
        }
    }
    *index = len - 1U;
}

static void web_parse_html(void)
{
    if (web.html == NULL || web.lines == NULL || web.links == NULL) {
        return;
    }

    web.line_count = 0;
    web.link_count = 0;
    web.control_count = 0;
    web.form_count = 0;
    web.image_count = 0;
    web.item_count = 0;
    web.direct_image_document = false;
    int current_link = -1;
    int pending_link = -1;  /* link whose number was not written yet */
    int link_image = -1;
    int current_form = -1;
    web_line_style_t current_style = WEB_LINE_NORMAL;

    char *html = (char *)web.html;
    const size_t len = web.html_len;
    bool last_was_space = true;

    for (size_t i = 0; i < len && !web.stop_requested; i++) {
        const char ch = html[i];
        if (ch == '<' && len - i >= 4U && memcmp(html + i, "<!--", 4) == 0) {
            /* A comment may contain tags, so only its own end closes it. */
            i += 2U;
            while (i < len && (len - i < 3U || memcmp(html + i, "-->", 3) != 0)) {
                i++;
            }
            i += 2U;
            continue;
        }
        if (ch == '<') {
            size_t end = i + 1U;
            bool quoted = false;
            char quote = '\0';
            while (end < len) {
                const char tag_ch = html[end];
                if (quoted) {
                    if (tag_ch == quote) {
                        quoted = false;
                    }
                } else if (tag_ch == '"' || tag_ch == '\'') {
                    quoted = true;
                    quote = tag_ch;
                } else if (tag_ch == '>') {
                    break;
                }
                end++;
            }
            if (end >= len) {
                break;
            }

            /* Read the whole tag in place. Its '>' comes back before moving on,
             * because the page is parsed again when its layout changes. */
            html[end] = '\0';
            const char *tag = html + i + 1U;

            char name[24];
            web_copy_lower_name(tag, name, sizeof(name));
            const bool closing = tag[0] == '/';

            if (name[0] == '\0' || name[0] == '!' || name[0] == '?') {
                html[end] = '>';
                i = end;
                continue;
            }
            if (!closing && (strcmp(name, "script") == 0 || strcmp(name, "style") == 0)) {
                html[end] = '>';
                i = end;
                web_skip_element(html, len, &i, name);
                continue;
            }

            if (closing) {
                if (strcmp(name, "a") == 0) {
                    if (web_finish_link(&pending_link, link_image)) {
                        last_was_space = link_image >= 0;
                    }
                    current_link = -1;
                    current_style = WEB_LINE_NORMAL;
                } else if (strcmp(name, "form") == 0) {
                    current_form = -1;
                    web_newline(WEB_LINE_NORMAL);
                    last_was_space = true;
                } else if (web_tag_is_heading(name)) {
                    current_style = WEB_LINE_NORMAL;
                    web_newline(WEB_LINE_NORMAL);
                    last_was_space = true;
                } else if (web_tag_is_block(name) || strcmp(name, "li") == 0) {
                    web_newline(WEB_LINE_NORMAL);
                    last_was_space = true;
                }
                html[end] = '>';
                i = end;
                continue;
            }

            if (strcmp(name, "br") == 0) {
                web_newline(current_style);
                last_was_space = true;
            } else if (strcmp(name, "base") == 0) {
                char href[WEB_URL_MAX];
                if (web_tag_url(tag, "href", href, sizeof(href))) {
                    char resolved[WEB_URL_MAX];
                    if (web_resolve_url(web_current_base_url(), href, resolved, sizeof(resolved))) {
                        strlcpy(web.base_url, resolved, sizeof(web.base_url));
                        SOLAR_OS_LOGD(TAG, "base URL %s", web.base_url);
                    }
                }
            } else if (strcmp(name, "form") == 0) {
                char action[WEB_URL_MAX] = "";
                char method[8] = "get";
                bool action_cut;
                (void)web_tag_attr_copy(tag, "action", action, sizeof(action), &action_cut);
                if (action_cut) {
                    /* Sending the form then reports a bad action. */
                    strlcpy(action, "about:invalid", sizeof(action));
                }
                (void)web_tag_attr(tag, "method", method, sizeof(method));
                current_form = web_add_form(action, method);
                web_newline(WEB_LINE_NORMAL);
                last_was_space = true;
            } else if (strcmp(name, "input") == 0) {
                char type[24] = "text";
                char name_attr[WEB_CONTROL_NAME_MAX] = "";
                char value[WEB_CONTROL_VALUE_MAX] = "";
                char label[WEB_CONTROL_VALUE_MAX] = "";
                if (!web_tag_attr(tag, "type", type, sizeof(type))) {
                    strlcpy(type, "text", sizeof(type));
                }
                (void)web_tag_attr(tag, "name", name_attr, sizeof(name_attr));
                (void)web_tag_attr(tag, "value", value, sizeof(value));
                (void)web_tag_attr(tag, "placeholder", label, sizeof(label));
                web_lower_ascii(type);

                web_control_type_t control_type = WEB_CONTROL_TEXT;
                bool visible = true;
                if (strcmp(type, "hidden") == 0) {
                    control_type = WEB_CONTROL_HIDDEN;
                    visible = false;
                } else if (strcmp(type, "checkbox") == 0) {
                    control_type = WEB_CONTROL_CHECKBOX;
                    if (value[0] == '\0') {
                        strlcpy(value, "on", sizeof(value));
                    }
                } else if (strcmp(type, "radio") == 0) {
                    control_type = WEB_CONTROL_RADIO;
                    if (value[0] == '\0') {
                        strlcpy(value, "on", sizeof(value));
                    }
                } else if (strcmp(type, "submit") == 0 || strcmp(type, "button") == 0) {
                    control_type = WEB_CONTROL_SUBMIT;
                    if (value[0] == '\0') {
                        strlcpy(value, "submit", sizeof(value));
                    }
                    if (label[0] == '\0') {
                        strlcpy(label, value, sizeof(label));
                    }
                } else if (strcmp(type, "password") == 0 ||
                           strcmp(type, "search") == 0 ||
                           strcmp(type, "email") == 0 ||
                           strcmp(type, "url") == 0 ||
                           strcmp(type, "number") == 0) {
                    control_type = WEB_CONTROL_TEXT;
                } else if (strcmp(type, "text") != 0) {
                    visible = false;
                }

                const int control = (!visible && control_type != WEB_CONTROL_HIDDEN) ?
                    -1 :
                    web_add_control(control_type,
                                    current_form,
                                    name_attr,
                                    value,
                                    label,
                                    web_tag_has_attr(tag, "checked"),
                                    visible);
                if (control >= 0 && visible) {
                    web_add_control_line(control);
                    last_was_space = true;
                }
            } else if (strcmp(name, "li") == 0) {
                web_newline(WEB_LINE_NORMAL);
                web_append_text("* ", -1, WEB_LINE_NORMAL);
                last_was_space = false;
            } else if (web_tag_is_block(name)) {
                web_newline(WEB_LINE_NORMAL);
                last_was_space = true;
            } else if (web_tag_is_heading(name)) {
                web_newline(WEB_LINE_HEADING);
                current_style = WEB_LINE_HEADING;
                last_was_space = true;
            } else if (strcmp(name, "a") == 0) {
                char href[WEB_URL_MAX];
                if (web_tag_url(tag, "href", href, sizeof(href))) {
                    (void)web_finish_link(&pending_link, link_image);
                    current_link = web_add_link(href);
                    pending_link = current_link;
                    link_image = -1;
                    if (current_link >= 0) {
                        current_style = WEB_LINE_LINK;
                        last_was_space = false;
                    }
                }
            } else if (strcmp(name, "img") == 0) {
                char src[WEB_URL_MAX];
                char alt[WEB_LINK_TITLE_MAX];
                src[0] = '\0';
                alt[0] = '\0';
                (void)web_tag_image_src(tag, src, sizeof(src));
                (void)web_tag_attr(tag, "alt", alt, sizeof(alt));
                const int image = web_add_image(src, alt);
                if (image >= 0) {
                    web_add_image_line(image, current_link);
                    if (link_image < 0) {
                        link_image = image;
                    }
                    last_was_space = true;
                } else if (alt[0] != '\0') {
                    web_append_link_number(&pending_link, WEB_LINE_LINK);
                    web_append_text("[image: ", current_link, WEB_LINE_NORMAL);
                    web_append_text(alt, current_link, WEB_LINE_NORMAL);
                    web_append_text("]", current_link, WEB_LINE_NORMAL);
                    last_was_space = false;
                } else {
                    web_append_link_number(&pending_link, WEB_LINE_LINK);
                    web_append_text("[image]", current_link, WEB_LINE_NORMAL);
                    last_was_space = false;
                }
            }
            html[end] = '>';
            i = end;
            continue;
        }

        if (ch == '&') {
            web_append_link_number(&pending_link, current_style);
            web_append_entity(html, len, &i, current_link, current_style);
            last_was_space = false;
            continue;
        }
        if (isspace((unsigned char)ch)) {
            if (!last_was_space) {
                web_append_char(' ', current_link, current_style);
                last_was_space = true;
            }
            continue;
        }
        if ((unsigned char)ch >= 0x20U) {
            web_append_link_number(&pending_link, current_style);
            web_append_char(ch, current_link, current_style);
            last_was_space = false;
        }
    }

    (void)web_finish_link(&pending_link, link_image);
    if (web.line_count == 0) {
        web_append_text("(empty page)", -1, WEB_LINE_STATUS);
    }
    if (web.reflowing && web.images != NULL) {
        for (size_t i = web.image_count; i < web.preserved_image_count; i++) {
            web_free_image_data(&web.images[i]);
            memset(&web.images[i], 0, sizeof(web.images[i]));
        }
    }
    web_rebuild_items();
}

static bool web_base_parts(const char *base,
                           char *scheme_host,
                           size_t scheme_host_len,
                           char *dir,
                           size_t dir_len)
{
    if (base == NULL || scheme_host == NULL || scheme_host_len == 0 ||
        dir == NULL || dir_len == 0) {
        return false;
    }
    scheme_host[0] = '\0';
    dir[0] = '\0';

    const char *scheme = strstr(base, "://");
    if (scheme == NULL) {
        return false;
    }
    const char *host = scheme + 3;
    const char *path = host + strcspn(host, "/?#");
    const size_t host_len = (size_t)(path - base);
    if (host_len + 1U > scheme_host_len) {
        return false;
    }
    memcpy(scheme_host, base, host_len);
    scheme_host[host_len] = '\0';

    if (*path != '/') {
        strlcpy(dir, "/", dir_len);
        return true;
    }

    const char *end = path + strcspn(path, "?#");
    while (end[-1] != '/') {
        end--;
    }
    const size_t path_len = (size_t)(end - path);
    if (path_len + 1U > dir_len) {
        return false;
    }
    memcpy(dir, path, path_len);
    dir[path_len] = '\0';
    return true;
}

static bool web_copy_url_no_fragment(const char *url, char *out, size_t out_len)
{
    if (url == NULL || out == NULL || out_len == 0) {
        return false;
    }

    while (*url != '\0' && isspace((unsigned char)*url)) {
        url++;
    }

    size_t len = strcspn(url, "#");
    while (len > 0 && isspace((unsigned char)url[len - 1U])) {
        len--;
    }
    if (len == 0 || len + 1U > out_len) {
        out[0] = '\0';
        return false;
    }

    memcpy(out, url, len);
    out[len] = '\0';
    return true;
}

static bool web_url_has_scheme(const char *href)
{
    if (href == NULL) {
        return false;
    }
    for (const char *p = href; *p != '\0'; p++) {
        if (*p == ':') {
            return true;
        }
        if (*p == '/' || *p == '?' || *p == '#') {
            return false;
        }
    }
    return false;
}

static void web_url_pop_dir(char *dir, size_t dir_len)
{
    if (dir == NULL || dir_len == 0) {
        return;
    }
    size_t len = strlen(dir);
    if (len <= 1U) {
        strlcpy(dir, "/", dir_len);
        return;
    }
    if (dir[len - 1U] == '/') {
        dir[--len] = '\0';
    }

    char *slash = strrchr(dir, '/');
    if (slash == NULL || slash == dir) {
        strlcpy(dir, "/", dir_len);
        return;
    }
    slash[1] = '\0';
}

static bool web_resolve_url(const char *base, const char *href, char *out, size_t out_len)
{
    if (href == NULL || href[0] == '\0' || out == NULL || out_len == 0) {
        return false;
    }
    out[0] = '\0';

    char ref[WEB_URL_MAX];
    if (!web_copy_url_no_fragment(href, ref, sizeof(ref))) {
        return false;
    }
    if (web_url_supported(ref)) {
        /* Network pages and redirects cannot load files from local storage. */
        if (web_file_url_path(ref) != NULL && web_file_url_path(base) == NULL) {
            return false;
        }
        return strlcpy(out, ref, out_len) < out_len;
    }
    if (web_url_has_scheme(ref)) {
        return false;
    }

    char scheme_host[WEB_URL_MAX];
    char dir[WEB_URL_MAX];
    if (!web_base_parts(base, scheme_host, sizeof(scheme_host), dir, sizeof(dir))) {
        return false;
    }

    if (strncmp(ref, "//", 2) == 0) {
        const char *sep = strstr(base, "://");
        if (sep == NULL) {
            return false;
        }
        const size_t scheme_len = (size_t)(sep - base);
        if (scheme_len + 1U + strlen(ref) + 1U > out_len) {
            return false;
        }
        memcpy(out, base, scheme_len);
        out[scheme_len] = ':';
        strlcpy(out + scheme_len + 1U, ref, out_len - scheme_len - 1U);
        return web_url_supported(out);
    }

    int written;
    if (ref[0] == '?') {
        char base_page[WEB_URL_MAX];
        if (!web_copy_url_no_fragment(base, base_page, sizeof(base_page))) {
            return false;
        }
        char *query = strchr(base_page, '?');
        if (query != NULL) {
            *query = '\0';
        }
        written = snprintf(out, out_len, "%s%s", base_page, ref);
    } else if (ref[0] == '/') {
        written = snprintf(out, out_len, "%s%s", scheme_host, ref);
    } else {
        const char *rel = ref;
        while (strncmp(rel, "./", 2) == 0) {
            rel += 2;
        }
        while (strncmp(rel, "../", 3) == 0) {
            web_url_pop_dir(dir, sizeof(dir));
            rel += 3;
            while (strncmp(rel, "./", 2) == 0) {
                rel += 2;
            }
        }
        written = snprintf(out, out_len, "%s%s%s", scheme_host, dir, rel);
    }
    return written > 0 && (size_t)written < out_len;
}

static const char *web_current_base_url(void)
{
    return web.base_url[0] != '\0' ? web.base_url : web.url;
}

static esp_err_t web_resolve_file_path(const char *url, char *path, size_t path_len)
{
    const char *source = web_file_url_path(url);
    if (source == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char decoded[WEB_URL_MAX];
    const char *end = source + strcspn(source, "?#");
    size_t len = 0;
    while (source < end) {
        unsigned char ch = *source++;
        if (ch == '%') {
            if (end - source < 2 || !isxdigit((unsigned char)source[0]) ||
                !isxdigit((unsigned char)source[1])) {
                return ESP_ERR_INVALID_ARG;
            }
            const char hex[] = {source[0], source[1], '\0'};
            ch = (unsigned char)strtoul(hex, NULL, 16);
            source += 2;
        }
        if (ch < 32U || ch == 127U || ch == '\\') {
            return ESP_ERR_INVALID_ARG;
        }
        if (len + 1U >= sizeof(decoded)) {
            return ESP_ERR_INVALID_SIZE;
        }
        decoded[len++] = (char)ch;
    }
    decoded[len] = '\0';
    return solar_os_storage_resolve_path(decoded, path, path_len);
}

static esp_err_t web_read_file(const char *url, uint8_t *data, size_t capacity,
                               size_t *len, bool *truncated)
{
    *len = 0;
    *truncated = false;
    char path[SOLAR_OS_STORAGE_LONG_PATH_MAX];
    const esp_err_t err = web_resolve_file_path(url, path, sizeof(path));
    if (err != ESP_OK) {
        return err;
    }

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return ESP_FAIL;
    }

    while (*len < capacity && !web.stop_requested) {
        const size_t remaining = capacity - *len;
        const size_t chunk = remaining < 4096U ? remaining : 4096U;
        const size_t read = fread(data + *len, 1, chunk, file);
        *len += read;
        if (read < chunk) {
            break;
        }
    }
    if (*len == capacity && !web.stop_requested) {
        *truncated = fgetc(file) != EOF;
    }
    const bool failed = ferror(file) || web.stop_requested;
    fclose(file);
    return failed ? ESP_FAIL : ESP_OK;
}

#if CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
typedef struct {
    const char *url;
    uint8_t *data;
    size_t capacity;
    size_t *len;
    bool *truncated;
    SemaphoreHandle_t done;
    esp_err_t result;
} web_file_read_t;

static void web_file_task(void *arg)
{
    web_file_read_t *read = arg;
    read->result = web_read_file(read->url, read->data, read->capacity,
                                 read->len, read->truncated);
    xSemaphoreGive(read->done);
    solar_os_task_delete_internal(NULL);
}
#endif

static esp_err_t web_fetch_file(const char *url, uint8_t *data, size_t capacity,
                                size_t *len, bool *truncated)
{
#if CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    /* A flash-backed mount can disable the cache during VFS calls. */
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (done == NULL) {
        return ESP_ERR_NO_MEM;
    }
    web_file_read_t read = {
        .url = url,
        .data = data,
        .capacity = capacity,
        .len = len,
        .truncated = truncated,
        .done = done,
    };
    esp_err_t err = ESP_ERR_NO_MEM;
    if (solar_os_task_create_pinned_internal(web_file_task, "web-file",
        WEB_FILE_TASK_STACK, &read, WEB_TASK_PRIORITY, NULL, tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND) == pdPASS) {
        xSemaphoreTake(done, portMAX_DELAY);
        err = read.result;
    }
    vSemaphoreDelete(done);
    return err;
#else
    return web_read_file(url, data, capacity, len, truncated);
#endif
}

typedef struct {
    uint8_t *data;
    size_t len;
    size_t max_len;
    bool truncated;
    char redirect_url[WEB_URL_MAX];
} web_fetch_buffer_t;

static esp_err_t web_fetch_event(const solar_os_http_event_t *event, void *user_data)
{
    if (event == NULL) {
        return ESP_OK;
    }
    if (web.stop_requested) {
        return ESP_FAIL;
    }
    if (event->type == SOLAR_OS_HTTP_EVENT_HEADER) {
        web_fetch_buffer_t *buffer = user_data;
        if (buffer != NULL &&
            event->header_name != NULL &&
            event->header_value != NULL &&
            strcasecmp(event->header_name, "Location") == 0) {
            strlcpy(buffer->redirect_url, event->header_value, sizeof(buffer->redirect_url));
        }
        return ESP_OK;
    }
    if (event->type != SOLAR_OS_HTTP_EVENT_DATA) {
        return ESP_OK;
    }
    if (web_http_event_is_redirect_body(event)) {
        return ESP_OK;
    }

    web_fetch_buffer_t *buffer = user_data;
    if (buffer == NULL || buffer->data == NULL || event->data == NULL || event->data_len == 0) {
        return ESP_OK;
    }

    const size_t len = event->data_len;
    const size_t remaining = buffer->max_len - buffer->len;
    const size_t copy_len = len < remaining ? len : remaining;
    if (copy_len > 0) {
        memcpy(buffer->data + buffer->len, event->data, copy_len);
        buffer->len += copy_len;
    }
    if (copy_len < len) {
        buffer->truncated = true;
    }
    return ESP_OK;
}

static esp_err_t web_fetch_bytes(const char *url,
                                 size_t max_len,
                                 uint8_t **out_data,
                                 size_t *out_len,
                                 bool *out_truncated,
                                 int *out_status)
{
    if (url == NULL || out_data == NULL || out_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *out_data = NULL;
    *out_len = 0;
    if (out_truncated != NULL) {
        *out_truncated = false;
    }
    if (out_status != NULL) {
        *out_status = -1;
    }

    char current_url[WEB_URL_MAX];
    if (strlcpy(current_url, url, sizeof(current_url)) >= sizeof(current_url)) {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t *data = web_malloc(max_len, "web.fetch");
    if (data == NULL) {
        return ESP_ERR_NO_MEM;
    }

    if (web_file_url_path(current_url) != NULL) {
        bool truncated = false;
        esp_err_t err = web_fetch_file(current_url, data, max_len, out_len, &truncated);
        if (out_truncated != NULL) {
            *out_truncated = truncated;
        }
        if (err != ESP_OK || truncated) {
            solar_os_memory_free(data);
            *out_len = 0;
            return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
        }
        *out_data = data;
        return ESP_OK;
    }

    web_fetch_buffer_t buffer = {
        .data = data,
        .max_len = max_len,
    };
    esp_err_t err = ESP_FAIL;
    int status = -1;
    for (int redirect = 0; redirect <= WEB_REDIRECT_MAX && !web.stop_requested; redirect++) {
        buffer.len = 0;
        buffer.truncated = false;
        buffer.redirect_url[0] = '\0';

        const solar_os_http_request_options_t options = {
            .url = current_url,
            .method = SOLAR_OS_HTTP_METHOD_GET,
            .timeout_ms = WEB_TIMEOUT_MS,
            .follow_redirects = false,
            .event_handler = web_fetch_event,
            .receive_buffer_size = 1024,
            .transmit_buffer_size = 512,
            .user_agent = "SolarOS-web/0.1",
            .user_data = &buffer,
        };

        solar_os_http_request_t *request = NULL;
        err = solar_os_http_request_create(&options, &request);
        if (err != ESP_OK) {
            solar_os_memory_free(data);
            return err;
        }

        web_publish_request(request);
        solar_os_http_response_t response;
        err = solar_os_http_request_perform(request, &response);
        status = response.status_code;
        web_release_request(request);

        if (out_status != NULL) {
            *out_status = status;
        }
        if (out_truncated != NULL) {
            *out_truncated = buffer.truncated;
        }

        if (err == ESP_OK &&
            status >= 300 &&
            status < 400 &&
            buffer.redirect_url[0] != '\0') {
            char next_url[WEB_URL_MAX];
            if (!web_resolve_url(current_url, buffer.redirect_url, next_url, sizeof(next_url))) {
                solar_os_memory_free(data);
                return ESP_FAIL;
            }
            SOLAR_OS_LOGI(TAG, "redirect %d: %s -> %s", status, current_url, next_url);
            strlcpy(current_url, next_url, sizeof(current_url));
            continue;
        }

        break;
    }

    if (out_status != NULL) {
        *out_status = status;
    }
    if (out_truncated != NULL) {
        *out_truncated = buffer.truncated;
    }
    if (err != ESP_OK) {
        solar_os_memory_free(data);
        return err;
    }
    if (status < 200 || status >= 300 || buffer.truncated) {
        solar_os_memory_free(data);
        return ESP_FAIL;
    }

    *out_data = data;
    *out_len = buffer.len;
    return ESP_OK;
}

static bool web_bytes_are_webp(const uint8_t *data, size_t len)
{
    return data != NULL &&
        len >= 12U &&
        memcmp(data, "RIFF", 4) == 0 &&
        memcmp(data + 8, "WEBP", 4) == 0;
}

static bool web_detect_image_format(const uint8_t *data,
                                    size_t len,
                                    web_image_decoder_t *decoder,
                                    const char **format)
{
    if (decoder != NULL) {
        *decoder = WEB_IMAGE_DECODE_NONE;
    }
    if (format != NULL) {
        *format = "image";
    }
    if (data == NULL || len < 2U) {
        return false;
    }

    if (data[0] == 0xff && data[1] == 0xd8) {
        if (decoder != NULL) {
            *decoder = WEB_IMAGE_DECODE_STB;
        }
        if (format != NULL) {
            *format = "JPEG";
        }
        return true;
    }
    if (len >= 8U &&
        data[0] == 0x89 &&
        data[1] == 'P' &&
        data[2] == 'N' &&
        data[3] == 'G' &&
        data[4] == 0x0d &&
        data[5] == 0x0a &&
        data[6] == 0x1a &&
        data[7] == 0x0a) {
        if (decoder != NULL) {
            *decoder = WEB_IMAGE_DECODE_STB;
        }
        if (format != NULL) {
            *format = "PNG";
        }
        return true;
    }
    if (len >= 3U && memcmp(data, "GIF", 3) == 0) {
        if (decoder != NULL) {
            *decoder = WEB_IMAGE_DECODE_STB;
        }
        if (format != NULL) {
            *format = "GIF";
        }
        return true;
    }
    if (web_bytes_are_webp(data, len)) {
        if (decoder != NULL) {
            *decoder = WEB_IMAGE_DECODE_WEBP;
        }
        if (format != NULL) {
            *format = "WebP";
        }
        return true;
    }
    return false;
}

static bool web_url_ext_eq(const char *dot, const char *end, const char *ext)
{
    const size_t dot_len = (size_t)(end - dot);
    return dot_len == strlen(ext) && strncasecmp(dot, ext, dot_len) == 0;
}

static const char *web_url_extension(const char *url, const char **out_end)
{
    if (out_end != NULL) {
        *out_end = NULL;
    }
    if (url == NULL) {
        return NULL;
    }

    const char *end = strpbrk(url, "?#");
    if (end == NULL) {
        end = url + strlen(url);
    }
    const char *dot = end;
    while (dot > url && dot[-1] != '/' && dot[-1] != ':') {
        dot--;
        if (*dot == '.') {
            if (out_end != NULL) {
                *out_end = end;
            }
            return dot;
        }
    }
    return NULL;
}

static bool web_url_looks_like_image(const char *url)
{
    const char *end = NULL;
    const char *dot = web_url_extension(url, &end);
    if (dot == NULL || end == NULL) {
        return false;
    }

    return web_url_ext_eq(dot, end, ".jpg") ||
        web_url_ext_eq(dot, end, ".jpeg") ||
        web_url_ext_eq(dot, end, ".png") ||
        web_url_ext_eq(dot, end, ".gif") ||
        web_url_ext_eq(dot, end, ".webp");
}

static bool web_url_looks_like_mjpeg(const char *url)
{
    const char *end = NULL;
    const char *dot = web_url_extension(url, &end);
    if (dot == NULL || end == NULL) {
        return false;
    }

    return web_url_ext_eq(dot, end, ".mjpeg") ||
        web_url_ext_eq(dot, end, ".mjpg");
}

static bool web_url_is_unsupported_image(const char *url)
{
    const char *end = NULL;
    const char *dot = web_url_extension(url, &end);
    if (dot == NULL || end == NULL) {
        return false;
    }

    return web_url_ext_eq(dot, end, ".svg") ||
        web_url_ext_eq(dot, end, ".svgz");
}

static void web_apply_image_layout(web_image_t *image,
                                   uint32_t width,
                                   uint32_t height,
                                   const char *src,
                                   const char *format)
{
    image->width = width;
    image->height = height;
    image->loaded = true;

    uint32_t draw_width = width;
    uint32_t draw_height = height;
    const uint32_t max_width = 400U - (2U * WEB_MARGIN_X);
    if (draw_width > max_width) {
        draw_height = (draw_height * max_width) / draw_width;
        draw_width = max_width;
    }
    if (draw_height > WEB_IMAGE_MAX_HEIGHT) {
        draw_width = (draw_width * WEB_IMAGE_MAX_HEIGHT) / draw_height;
        draw_height = WEB_IMAGE_MAX_HEIGHT;
    }
    if (draw_width == 0) {
        draw_width = 1;
    }
    if (draw_height == 0) {
        draw_height = 1;
    }
    image->draw_width = (uint16_t)draw_width;
    image->draw_height = (uint16_t)draw_height;
    SOLAR_OS_LOGI(TAG,
                  "%s image loaded %" PRIu32 "x%" PRIu32 " draw=%ux%u stack_high_water=%u src=%s",
                  format != NULL ? format : "image",
                  width,
                  height,
                  (unsigned)image->draw_width,
                  (unsigned)image->draw_height,
                  (unsigned)uxTaskGetStackHighWaterMark(NULL),
                  src != NULL ? src : "");
}

static esp_err_t web_decode_image_bytes_internal(web_image_t *image,
                                                 const uint8_t *data,
                                                 size_t len,
                                                 const char *src,
                                                 bool apply_layout,
                                                 bool log_failure)
{
    if (image == NULL || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t *pixels = NULL;
    uint32_t width = 0;
    uint32_t height = 0;
    web_image_decoder_t decoder = WEB_IMAGE_DECODE_STB;
    const char *format = "image";
    (void)web_detect_image_format(data, len, &decoder, &format);

    esp_err_t err;
    if (decoder == WEB_IMAGE_DECODE_WEBP) {
        err = web.color_images ?
            solar_os_webp_decode_rgb(data,
                                     len,
                                     WEB_IMAGE_MAX_PIXELS,
                                     &pixels,
                                     &width,
                                     &height) :
            solar_os_webp_decode_gray(data,
                                      len,
                                      WEB_IMAGE_MAX_PIXELS,
                                      &pixels,
                                      &width,
                                      &height);
    } else {
        decoder = WEB_IMAGE_DECODE_STB;
        err = web.color_images ?
            solar_os_stb_decode_rgb(data,
                                    len,
                                    WEB_IMAGE_MAX_PIXELS,
                                    &pixels,
                                    &width,
                                    &height) :
            solar_os_stb_decode_gray(data,
                                     len,
                                     WEB_IMAGE_MAX_PIXELS,
                                     &pixels,
                                     &width,
                                     &height);
    }
    if (err != ESP_OK || pixels == NULL || width == 0 || height == 0) {
        if (pixels != NULL) {
            if (decoder == WEB_IMAGE_DECODE_WEBP) {
                solar_os_webp_free(pixels);
            } else {
                solar_os_stb_image_free(pixels);
            }
        }
        if (log_failure) {
            SOLAR_OS_LOGW(TAG,
                          "%s image decode failed: %s src=%s reason=%s bytes=%u",
                          format,
                          esp_err_to_name(err),
                          src != NULL ? src : "",
                          decoder == WEB_IMAGE_DECODE_STB ?
                              solar_os_stb_failure_reason() :
                              "webp decode failed",
                          (unsigned)len);
        }
        return err != ESP_OK ? err : ESP_FAIL;
    }

    web_free_image_data(image);
    image->pixels = pixels;
    image->channels = web.color_images ? 3U : 1U;
    image->decoder = decoder;
    if (apply_layout) {
        web_apply_image_layout(image, width, height, src, format);
    } else {
        image->width = width;
        image->height = height;
        image->loaded = true;
    }
    return ESP_OK;
}

static esp_err_t web_decode_image_bytes(web_image_t *image,
                                        const uint8_t *data,
                                        size_t len,
                                        const char *src)
{
    return web_decode_image_bytes_internal(image, data, len, src, true, true);
}

static esp_err_t web_mjpeg_decode_frame(const uint8_t *jpeg,
                                        size_t jpeg_len,
                                        void *user)
{
    web_http_worker_t *worker = user;
    if (worker == NULL || web.stop_requested) {
        return ESP_ERR_INVALID_STATE;
    }

    web_image_t image = {0};
    const esp_err_t error = web_decode_image_bytes_internal(
        &image, jpeg, jpeg_len, web.url, false, false);
    if (error != ESP_OK) {
        worker->decode_errors++;
        return ESP_OK;
    }

    worker->decoded_frames++;
    web_mjpeg_frame_t frame = {
        .pixels = image.pixels,
        .width = image.width,
        .height = image.height,
        .sequence = worker->decoded_frames,
        .dropped_frames = worker->dropped_frames +
            worker->parser.dropped_frames,
        .decode_errors = worker->decode_errors,
        .bytes_read = worker->bytes_read,
        .channels = image.channels,
        .decoder = image.decoder,
    };
    image.pixels = NULL;
    if (!web_publish_mjpeg_frame(&frame, worker)) {
        web_free_mjpeg_frame(&frame);
        if (web.stop_requested) {
            return ESP_ERR_INVALID_STATE;
        }
        worker->dropped_frames++;
    }
    return ESP_OK;
}

static void web_update_image_line_heights(void)
{
    if (web.lines == NULL || web.images == NULL) {
        return;
    }

    for (size_t i = 0; i < web.line_count; i++) {
        web_line_t *line = &web.lines[i];
        if (line->image_index < 0 || line->image_index >= (int)web.image_count) {
            continue;
        }
        const web_image_t *image = &web.images[line->image_index];
        line->height = image->loaded && image->draw_height > 0 ?
            (uint16_t)(image->draw_height + 4U) : 22U;
    }
}

static void web_load_images(void)
{
    for (size_t i = 0; i < web.image_count && !web.stop_requested; i++) {
        web_image_t *image = &web.images[i];
        image->attempted = true;

        char resolved[WEB_URL_MAX];
        if (!web_resolve_url(web_current_base_url(), image->src, resolved, sizeof(resolved))) {
            continue;
        }
        if (web_file_url_path(resolved) == NULL && !solar_os_network_path_get_preferred(NULL)) {
            continue;
        }
        if (web_url_is_unsupported_image(resolved)) {
            SOLAR_OS_LOGD(TAG, "skip unsupported image src=%s", resolved);
            continue;
        }

        char status[WEB_STATUS_MAX];
        snprintf(status, sizeof(status), "image %u/%u", (unsigned)(i + 1U), (unsigned)web.image_count);
        web_send_message(WEB_EVENT_STATUS, status);

        uint8_t *data = NULL;
        size_t len = 0;
        bool truncated = false;
        int status_code = -1;
        esp_err_t err = web_fetch_bytes(resolved,
                                        WEB_IMAGE_MAX_BYTES,
                                        &data,
                                        &len,
                                        &truncated,
                                        &status_code);
        image->status_code = status_code;
        image->truncated = truncated;
        if (err != ESP_OK || data == NULL || len == 0) {
            SOLAR_OS_LOGW(TAG,
                          "image fetch failed: %s status=%d truncated=%s max=%u src=%s",
                          esp_err_to_name(err),
                          status_code,
                          truncated ? "yes" : "no",
                          (unsigned)WEB_IMAGE_MAX_BYTES,
                          resolved);
            solar_os_memory_free(data);
            continue;
        }

        err = web_decode_image_bytes(image, data, len, resolved);
        solar_os_memory_free(data);
        if (err != ESP_OK) {
            continue;
        }
    }

    web_update_image_line_heights();
}

static esp_err_t web_build_image_document(const uint8_t *data, size_t len, const char *src)
{
    if (data == NULL || len == 0 || src == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    web.line_count = 0;
    web.link_count = 0;
    web.control_count = 0;
    web.form_count = 0;
    web.image_count = 0;
    web.item_count = 0;
    web.direct_image_document = true;

    const int image_index = web_add_image(src, "image");
    if (image_index < 0) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = web_decode_image_bytes(&web.images[image_index], data, len, src);
    if (err != ESP_OK) {
        return err;
    }

    web_add_image_line(image_index, -1);
    web_update_image_line_heights();
    web_rebuild_items();
    return ESP_OK;
}

static esp_err_t web_load_direct_image_document(uint32_t *out_bytes,
                                                bool *out_truncated,
                                                int *out_status)
{
    uint8_t *data = NULL;
    size_t len = 0;
    bool truncated = false;
    int status_code = -1;
    esp_err_t err = web_fetch_bytes(web.url,
                                    WEB_IMAGE_MAX_BYTES,
                                    &data,
                                    &len,
                                    &truncated,
                                    &status_code);
    if (out_bytes != NULL) {
        *out_bytes = (uint32_t)len;
    }
    if (out_truncated != NULL) {
        *out_truncated = truncated;
    }
    if (out_status != NULL) {
        *out_status = status_code;
    }
    if (err != ESP_OK || data == NULL || len == 0) {
        SOLAR_OS_LOGW(TAG,
                      "direct image fetch failed: %s status=%d truncated=%s max=%u src=%s",
                      esp_err_to_name(err),
                      status_code,
                      truncated ? "yes" : "no",
                      (unsigned)WEB_IMAGE_MAX_BYTES,
                      web.url);
        solar_os_memory_free(data);
        return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
    }

    err = web_build_image_document(data, len, web.url);
    solar_os_memory_free(data);
    return err;
}

/* Says what went wrong in words the reader can act on. A redirect status here
 * means the page moved and the new address is the one that failed. */
static void web_describe_http_error(esp_err_t err, int status_code, char *out, size_t out_len)
{
    const char *reason;
    switch (err) {
    case ESP_ERR_HTTP_CONNECT:
        reason = "could not connect";
        break;
    case ESP_ERR_TIMEOUT:
        reason = "server did not answer in time";
        break;
    case ESP_ERR_HTTP_MAX_REDIRECT:
        reason = "too many redirects";
        break;
    case ESP_ERR_INVALID_RESPONSE:
        reason = "redirect address not allowed";
        break;
    case ESP_ERR_INVALID_SIZE:
        reason = "redirect address too long";
        break;
    case ESP_ERR_NO_MEM:
        reason = "not enough memory";
        break;
    case ESP_FAIL:
        reason = status_code >= 200 && status_code < 300 ?
            "connection lost while loading" : "server closed connection";
        break;
    default:
        reason = esp_err_to_name(err);
        break;
    }
    const bool redirected = status_code >= 300 && status_code < 400 &&
        err != ESP_ERR_HTTP_MAX_REDIRECT && err != ESP_ERR_INVALID_RESPONSE &&
        err != ESP_ERR_INVALID_SIZE;
    snprintf(out, out_len, "%s%s", redirected ? "after redirect, " : "", reason);
}

static void web_describe_image_error(esp_err_t err, int status_code, char *out, size_t out_len)
{
    if (status_code >= 400) {
        snprintf(out, out_len, "HTTP %d", status_code);
    } else if (status_code >= 200 && status_code < 300 && err != ESP_ERR_NO_MEM) {
        strlcpy(out, "could not show this image", out_len);
    } else {
        web_describe_http_error(err, status_code, out, out_len);
    }
}

static void web_task(void *arg)
{
    (void)arg;
    web_http_worker_t worker = {0};
    const bool local_file = web_file_url_path(web.url) != NULL;

    web_send_message(WEB_EVENT_STATUS, local_file ? "reading file" : "connecting");
    web.html_len = 0;
    web.html_truncated = false;
    if (web.html != NULL) {
        web.html[0] = '\0';
    }

    if (web_url_looks_like_image(web.url)) {
        web_send_message(WEB_EVENT_STATUS, "image");
        uint32_t bytes_read = 0;
        bool truncated = false;
        int status_code = -1;
        const esp_err_t image_err =
            web_load_direct_image_document(&bytes_read, &truncated, &status_code);
        if (image_err == ESP_OK) {
            web_event_t event = {
                .type = WEB_EVENT_DONE,
                .status_code = status_code,
                .bytes_read = bytes_read,
                .truncated = truncated,
            };
            (void)web_send_event(&event);
        } else {
            web_event_t event = {
                .type = WEB_EVENT_ERROR,
                .status_code = status_code,
                .bytes_read = bytes_read,
                .truncated = truncated,
            };
            web_describe_image_error(image_err, status_code, event.message, sizeof(event.message));
            (void)web_send_event(&event);
        }
        goto done;
    }

    esp_err_t err;
    if (local_file) {
        err = web_fetch_file(web.url, web.html, WEB_HTML_MAX, &web.html_len, &web.html_truncated);
        web.html[web.html_len] = '\0';
        web.bytes_read = (uint32_t)web.html_len;
    } else {
        if (web_url_looks_like_mjpeg(web.url)) {
            const esp_err_t mjpeg_error = web_prepare_mjpeg_worker(&worker);
            if (mjpeg_error != ESP_OK) {
                web_send_message(WEB_EVENT_ERROR, esp_err_to_name(mjpeg_error));
                goto done;
            }
        }

        const solar_os_http_request_options_t options = {
            .url = web.url,
            .method = SOLAR_OS_HTTP_METHOD_GET,
            .timeout_ms = WEB_TIMEOUT_MS,
            .read_poll_ms = 250U,
            .cancel_flag = &web.stop_requested,
            .follow_redirects = true,
            .max_redirects = WEB_REDIRECT_MAX,
            .event_handler = web_http_event,
            .receive_buffer_size = 1024,
            .transmit_buffer_size = 512,
            .user_agent = "SolarOS-web/0.1",
            .user_data = &worker,
        };

        SOLAR_OS_LOGI(TAG, "GET %s", web.url);
        solar_os_http_request_t *request = NULL;
        err = solar_os_http_request_create(&options, &request);
        if (err != ESP_OK) {
            web_send_message(WEB_EVENT_ERROR, "HTTP client init failed");
            goto done;
        }
        web_publish_request(request);

        solar_os_http_response_t response = {
            .status_code = -1,
        };
        err = solar_os_http_request_perform(request, &response);
        web.status_code = response.status_code;
        if (err == ESP_OK) {
            web_set_effective_url(solar_os_http_request_effective_url(request));
        }
        web_release_request(request);
    }

    if (web.stop_requested) {
        web_send_message(WEB_EVENT_ERROR, "cancelled");
    } else if (worker.mjpeg) {
        web_event_t event = {
            .type = WEB_EVENT_ERROR,
            .status_code = web.status_code,
            .bytes_read = worker.bytes_read,
        };
        if (web.status_code < 200 || web.status_code >= 300) {
            snprintf(event.message,
                     sizeof(event.message),
                     "HTTP %d",
                     web.status_code);
        } else {
            snprintf(event.message,
                     sizeof(event.message),
                     "%s",
                     err == ESP_OK ? "stream ended" : esp_err_to_name(err));
        }
        (void)web_send_event(&event);
    } else if (err != ESP_OK) {
        web_event_t event = {
            .type = WEB_EVENT_ERROR,
            .status_code = web.status_code,
            .bytes_read = web.bytes_read,
            .truncated = web.html_truncated,
        };
        if (local_file) {
            strlcpy(event.message,
                    err == ESP_ERR_NOT_FOUND ? "file not found" : "could not read the file",
                    sizeof(event.message));
        } else {
            web_describe_http_error(err, web.status_code, event.message, sizeof(event.message));
        }
        (void)web_send_event(&event);
    } else {
        web_send_message(WEB_EVENT_STATUS, "rendering");
        web_image_decoder_t decoder = WEB_IMAGE_DECODE_NONE;
        if (web_detect_image_format(web.html, web.html_len, &decoder, NULL)) {
            const esp_err_t image_err = web_build_image_document(web.html, web.html_len, web.url);
            if (image_err != ESP_OK) {
                web_event_t event = {
                    .type = WEB_EVENT_ERROR,
                    .status_code = web.status_code,
                    .bytes_read = web.bytes_read,
                    .truncated = web.html_truncated,
                };
                web_describe_image_error(image_err, web.status_code, event.message, sizeof(event.message));
                (void)web_send_event(&event);
                goto done;
            }
        } else {
            web_parse_html();
            if (web.image_count > 0) {
                web_load_images();
            }
        }
        web_event_t event = {
            .type = WEB_EVENT_DONE,
            .status_code = web.status_code,
            .bytes_read = web.bytes_read,
            .truncated = web.html_truncated,
        };
        (void)web_send_event(&event);
    }

done:
    solar_os_memory_free(worker.frame_buffer);
    SOLAR_OS_LOGD(TAG,
                  "task done stack_high_water=%u",
                  (unsigned)uxTaskGetStackHighWaterMark(NULL));
    web.task_done = true;
    solar_os_task_delete_external(NULL);
}

static int web_header_height(int height)
{
    return height <= 64 ? 9 : WEB_HEADER_HEIGHT;
}

static int web_footer_height(int height)
{
    return height <= 64 ? 8 : WEB_FOOTER_HEIGHT;
}

static int web_body_height(solar_os_gfx_t *gfx)
{
    const int height = (int)solar_os_gfx_height(gfx);
    const int body = height - web_header_height(height) - web_footer_height(height) -
        (height <= 64 ? 0 : 2);
    const int line_height = web_text_metrics().line_height;
    return body > line_height ? body : line_height;
}

static int web_line_height_at(int line_index)
{
    if (line_index < 0 || line_index >= (int)web.line_count || web.lines == NULL) {
        return web_text_metrics().line_height;
    }
    return web.lines[line_index].height > 0 ? web.lines[line_index].height :
                                              web_text_metrics().line_height;
}

static int web_visible_line_height(int line_index, int screen_height)
{
    const int line = web_line_height_at(line_index);
    const int body = screen_height - web_header_height(screen_height) - web_footer_height(screen_height);
    return screen_height <= 64 && body > 0 && line > body ? body : line;
}

static int web_visible_line_count(solar_os_gfx_t *gfx)
{
    const int body = web_body_height(gfx);
    int used = 0;
    int count = 0;
    for (int i = web.scroll; i < (int)web.line_count; i++) {
        const int line_height = web_visible_line_height(i, solar_os_gfx_height(gfx));
        if (count > 0 && used + line_height > body) {
            break;
        }
        used += line_height;
        count++;
        if (used >= body) {
            break;
        }
    }
    if (count > 0) {
        return count;
    }
    const int line_height = web_text_metrics().line_height;
    return body > line_height ? body / line_height : 1;
}

static int web_max_scroll(solar_os_gfx_t *gfx)
{
    if (web.line_count == 0) {
        return 0;
    }

    const int body = web_body_height(gfx);
    int used = 0;
    for (int i = (int)web.line_count - 1; i >= 0; i--) {
        const int line_height = web_line_height_at(i);
        if (used + line_height > body) {
            const int max_scroll = i + 1;
            return max_scroll < (int)web.line_count ? max_scroll : (int)web.line_count - 1;
        }
        used += line_height;
    }
    return 0;
}

static void web_clamp_scroll(solar_os_gfx_t *gfx)
{
    const int max_scroll = web_max_scroll(gfx);
    if (web.scroll < 0) {
        web.scroll = 0;
    }
    if (web.scroll > max_scroll) {
        web.scroll = max_scroll;
    }
}

static int web_first_line_for_item(int item_index)
{
    if (item_index < 0 || item_index >= (int)web.item_count) {
        return -1;
    }
    return web.items[item_index].line_index;
}

static void web_make_item_visible(solar_os_gfx_t *gfx)
{
    const int line = web_first_line_for_item(web.selected_item);
    if (line < 0) {
        return;
    }

    const int visible = web_visible_line_count(gfx);
    if (line < web.scroll) {
        web.scroll = line;
    } else if (line >= web.scroll + visible) {
        web.scroll = line - visible + 1;
    }
    web_clamp_scroll(gfx);
}

static void web_select_next_item(solar_os_gfx_t *gfx, int delta)
{
    if (web.item_count == 0) {
        web.selected_item = -1;
        return;
    }
    if (web.selected_item < 0) {
        if (delta >= 0) {
            web.selected_item = 0;
            for (size_t i = 0U; i < web.item_count; i++) {
                if (web.items[i].line_index >= web.scroll) {
                    web.selected_item = (int)i;
                    break;
                }
            }
        } else {
            web.selected_item = (int)web.item_count - 1;
            const int last_visible = web.scroll + web_visible_line_count(gfx) - 1;
            for (size_t count = web.item_count; count > 0U; count--) {
                const size_t i = count - 1U;
                if (web.items[i].line_index <= last_visible) {
                    web.selected_item = (int)i;
                    break;
                }
            }
        }
    } else if (delta > 0 && web.selected_item + 1 < (int)web.item_count) {
        web.selected_item++;
    } else if (delta < 0 && web.selected_item > 0) {
        web.selected_item--;
    } else {
        web_set_status(delta > 0 ? "last item" : "first item");
    }
    web_make_item_visible(gfx);
}

static int web_item_for_line(int line_index)
{
    if (line_index < 0 || line_index >= (int)web.line_count || web.lines == NULL) {
        return -1;
    }
    const web_line_t *line = &web.lines[line_index];
    for (size_t i = 0U; i < web.item_count; i++) {
        if ((web.items[i].type == WEB_ITEM_LINK &&
             web.items[i].index == line->link_index) ||
            (web.items[i].type == WEB_ITEM_CONTROL &&
             web.items[i].index == line->control_index)) {
            return (int)i;
        }
    }
    return -1;
}

static void web_draw_text_clipped(solar_os_gfx_t *gfx,
                                  int x,
                                  int baseline_y,
                                  const char *text,
                                  size_t max_chars)
{
    char clipped[WEB_URL_MAX];
    if (text == NULL) {
        return;
    }
    size_t length = solar_os_tui_text_offset_at_column(NULL, text, 0, strlen(text), max_chars);
    while (length >= sizeof(clipped)) length = solar_os_utf8_grapheme_previous(text, length);
    memcpy(clipped, text, length);
    clipped[length] = '\0';
    solar_os_gfx_text(gfx, x, baseline_y, clipped);
}

static const char *web_control_label(const web_control_t *control, const char *fallback)
{
    if (control == NULL) {
        return fallback != NULL ? fallback : "";
    }
    if (control->label[0] != '\0') {
        return control->label;
    }
    if (control->name[0] != '\0') {
        return control->name;
    }
    return fallback != NULL ? fallback : "";
}

static bool web_control_is_editing(const web_control_t *control)
{
    return web.editing &&
        web.edit_control >= 0 &&
        web.edit_control < (int)web.control_count &&
        control == &web.controls[web.edit_control];
}

static void web_draw_control_text(solar_os_gfx_t *gfx,
                                  const web_control_t *control,
                                  int row_x,
                                  int row_y,
                                  int row_w)
{
    const web_text_metrics_t metrics = web_text_metrics();
    const int label_w = metrics.char_width * (row_w > 230 ? 16 : 11);
    const int field_x = row_x + label_w + 4;
    const int field_y = row_y + 3;
    const int field_w = row_x + row_w - field_x;
    const int field_h = metrics.line_height + 2;
    if (field_w < 36) {
        return;
    }

    solar_os_gfx_set_font(gfx, metrics.regular_font);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    web_draw_text_clipped(gfx,
                          row_x,
                          row_y + 3 + metrics.baseline,
                          web_control_label(control, "text"),
                          (size_t)(label_w / metrics.char_width));

    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_fill_rect(gfx, field_x, field_y, field_w, field_h);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_rect(gfx, field_x, field_y, field_w, field_h);
    if (web_control_is_editing(control)) {
        solar_os_gfx_rect(gfx, field_x - 1, field_y - 1, field_w + 2, field_h + 2);
    }

    const size_t visible_chars = field_w > 8 ?
        (size_t)((field_w - 8) / metrics.char_width) : 0;
    const size_t cursor = web_control_is_editing(control) ? web.edit_input.cursor : 0;
    const size_t start = web_input_window_start(control->value, cursor, visible_chars);
    const size_t cursor_pos = solar_os_tui_text_columns(NULL, control->value, start, cursor);
    web_draw_text_clipped(gfx, field_x + 3, field_y + metrics.baseline,
                          control->value + start, visible_chars);

    if (web_control_is_editing(control)) {
        const int cursor_x = field_x + 3 + (int)cursor_pos * metrics.char_width;
        if (cursor_x < field_x + field_w - 2) {
            solar_os_gfx_line(gfx,
                              cursor_x,
                              field_y + 3,
                              cursor_x,
                              field_y + field_h - 4);
        }
    }
}

static void web_draw_control_button(solar_os_gfx_t *gfx,
                                    const web_control_t *control,
                                    int row_x,
                                    int row_y,
                                    int row_w,
                                    bool selected)
{
    const web_text_metrics_t metrics = web_text_metrics();
    const char *label = web_control_label(control, "submit");
    const size_t label_len = strlen(label);
    int button_w = (int)label_len * metrics.char_width + 20;
    if (button_w < 54) {
        button_w = 54;
    }
    if (button_w > row_w) {
        button_w = row_w;
    }

    const int button_h = metrics.line_height + 2;
    const int button_x = row_x;
    const int button_y = row_y + 3;
    solar_os_gfx_set_color(gfx, selected ? SOLAR_OS_GFX_COLOR_BLACK : SOLAR_OS_GFX_COLOR_LIGHT);
    solar_os_gfx_fill_rect(gfx, button_x, button_y, button_w, button_h);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_rect(gfx, button_x, button_y, button_w, button_h);

    const size_t max_chars = button_w > 10 ?
        (size_t)((button_w - 10) / metrics.char_width) : 0;
    const int text_w = (int)((label_len < max_chars ? label_len : max_chars) *
                             metrics.char_width);
    const int text_x = button_x + (button_w - text_w) / 2;
    solar_os_gfx_set_font(gfx, metrics.bold_font);
    solar_os_gfx_set_color(gfx, selected ? SOLAR_OS_GFX_COLOR_WHITE : SOLAR_OS_GFX_COLOR_BLACK);
    web_draw_text_clipped(gfx, text_x, button_y + metrics.baseline, label, max_chars);
}

static void web_draw_control_choice(solar_os_gfx_t *gfx,
                                    const web_control_t *control,
                                    int row_x,
                                    int row_y,
                                    int row_w)
{
    const web_text_metrics_t metrics = web_text_metrics();
    const int box_x = row_x + 2;
    const int box_y = row_y + (metrics.line_height + 8 - WEB_CONTROL_BOX_SIZE) / 2;
    const int center_x = box_x + WEB_CONTROL_BOX_SIZE / 2;
    const int center_y = box_y + WEB_CONTROL_BOX_SIZE / 2;
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    if (control->type == WEB_CONTROL_RADIO) {
        solar_os_gfx_fill_circle(gfx, center_x, center_y, WEB_CONTROL_BOX_SIZE / 2);
        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
        solar_os_gfx_circle(gfx, center_x, center_y, WEB_CONTROL_BOX_SIZE / 2);
        if (control->checked) {
            solar_os_gfx_fill_circle(gfx, center_x, center_y, 3);
        }
    } else {
        solar_os_gfx_fill_rect(gfx, box_x, box_y, WEB_CONTROL_BOX_SIZE, WEB_CONTROL_BOX_SIZE);
        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
        solar_os_gfx_rect(gfx, box_x, box_y, WEB_CONTROL_BOX_SIZE, WEB_CONTROL_BOX_SIZE);
        if (control->checked) {
            solar_os_gfx_line(gfx, box_x + 2, box_y + 6, box_x + 5, box_y + 9);
            solar_os_gfx_line(gfx, box_x + 5, box_y + 9, box_x + 10, box_y + 2);
        }
    }

    solar_os_gfx_set_font(gfx, metrics.regular_font);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    web_draw_text_clipped(gfx,
                          box_x + WEB_CONTROL_BOX_SIZE + 7,
                          row_y + 3 + metrics.baseline,
                          web_control_label(control, control->type == WEB_CONTROL_RADIO ? "radio" : "checkbox"),
                          row_w > WEB_CONTROL_BOX_SIZE + 12 ?
                              (size_t)((row_w - WEB_CONTROL_BOX_SIZE - 12) /
                                       metrics.char_width) :
                              0);
}

static void web_draw_control_widget(solar_os_gfx_t *gfx,
                                    const web_control_t *control,
                                    int row_x,
                                    int row_y,
                                    int row_w,
                                    bool selected)
{
    if (gfx == NULL || control == NULL || row_w <= 0) {
        return;
    }

    switch (control->type) {
    case WEB_CONTROL_TEXT:
        web_draw_control_text(gfx, control, row_x, row_y, row_w);
        break;
    case WEB_CONTROL_CHECKBOX:
    case WEB_CONTROL_RADIO:
        web_draw_control_choice(gfx, control, row_x, row_y, row_w);
        break;
    case WEB_CONTROL_SUBMIT:
        web_draw_control_button(gfx, control, row_x, row_y, row_w, selected);
        break;
    case WEB_CONTROL_HIDDEN:
    default:
        break;
    }
}

static void web_selection_status(char *out, size_t out_len)
{
    if (out == NULL || out_len == 0) {
        return;
    }
    out[0] = '\0';

    if (web.selected_item < 0 || web.selected_item >= (int)web.item_count) {
        strlcpy(out, web.status, out_len);
        return;
    }

    const web_item_t *item = &web.items[web.selected_item];
    if (item->type == WEB_ITEM_LINK &&
        item->index >= 0 &&
        item->index < (int)web.link_count) {
        snprintf(out,
                 out_len,
                 "link %d/%u: %s",
                 web.selected_item + 1,
                 (unsigned)web.item_count,
                 web.links[item->index].href);
        return;
    }

    if (item->type == WEB_ITEM_CONTROL &&
        item->index >= 0 &&
        item->index < (int)web.control_count) {
        const web_control_t *control = &web.controls[item->index];
        const char *kind = "field";
        if (control->type == WEB_CONTROL_CHECKBOX) {
            kind = "checkbox";
        } else if (control->type == WEB_CONTROL_RADIO) {
            kind = "radio";
        } else if (control->type == WEB_CONTROL_SUBMIT) {
            kind = "submit";
        }
        snprintf(out,
                 out_len,
                 "%s %d/%u: %s",
                 kind,
                 web.selected_item + 1,
                 (unsigned)web.item_count,
                 control->label[0] != '\0' ? control->label : control->name);
        return;
    }

    strlcpy(out, web.status, out_len);
}

static void web_draw_image(solar_os_gfx_t *gfx,
                           const web_image_t *image,
                           int origin_x,
                           int origin_y,
                           int draw_width,
                           int draw_height)
{
    if (gfx == NULL ||
        image == NULL ||
        image->pixels == NULL ||
        image->width == 0 ||
        image->height == 0 ||
        draw_width <= 0 ||
        draw_height <= 0) {
        return;
    }

    const size_t stride = (size_t)image->width * image->channels;
    const solar_os_gfx_raster_t raster = {
        .pixels = image->pixels,
        .pixels_size = stride * image->height,
        .width = image->width,
        .height = image->height,
        .stride = stride,
        .format = image->channels == 3U ?
            SOLAR_OS_GFX_RASTER_RGB888 : SOLAR_OS_GFX_RASTER_GRAY8,
    };
    (void)solar_os_gfx_blit_raster(gfx,
                                   &raster,
                                   origin_x,
                                   origin_y,
                                   draw_width,
                                   draw_height,
                                   NULL);
}

static void web_draw_nav_button(solar_os_gfx_t *gfx,
                                int x,
                                int width,
                                solar_os_gfx_icon_t icon,
                                bool enabled)
{
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_fill_rect(gfx, x, WEB_NAV_MARGIN, width, WEB_NAV_BUTTON_SIZE);
    solar_os_gfx_set_color(gfx, enabled ? SOLAR_OS_GFX_COLOR_BLACK :
                                          SOLAR_OS_GFX_COLOR_LIGHT);
    solar_os_gfx_rect(gfx, x, WEB_NAV_MARGIN, width, WEB_NAV_BUTTON_SIZE);
    solar_os_gfx_icon(gfx, x + (width - 16) / 2, WEB_NAV_MARGIN + 6,
                      icon, SOLAR_OS_GFX_ICON_SIZE_16);
}

static void web_draw_toolbar(solar_os_gfx_t *gfx, int width)
{
    if (web_header_height(solar_os_gfx_height(gfx)) != WEB_HEADER_HEIGHT) {
        const int address_x = width >= 60 ? 32 : 1;
        const int field_width = width - address_x;
        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
        solar_os_gfx_fill_rect(gfx, 0, 0, width, 9);
        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
        solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_BITMAP_8);
        if (address_x > 1) solar_os_gfx_text(gfx, 1, 7, "< > R");
        const size_t start = web_address_window_start(field_width);
        web_draw_text_clipped(gfx, address_x, 7, web.address + start, (size_t)field_width / 6U);
        if (web.address_editing && !web.address_selected) {
            const int cursor_x = address_x + (int)solar_os_tui_text_columns(NULL, web.address, start, web.address_input.cursor) * 6;
            if (cursor_x < width) {
                const int end = cursor_x + 4 < width ? cursor_x + 4 : width - 1;
                solar_os_gfx_line(gfx, cursor_x, 8, end, 8);
            }
        }
        return;
    }
    const web_toolbar_layout_t layout = web_toolbar_layout(width);
    const bool busy = web_request_active();
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_LIGHT);
    solar_os_gfx_fill_rect(gfx, 0, 0, width, WEB_HEADER_HEIGHT);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_line(gfx, 0, WEB_HEADER_HEIGHT - 1, width - 1, WEB_HEADER_HEIGHT - 1);
    web_draw_nav_button(gfx, WEB_NAV_MARGIN, layout.button_width,
                        SOLAR_OS_GFX_ICON_ARROW_LEFT,
                        web.back_history_count > 0U && !web.stopping);
    web_draw_nav_button(gfx, WEB_NAV_MARGIN * 2 + layout.button_width,
                        layout.button_width, SOLAR_OS_GFX_ICON_ARROW_RIGHT,
                        web.forward_history_count > 0U && !web.stopping);
    web_draw_nav_button(gfx, WEB_NAV_MARGIN * 3 + layout.button_width * 2,
                        layout.button_width,
                        busy ? SOLAR_OS_GFX_ICON_MEDIA_STOP : SOLAR_OS_GFX_ICON_RELOAD,
                        !web.stopping && (busy || web.url[0] != '\0'));

    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_fill_rect(gfx, layout.address_x, WEB_NAV_MARGIN,
                           layout.address_width, WEB_NAV_BUTTON_SIZE);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_rect(gfx, layout.address_x, WEB_NAV_MARGIN,
                      layout.address_width, WEB_NAV_BUTTON_SIZE);
    if (web.address_editing) {
        solar_os_gfx_rect(gfx, layout.address_x + 1, WEB_NAV_MARGIN + 1,
                          layout.address_width - 2, WEB_NAV_BUTTON_SIZE - 2);
    }
    if (web.address_editing && web.address_selected) {
        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_LIGHT);
        solar_os_gfx_fill_rect(gfx, layout.address_x + 3, WEB_NAV_MARGIN + 4,
                               layout.address_width - 6, WEB_NAV_BUTTON_SIZE - 8);
    }
    const size_t start = web_address_window_start(layout.address_width);
    const size_t visible = layout.address_width > 8 ?
        (size_t)((layout.address_width - 8) / WEB_NAV_CHAR_WIDTH) : 0U;
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_MONO_12);
    web_draw_text_clipped(gfx, layout.address_x + 4, WEB_NAV_MARGIN + 18,
                          web.address + start, visible);
    if (web.address_editing && !web.address_selected) {
        const int cursor_x = layout.address_x + 4 +
            (int)solar_os_tui_text_columns(NULL, web.address, start, web.address_input.cursor) * WEB_NAV_CHAR_WIDTH;
        solar_os_gfx_line(gfx, cursor_x, WEB_NAV_MARGIN + 7,
                          cursor_x, WEB_NAV_MARGIN + 21);
    }

    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_fill_rect(gfx, layout.go_x, WEB_NAV_MARGIN,
                           layout.button_width, WEB_NAV_BUTTON_SIZE);
    solar_os_gfx_set_color(gfx, web.stopping ? SOLAR_OS_GFX_COLOR_LIGHT :
                                                            SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_rect(gfx, layout.go_x, WEB_NAV_MARGIN,
                      layout.button_width, WEB_NAV_BUTTON_SIZE);
    solar_os_gfx_text(gfx, layout.go_x + (layout.button_width - 12) / 2,
                      WEB_NAV_MARGIN + 18, "Go");
}

static void web_draw_pointer(solar_os_gfx_t *gfx)
{
    if (!web.pointer_visible) {
        return;
    }
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_WHITE);
    solar_os_gfx_circle(gfx, web.pointer_x, web.pointer_y, 4);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    solar_os_gfx_circle(gfx, web.pointer_x, web.pointer_y, 3);
    solar_os_gfx_line(gfx, web.pointer_x - 4, web.pointer_y,
                      web.pointer_x + 4, web.pointer_y);
    solar_os_gfx_line(gfx, web.pointer_x, web.pointer_y - 4,
                      web.pointer_x, web.pointer_y + 4);
}

static void web_render(solar_os_context_t *ctx)
{
    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    if (gfx == NULL || web.suspended) {
        return;
    }

    const int width = (int)solar_os_gfx_width(gfx);
    const int height = (int)solar_os_gfx_height(gfx);
    const int header_height = web_header_height(height);
    const int footer_height = web_footer_height(height);
    const bool compact = height <= 64;
    const web_text_metrics_t metrics = web_text_metrics();
    const size_t footer_max_chars = width > 12 ?
        (size_t)((width - 2 * WEB_MARGIN_X) / 6) : 20U;
    const size_t body_max_chars = width > 2 * WEB_MARGIN_X ?
        (size_t)((width - 2 * WEB_MARGIN_X) / metrics.char_width) : 1U;

    web_clamp_scroll(gfx);
    solar_os_gfx_clear(gfx, SOLAR_OS_GFX_COLOR_WHITE);

    web_draw_toolbar(gfx, width);

    solar_os_gfx_set_font(gfx, compact ? SOLAR_OS_GFX_FONT_BITMAP_8 : SOLAR_OS_GFX_FONT_SMALL);
    solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
    const int url_y = height - (compact ? 1 : 3);
    char footer[WEB_STATUS_MAX];
    if (web.search.input_active) {
        snprintf(footer, sizeof(footer), "Find: %s_", web.search.input);
    } else if (web.address_editing) {
        strlcpy(footer, web.status, sizeof(footer));
    } else {
        web_selection_status(footer, sizeof(footer));
    }
    web_draw_text_clipped(gfx, WEB_MARGIN_X, url_y, footer, footer_max_chars);

    if (web.loading) {
        solar_os_gfx_set_font(gfx, compact ? SOLAR_OS_GFX_FONT_BITMAP_8 : SOLAR_OS_GFX_FONT_BOLD);
        solar_os_gfx_text(gfx, WEB_MARGIN_X, header_height + (compact ? 9 : 24), "Loading...");
        if (!compact) {
            solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_SMALL);
            solar_os_gfx_text(gfx, WEB_MARGIN_X, header_height + 40, web.url);
        }
        web_draw_pointer(gfx);
        solar_os_gfx_present(gfx);
        web.redraw = false;
        return;
    }

    if (!web.loaded) {
        solar_os_gfx_set_font(gfx, compact ? SOLAR_OS_GFX_FONT_BITMAP_8 : SOLAR_OS_GFX_FONT_BOLD);
        solar_os_gfx_text(gfx, WEB_MARGIN_X, header_height + (compact ? 9 : 24),
                          compact ? "Ctrl+L URL" : "Open a web page");
        if (!compact) {
            solar_os_gfx_set_font(gfx, SOLAR_OS_GFX_FONT_SMALL);
            solar_os_gfx_text(gfx, WEB_MARGIN_X, header_height + 40, "Ctrl+L: address  Ctrl +/-: zoom");
        }
        web_draw_pointer(gfx);
        solar_os_gfx_present(gfx);
        web.redraw = false;
        return;
    }

    int y = header_height;
    for (int row = 0; row < (int)web.line_count; row++) {
        const int line_index = web.scroll + row;
        if (line_index < 0 || line_index >= (int)web.line_count) {
            break;
        }

        const web_line_t *line = &web.lines[line_index];
        const int line_height = web_visible_line_height(line_index, height);
        if (y + line_height > height - footer_height) {
            break;
        }

        const bool selected = web_line_selected(line);
        const bool search_match = web.search.match_valid &&
            web.search.match.segment_index == (size_t)line_index;
        if (selected || search_match) {
            solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_LIGHT);
            solar_os_gfx_fill_rect(gfx,
                                   0,
                                   y,
                                   width,
                                   line_height);
        }

        solar_os_gfx_set_color(gfx, SOLAR_OS_GFX_COLOR_BLACK);
        if (line->style == WEB_LINE_IMAGE &&
            line->image_index >= 0 &&
            line->image_index < (int)web.image_count) {
            const web_image_t *image = &web.images[line->image_index];
            if (image->loaded && image->draw_width > 0 && image->draw_height > 0) {
                int draw_width = image->draw_width;
                int draw_height = image->draw_height;
                const int max_width = width > 2 * WEB_MARGIN_X ? width - 2 * WEB_MARGIN_X : width;
                if (draw_width > max_width && draw_width > 0) {
                    draw_height = (draw_height * max_width) / draw_width;
                    draw_width = max_width;
                    if (draw_height < 1) {
                        draw_height = 1;
                    }
                }
                const int image_x = (width - draw_width) / 2;
                web_draw_image(gfx,
                               image,
                               image_x,
                               y + 2,
                               draw_width,
                               draw_height);
            } else {
                solar_os_gfx_set_font(gfx, metrics.regular_font);
                web_draw_text_clipped(gfx,
                                      WEB_MARGIN_X,
                                      y + metrics.baseline,
                                      line->text,
                                      body_max_chars);
            }
        } else if (!compact && line->control_index >= 0 && line->control_index < (int)web.control_count) {
            web_draw_control_widget(gfx,
                                    &web.controls[line->control_index],
                                    WEB_MARGIN_X,
                                    y,
                                    width > 2 * WEB_MARGIN_X ? width - 2 * WEB_MARGIN_X : width,
                                    selected);
        } else {
            solar_os_gfx_set_font(gfx, compact ? SOLAR_OS_GFX_FONT_BITMAP_8 :
                                  line->style == WEB_LINE_HEADING ?
                                      metrics.bold_font : metrics.regular_font);
            web_draw_text_clipped(gfx,
                                  WEB_MARGIN_X,
                                  y + (compact ? 7 : metrics.baseline),
                                  line->text,
                                  body_max_chars);
            if (line->link_index >= 0 && line->text[0] != '\0') {
                const size_t len = strlen(line->text);
                const size_t chars = len < body_max_chars ? len : body_max_chars;
                solar_os_gfx_line(gfx,
                                  WEB_MARGIN_X,
                                  y + (compact ? 9 : metrics.baseline + 2),
                                  WEB_MARGIN_X + (int)chars * metrics.char_width,
                                  y + (compact ? 9 : metrics.baseline + 2));
            }
        }
        y += line_height;
    }

    web_draw_pointer(gfx);
    solar_os_gfx_present(gfx);
    web.redraw = false;
}

static bool web_zoom_page(solar_os_context_t *ctx, int delta)
{
    if (!web.loaded || web.loading) {
        return true;
    }
    if (web.direct_image_document) {
        web_set_status("no page text to zoom");
        return true;
    }

    int next_zoom = web.zoom + delta;
    if (next_zoom < 0) {
        next_zoom = 0;
    } else if (next_zoom > WEB_MAX_ZOOM) {
        next_zoom = WEB_MAX_ZOOM;
    }
    if (next_zoom == web.zoom) {
        web_set_status(delta > 0 ? "maximum zoom" : "minimum zoom");
        return true;
    }

    const size_t old_line_count = web.line_count;
    const int old_scroll = web.scroll;
    const int old_selected_item = web.selected_item;
    web.zoom = next_zoom;
    web.wrap_cols = web_wrap_cols_for_gfx(solar_os_context_gfx(ctx));
    web.preserved_control_count = web.control_count;
    web.preserved_image_count = web.image_count;
    web.reflowing = true;
    strlcpy(web.base_url, web.url, sizeof(web.base_url));
    web_parse_html();
    web.reflowing = false;
    web.preserved_control_count = 0U;
    web.preserved_image_count = 0U;
    web_update_image_line_heights();

    web.selected_item = old_selected_item >= 0 &&
        old_selected_item < (int)web.item_count ? old_selected_item : -1;
    if (old_line_count > 0U && web.line_count > 0U) {
        web.scroll = (int)(((uint64_t)(old_scroll > 0 ? old_scroll : 0) *
                            web.line_count) /
                           old_line_count);
    } else {
        web.scroll = 0;
    }
    web.search.match_valid = false;
    web_clamp_scroll(solar_os_context_gfx(ctx));
    snprintf(web.status, sizeof(web.status), "zoom %d", web.zoom);
    web.redraw = true;
    return true;
}

static void web_history_push(web_history_entry_t *history,
                             size_t *history_count,
                             const web_history_entry_t *entry)
{
    if (history == NULL || history_count == NULL || entry == NULL ||
        entry->url[0] == '\0') {
        return;
    }
    if (*history_count > 0U &&
        strcmp(history[*history_count - 1U].url, entry->url) == 0) {
        history[*history_count - 1U] = *entry;
        return;
    }
    if (*history_count >= WEB_HISTORY_COUNT) {
        memmove(history,
                history + 1,
                sizeof(history[0]) * (WEB_HISTORY_COUNT - 1U));
        *history_count = WEB_HISTORY_COUNT - 1U;
    }
    history[(*history_count)++] = *entry;
}

static web_history_entry_t web_current_history_entry(void)
{
    web_history_entry_t entry = {
        .scroll = web.scroll,
        .selected_item = web.selected_item,
    };
    strlcpy(entry.url, web.url, sizeof(entry.url));
    return entry;
}

static void web_apply_mjpeg_layout(web_image_t *image, solar_os_gfx_t *gfx)
{
    if (image == NULL || gfx == NULL || image->width == 0U || image->height == 0U) {
        return;
    }

    const int screen_width = (int)solar_os_gfx_width(gfx);
    const int screen_height = (int)solar_os_gfx_height(gfx);
    const uint32_t max_width = screen_width > 2 * WEB_MARGIN_X ?
        (uint32_t)(screen_width - 2 * WEB_MARGIN_X) : 1U;
    const int available_height = screen_height - web_header_height(screen_height) -
        web_footer_height(screen_height) - 4;
    const uint32_t max_height = available_height > 0 ? (uint32_t)available_height : 1U;
    uint32_t draw_width = image->width;
    uint32_t draw_height = image->height;
    if (draw_width > max_width) {
        draw_height = (uint32_t)(((uint64_t)draw_height * max_width) / draw_width);
        draw_width = max_width;
    }
    if (draw_height > max_height) {
        draw_width = (uint32_t)(((uint64_t)draw_width * max_height) / draw_height);
        draw_height = max_height;
    }
    image->draw_width = (uint16_t)(draw_width > 0U ? draw_width : 1U);
    image->draw_height = (uint16_t)(draw_height > 0U ? draw_height : 1U);
}

static void web_adopt_mjpeg_frame(solar_os_context_t *ctx,
                                  web_mjpeg_frame_t *frame)
{
    if (frame == NULL || frame->pixels == NULL || web.images == NULL) {
        return;
    }

    if (!web.mjpeg_stream) {
        web.line_count = 0U;
        web.link_count = 0U;
        web.control_count = 0U;
        web.form_count = 0U;
        web.image_count = 0U;
        web.item_count = 0U;
        web.direct_image_document = true;
        const int image_index = web_add_image(web.url, "MJPEG stream");
        if (image_index < 0) {
            web_free_mjpeg_frame(frame);
            return;
        }
        web_add_image_line(image_index, -1);
        web_rebuild_items();
        web.mjpeg_stream = true;
    }

    web_image_t *image = &web.images[0];
    web_free_image_data(image);
    image->pixels = frame->pixels;
    image->width = frame->width;
    image->height = frame->height;
    image->channels = frame->channels;
    image->decoder = frame->decoder;
    image->attempted = true;
    image->loaded = true;
    image->status_code = 200;
    frame->pixels = NULL;
    web_apply_mjpeg_layout(image, solar_os_context_gfx(ctx));
    web_update_image_line_heights();

    web.loading = false;
    web.loaded = true;
    web.status_code = 200;
    web.bytes_read = frame->bytes_read;
    snprintf(web.status,
             sizeof(web.status),
             "MJPEG %lux%lu frame=%lu drop=%lu err=%lu",
             (unsigned long)frame->width,
             (unsigned long)frame->height,
             (unsigned long)frame->sequence,
             (unsigned long)frame->dropped_frames,
             (unsigned long)frame->decode_errors);
    web.redraw = true;
}

static void web_drain_mjpeg_frames(solar_os_context_t *ctx)
{
    if (web.mjpeg_frames == NULL) {
        return;
    }

    web_mjpeg_frame_t frame;
    while (xQueueReceive(web.mjpeg_frames, &frame, 0) == pdPASS) {
        web_adopt_mjpeg_frame(ctx, &frame);
        web_free_mjpeg_frame(&frame);
    }
}

static void web_history_push_current(void)
{
    if (!web.loaded || web.url[0] == '\0') {
        return;
    }
    const web_history_entry_t entry = web_current_history_entry();
    web_history_push(web.back_history, &web.back_history_count, &entry);
    web.forward_history_count = 0U;
}

static bool web_history_back(solar_os_context_t *ctx);
static bool web_history_forward(solar_os_context_t *ctx);

static bool web_stop_worker_for_navigation(void)
{
    if (web.task == NULL || web.task_done) {
        return true;
    }
    web.stopping = true;
    web.stop_requested = true;
    web_cancel_request();
    if (!solar_os_task_wait_done(web.task,
                                 &web.task_done,
                                 SOLAR_OS_TASK_STOP_WAIT_MS)) {
        web_set_status("request cancel timeout");
        return false;
    }
    web.task = NULL;
    return true;
}

static void web_stop_loading(void)
{
    if (!web_request_active() || web.stopping) {
        return;
    }
    web.stopping = true;
    web.stop_requested = true;
    web_cancel_request();
    web_set_status("stopping...");
}

static esp_err_t web_start_load(solar_os_context_t *ctx, const char *url, bool push_history)
{
    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    if (url == NULL || !web_url_supported(url)) {
        web_set_status("unsupported URL");
        return ESP_ERR_INVALID_ARG;
    }

    if (strlen(url) >= sizeof(web.url)) {
        web_set_status("address too long");
        web_render(ctx);
        return ESP_ERR_INVALID_SIZE;
    }

    const bool local_file = web_file_url_path(url) != NULL;
    if (!local_file && !solar_os_network_path_get_preferred(NULL)) {
        web_set_status("network not connected");
        web_render(ctx);
        return ESP_ERR_INVALID_STATE;
    }

    if (!web_stop_worker_for_navigation()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (push_history) {
        web_history_push_current();
    }
    web.restore_pending = false;
    web_reset_document();
    web.wrap_cols = web_wrap_cols_for_gfx(gfx);
    xQueueReset(web.events);

    strlcpy(web.url, url, sizeof(web.url));
    strlcpy(web.base_url, web.url, sizeof(web.base_url));
    if (local_file) {
        web_set_status("opening local file");
    } else {
        snprintf(web.status, sizeof(web.status), "GET %.*s",
                 (int)sizeof(web.status) - 5, web.url);
    }
    web.loading = true;
    web.stopping = false;
    web.loaded = false;
    web.stop_requested = false;
    strlcpy(web.address, web.url, sizeof(web.address));
    web.address_input.cursor = strlen(web.address);
    web.address_editing = false;
    web.address_selected = false;
    web.task_done = false;
    web.redraw = true;
    web_render(ctx);

    const BaseType_t created = solar_os_task_create_pinned_external(
        web_task,
        "solar_os_web",
        WEB_TASK_STACK,
        NULL,
        WEB_TASK_PRIORITY,
        &web.task,
        tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND);
    if (created != pdPASS) {
        web.task = NULL;
        web.task_done = true;
        web.loading = false;
        web_set_status("task create failed");
        web_render(ctx);
        return ESP_ERR_NO_MEM;
    }

    if (gfx != NULL) {
        web_clamp_scroll(gfx);
    }
    return ESP_OK;
}

static void web_drain_events(solar_os_context_t *ctx)
{
    if (web.stopping) {
        // The worker owns the document until it acknowledges cancellation.
        web_discard_pending_mjpeg_frame();
        if (web.task_done) {
            web.task = NULL;
            xQueueReset(web.events);
            if (!web.mjpeg_stream) {
                web_reset_document();
                web.loaded = false;
            }
            web.loading = false;
            web.stopping = false;
            web.restore_pending = false;
            web_set_status("stopped");
        }
        return;
    }
    web_drain_mjpeg_frames(ctx);
    if (web.events == NULL) {
        return;
    }

    web_event_t event;
    while (xQueueReceive(web.events, &event, 0) == pdPASS) {
        switch (event.type) {
        case WEB_EVENT_STATUS:
            web_set_status(event.message);
            break;
        case WEB_EVENT_ERROR:
            web.loading = false;
            if (!web.mjpeg_stream) {
                web.loaded = false;
            }
            snprintf(web.status,
                     sizeof(web.status),
                     "error: %.*s",
                     (int)sizeof(web.status) - 8,
                     event.message[0] != '\0' ? event.message : "request failed");
            web.redraw = true;
            break;
        case WEB_EVENT_DONE: {
            web.loading = false;
            web.loaded = true;
            web.status_code = event.status_code;
            web.bytes_read = event.bytes_read;
            if (web.final_url[0] != '\0' && strcmp(web.url, web.final_url) != 0) {
                strlcpy(web.url, web.final_url, sizeof(web.url));
                if (!web.address_editing) {
                    strlcpy(web.address, web.url, sizeof(web.address));
                    web.address_input.cursor = strlen(web.address);
                }
            }
            if (web.restore_pending) {
                web.scroll = web.restore_scroll;
                web.selected_item = web.restore_selected_item >= 0 &&
                    web.restore_selected_item < (int)web.item_count ?
                        web.restore_selected_item : -1;
                web_clamp_scroll(solar_os_context_gfx(ctx));
                web.restore_pending = false;
            }
            char source[20] = "File";
            if (web_file_url_path(web.url) == NULL) {
                snprintf(source, sizeof(source), "HTTP %d", event.status_code);
            }
            snprintf(web.status,
                     sizeof(web.status),
                     "%s, %lu bytes, %u links, %u fields%s",
                     source,
                     (unsigned long)event.bytes_read,
                     (unsigned)web.link_count,
                     (unsigned)web.control_count,
                     event.truncated ? ", truncated" : "");
            web.redraw = true;
            break;
        }
        default:
            break;
        }
    }
}

static bool web_url_append_char(char *out, size_t out_len, char ch)
{
    const size_t len = strlen(out);
    if (len + 1U >= out_len) {
        return false;
    }
    out[len] = ch;
    out[len + 1U] = '\0';
    return true;
}

static bool web_url_append_encoded(char *out, size_t out_len, const char *text, bool is_path)
{
    static const char hex[] = "0123456789ABCDEF";
    if (text == NULL) {
        return true;
    }

    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; p++) {
        const unsigned char ch = *p;
        if (isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~' ||
            (is_path && ch == '/')) {
            if (!web_url_append_char(out, out_len, (char)ch)) {
                return false;
            }
        } else if (ch == ' ' && !is_path) {
            if (!web_url_append_char(out, out_len, '+')) {
                return false;
            }
        } else {
            if (strlen(out) + 3U >= out_len) {
                return false;
            }
            if (!web_url_append_char(out, out_len, '%') ||
                !web_url_append_char(out, out_len, hex[(ch >> 4) & 0x0f]) ||
                !web_url_append_char(out, out_len, hex[ch & 0x0f])) {
                return false;
            }
        }
    }
    return true;
}

static bool web_control_submits_value(const web_control_t *control, int submit_control)
{
    if (control == NULL || control->name[0] == '\0') {
        return false;
    }
    switch (control->type) {
    case WEB_CONTROL_TEXT:
    case WEB_CONTROL_HIDDEN:
        return true;
    case WEB_CONTROL_CHECKBOX:
    case WEB_CONTROL_RADIO:
        return control->checked;
    case WEB_CONTROL_SUBMIT:
        return submit_control >= 0 && control == &web.controls[submit_control];
    default:
        return false;
    }
}

static bool web_submit_form(solar_os_context_t *ctx, int submit_control)
{
    if (submit_control < 0 || submit_control >= (int)web.control_count) {
        return false;
    }

    const web_control_t *submit = &web.controls[submit_control];
    const int form_index = submit->form_index;
    const web_form_t *form = form_index >= 0 && form_index < (int)web.form_count ?
        &web.forms[form_index] : NULL;
    if (form != NULL && strcmp(form->method, "post") == 0) {
        web_set_status("POST forms not supported");
        return true;
    }

    char action[WEB_URL_MAX];
    if (form != NULL && form->action[0] != '\0' && strcmp(form->action, "#") != 0) {
        if (!web_resolve_url(web_current_base_url(), form->action, action, sizeof(action))) {
            web_set_status("bad form action");
            return true;
        }
    } else {
        strlcpy(action, web.url, sizeof(action));
    }

    char next_url[WEB_URL_MAX];
    strlcpy(next_url, action, sizeof(next_url));
    bool first = strchr(next_url, '?') == NULL;
    for (size_t i = 0; i < web.control_count; i++) {
        const web_control_t *control = &web.controls[i];
        if (control->form_index != form_index ||
            !web_control_submits_value(control, submit_control)) {
            continue;
        }

        if (!web_url_append_char(next_url, sizeof(next_url), first ? '?' : '&') ||
            !web_url_append_encoded(next_url, sizeof(next_url), control->name, false) ||
            !web_url_append_char(next_url, sizeof(next_url), '=') ||
            !web_url_append_encoded(next_url, sizeof(next_url), control->value, false)) {
            web_set_status("form URL too long");
            return true;
        }
        first = false;
    }

    (void)web_start_load(ctx, next_url, true);
    return true;
}

static void web_begin_edit(int control_index)
{
    if (control_index < 0 || control_index >= (int)web.control_count) {
        return;
    }
    web_control_t *control = &web.controls[control_index];
    if (control->type != WEB_CONTROL_TEXT) {
        return;
    }
    web.editing = true;
    web.edit_control = control_index;
    web.edit_input.cursor = strlen(control->value);
    strlcpy(web.edit_original, control->value, sizeof(web.edit_original));
    web.redraw = true;
}

static void web_finish_edit(bool cancel)
{
    if (web.edit_control >= 0 && web.edit_control < (int)web.control_count && cancel) {
        strlcpy(web.controls[web.edit_control].value,
                web.edit_original,
                sizeof(web.controls[web.edit_control].value));
    }
    web.editing = false;
    web.edit_control = -1;
    web.edit_input.cursor = 0;
    web.edit_original[0] = '\0';
    web.redraw = true;
}

static bool web_handle_edit_key(uint8_t ch, const solar_os_event_t *event)
{
    if (!web.editing) return false;
    if (ch == SOLAR_OS_KEY_ESCAPE || ch == '\r' || ch == '\n') {
        web_finish_edit(ch == SOLAR_OS_KEY_ESCAPE);
    } else if (web.edit_control >= 0 && web.edit_control < (int)web.control_count) {
        web_control_t *control = &web.controls[web.edit_control];
        (void)solar_os_tui_input_event(control->value, sizeof(control->value), &web.edit_input, event);
        web.redraw = true;
    }
    return true;
}

static void web_focus_address(void)
{
    if (web.editing) {
        web_finish_edit(false);
    }
    web.search.input_active = false;
    web.address_editing = true;
    web.address_selected = true;
    web.address_input.cursor = strlen(web.address);
    web_set_status("Enter/Go: open  Esc: cancel");
}

static void web_open_address(solar_os_context_t *ctx)
{
    const char *address = web.address;
    while (isspace((unsigned char)*address)) {
        address++;
    }
    size_t len = strlen(address);
    while (len > 0U && isspace((unsigned char)address[len - 1U])) {
        len--;
    }
    if (len == 0U) {
        web_set_status("enter an address");
        return;
    }

    char url[WEB_URL_MAX];
    const bool has_scheme = strstr(address, "://") != NULL;
    const char *prefix = has_scheme ? "" : "http://";
    if (strlen(prefix) + len >= sizeof(url)) {
        web_set_status("address too long");
        return;
    }
    snprintf(url, sizeof(url), "%s%.*s", prefix, (int)len, address);
    if (!web_url_supported(url)) {
        web_set_status("use http://, https://, or file:///");
        return;
    }
    (void)web_start_load(ctx, url, true);
}

static bool web_handle_address_key(solar_os_context_t *ctx, uint8_t ch,
                                   const solar_os_event_t *event)
{
    if (!web.address_editing) {
        return false;
    }
    const size_t len = strlen(web.address);
    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
        strlcpy(web.address, web.url, sizeof(web.address));
        web.address_input.cursor = strlen(web.address);
        web.address_editing = false;
        web.address_selected = false;
        break;
    case '\r':
    case '\n':
        web_open_address(ctx);
        break;
    case 0x01U: // Ctrl+A
        web.address_selected = true;
        web.address_input.cursor = len;
        break;
    case 0x15U: // Ctrl+U
        web.address[0] = '\0';
        web.address_input.cursor = 0U;
        web.address_selected = false;
        break;
    case SOLAR_OS_KEY_LEFT:
    case SOLAR_OS_KEY_RIGHT:
    case SOLAR_OS_KEY_HOME:
    case SOLAR_OS_KEY_END:
        if (web.address_selected) {
            web.address_input.cursor = (ch == SOLAR_OS_KEY_LEFT || ch == SOLAR_OS_KEY_HOME) ? 0U : len;
            web.address_selected = false;
        } else {
            (void)solar_os_tui_input_event(web.address, sizeof(web.address), &web.address_input, event);
        }
        break;
    case '\b':
    case 0x7fU:
    case SOLAR_OS_KEY_DELETE:
        if (web.address_selected) {
            web.address[0] = '\0';
            web.address_input = (solar_os_tui_input_state_t){0};
            web.address_selected = false;
        } else {
            (void)solar_os_tui_input_event(web.address, sizeof(web.address), &web.address_input, event);
        }
        break;
    case '\t':
        web.address_editing = false;
        web.address_selected = false;
        break;
    default:
        if (web.address_selected) {
            char replacement[sizeof(web.address)] = "";
            solar_os_tui_input_state_t input = {0};
            if (solar_os_tui_input_event(replacement, sizeof(replacement), &input, event) ==
                    SOLAR_OS_TUI_INPUT_CHANGED) {
                memcpy(web.address, replacement, input.cursor + 1U);
                web.address_input = input;
                web.address_selected = false;
            }
        } else {
            (void)solar_os_tui_input_event(web.address, sizeof(web.address), &web.address_input, event);
        }
        break;
    }
    web.redraw = true;
    return true;
}

static bool web_parse_args(solar_os_context_t *ctx, const char **url)
{
    const int argc = solar_os_context_argc(ctx);
    *url = NULL;
    if (argc == 1) {
        return true;
    }
    if (argc != 2) {
        return false;
    }
    *url = solar_os_context_argv(ctx, 1);
    return *url != NULL && ((*url)[0] == '/' || web_url_supported(*url));
}

static esp_err_t web_start(solar_os_context_t *ctx)
{
    web_state = web_alloc_state();
    if (web_state == NULL) {
        return ESP_ERR_NO_MEM;
    }

    web.selected_item = -1;
    web.edit_control = -1;
    web.zoom = 1;

    const char *url = NULL;
    if (!web_parse_args(ctx, &url)) {
        solar_os_context_finish(ctx, 2, "usage: web [URL|/path]");
        return ESP_OK;
    }
    char file_url[WEB_URL_MAX] = "file://";
    if (url != NULL && url[0] == '/') {
        if (!web_url_append_encoded(file_url, sizeof(file_url), url, true)) {
            solar_os_context_finish(ctx, 2, "file URL too long");
            return ESP_OK;
        }
        url = file_url;
    }

    if (!web_allocate_buffers()) {
        web_free_buffers();
        web_free_state();
        return ESP_ERR_NO_MEM;
    }

    web.active = true;
    web.suspended = false;
    solar_os_context_set_graphics_active(ctx, true);
    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    web.color_images = solar_os_gfx_format(gfx) == SOLAR_OS_DISPLAY_FORMAT_INDEX8;
    if (gfx != NULL) {
        web.pointer_x = (int)solar_os_gfx_width(gfx) / 2;
        web.pointer_y = (int)solar_os_gfx_height(gfx) / 2;
    }
    if (url != NULL) {
        (void)web_start_load(ctx, url, false);
    } else {
        web_focus_address();
        web_render(ctx);
    }
    return ESP_OK;
}

static void web_stop(solar_os_context_t *ctx)
{
    web.stop_requested = true;
    web_cancel_request();
    if (!solar_os_task_wait_done(web.task, &web.task_done, SOLAR_OS_TASK_STOP_WAIT_MS)) {
        SOLAR_OS_LOGW(TAG, "web task did not stop within %u ms",
                      (unsigned)SOLAR_OS_TASK_STOP_WAIT_MS);
        while (!web.task_done) {
            vTaskDelay(pdMS_TO_TICKS(25));
        }
    }
    web_free_buffers();
    web_free_state();
    solar_os_context_set_graphics_active(ctx, false);
}

static void web_suspend(solar_os_context_t *ctx)
{
    web.suspended = true;
    solar_os_context_set_graphics_active(ctx, false);
}

static void web_resume(solar_os_context_t *ctx)
{
    web.suspended = false;
    solar_os_context_set_graphics_active(ctx, true);
    web_render(ctx);
}

static void web_title(solar_os_context_t *ctx, char *buffer, size_t buffer_len)
{
    (void)ctx;
    if (buffer == NULL || buffer_len == 0) {
        return;
    }
    if (web_state != NULL && web.url[0] != '\0') {
        snprintf(buffer, buffer_len, "web %s", web.url);
        return;
    }
    strlcpy(buffer, "web", buffer_len);
}

static bool web_history_back(solar_os_context_t *ctx)
{
    if (web.back_history_count == 0U) {
        web_set_status("no back history");
        return true;
    }

    const web_history_entry_t target = web.back_history[web.back_history_count - 1U];
    const web_history_entry_t current = web_current_history_entry();
    if (web_start_load(ctx, target.url, false) == ESP_OK) {
        web.back_history_count--;
        web_history_push(web.forward_history, &web.forward_history_count, &current);
        web.restore_pending = true;
        web.restore_scroll = target.scroll;
        web.restore_selected_item = target.selected_item;
    }
    return true;
}

static bool web_history_forward(solar_os_context_t *ctx)
{
    if (web.forward_history_count == 0U) {
        web_set_status("no forward history");
        return true;
    }

    const web_history_entry_t target =
        web.forward_history[web.forward_history_count - 1U];
    const web_history_entry_t current = web_current_history_entry();
    if (web_start_load(ctx, target.url, false) == ESP_OK) {
        web.forward_history_count--;
        web_history_push(web.back_history, &web.back_history_count, &current);
        web.restore_pending = true;
        web.restore_scroll = target.scroll;
        web.restore_selected_item = target.selected_item;
    }
    return true;
}

static bool web_reload(solar_os_context_t *ctx)
{
    if (web_request_active()) {
        web_stop_loading();
        return true;
    }
    if (web.url[0] == '\0') {
        web_set_status("nothing to reload");
        return true;
    }
    const web_history_entry_t current = web_current_history_entry();
    if (web_start_load(ctx, current.url, false) == ESP_OK) {
        web.restore_pending = true;
        web.restore_scroll = current.scroll;
        web.restore_selected_item = current.selected_item;
    }
    return true;
}

static void web_select_radio(int control_index)
{
    if (control_index < 0 || control_index >= (int)web.control_count) {
        return;
    }

    web_control_t *selected = &web.controls[control_index];
    for (size_t i = 0; i < web.control_count; i++) {
        web_control_t *control = &web.controls[i];
        if (control->type == WEB_CONTROL_RADIO &&
            control->form_index == selected->form_index &&
            strcmp(control->name, selected->name) == 0) {
            control->checked = control == selected;
        }
    }
}

static bool web_activate_control(solar_os_context_t *ctx, int control_index)
{
    if (control_index < 0 || control_index >= (int)web.control_count) {
        return false;
    }

    web_control_t *control = &web.controls[control_index];
    switch (control->type) {
    case WEB_CONTROL_TEXT:
        web_begin_edit(control_index);
        return true;
    case WEB_CONTROL_CHECKBOX:
        control->checked = !control->checked;
        web.redraw = true;
        return true;
    case WEB_CONTROL_RADIO:
        web_select_radio(control_index);
        web.redraw = true;
        return true;
    case WEB_CONTROL_SUBMIT:
        return web_submit_form(ctx, control_index);
    case WEB_CONTROL_HIDDEN:
    default:
        return false;
    }
}

static bool web_open_selected(solar_os_context_t *ctx)
{
    if (web.selected_item < 0 || web.selected_item >= (int)web.item_count) {
        return false;
    }

    const web_item_t *item = &web.items[web.selected_item];
    if (item->type == WEB_ITEM_CONTROL) {
        return web_activate_control(ctx, item->index);
    }
    if (item->type != WEB_ITEM_LINK ||
        item->index < 0 ||
        item->index >= (int)web.link_count) {
        return false;
    }

    char next_url[WEB_URL_MAX];
    if (!web_resolve_url(web_current_base_url(), web.links[item->index].href, next_url, sizeof(next_url))) {
        web_set_status("cannot resolve link");
        return true;
    }

    (void)web_start_load(ctx, next_url, true);
    return true;
}

#if SOLAR_OS_PACKAGE_JOB_PLUMB
static void web_plumb_current(solar_os_context_t *ctx)
{
    char url[WEB_URL_MAX];
    const web_item_t *item = web.selected_item >= 0 && web.selected_item < (int)web.item_count
        ? &web.items[web.selected_item] : NULL;
    const bool link = item && item->type == WEB_ITEM_LINK && item->index >= 0 && item->index < (int)web.link_count;
    if (link) {
        if (!web_resolve_url(web_current_base_url(), web.links[item->index].href, url, sizeof(url))) {
            web_set_status("plumb: cannot resolve link");
            return;
        }
    } else {
        strlcpy(url, web.url, sizeof(url));
    }
    if (!url[0]) { web_set_status("plumb: no URL"); return; }
    const solar_os_plumb_request_v1_t request = {.url = url, .focus = true};
    solar_os_plumb_result_v1_t result;
    const int status = solar_os_plumb_service_dispatch(&request, &result);
    if (result.verdict == SOLAR_OS_PLUMB_DROPPED_BUSY && strcmp(result.target, "web") == 0 && link) {
        (void)web_start_load(ctx, url, true);
        return;
    }
    web_set_status(solar_os_plumb_service_message(status, &result));
}
#endif

static int web_line_at_pointer_y(int pointer_y, int screen_height)
{
    const int header_height = web_header_height(screen_height);
    const int body_end = screen_height - web_footer_height(screen_height);
    if (pointer_y < header_height) {
        return -1;
    }
    int y = header_height;
    for (int line_index = web.scroll; line_index < (int)web.line_count; line_index++) {
        const int line_height = web_visible_line_height(line_index, screen_height);
        if (y + line_height > body_end) {
            break;
        }
        if (pointer_y >= y && pointer_y < y + line_height) {
            return line_index;
        }
        y += line_height;
        if (y >= body_end) {
            break;
        }
    }
    return -1;
}

static bool web_pointer_event(solar_os_context_t *ctx,
                              const solar_os_input_pointer_event_t *pointer)
{
    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    if (gfx == NULL || pointer == NULL) {
        return true;
    }
    const int width = (int)solar_os_gfx_width(gfx);
    const int height = (int)solar_os_gfx_height(gfx);
    if (pointer->mode == SOLAR_OS_INPUT_POINTER_ABSOLUTE) {
        web.pointer_x = pointer->x;
        web.pointer_y = pointer->y;
        web.pointer_visible = false;
    } else {
        web.pointer_x += pointer->delta_x;
        web.pointer_y += pointer->delta_y;
        web.pointer_visible = true;
    }
    if (web.pointer_x < 0) web.pointer_x = 0;
    if (web.pointer_y < 0) web.pointer_y = 0;
    if (web.pointer_x >= width) web.pointer_x = width - 1;
    if (web.pointer_y >= height) web.pointer_y = height - 1;

    int pointed_item = -1;
    if (web.loaded && !web.loading && !web.stopping &&
        web.pointer_y >= web_header_height(height) &&
        web.pointer_y < height - web_footer_height(height)) {
        const int line_index = web_line_at_pointer_y(web.pointer_y, height);
        pointed_item = web_item_for_line(line_index);
        if (pointed_item >= 0) {
            const web_line_t *line = &web.lines[line_index];
            int hit_x = WEB_MARGIN_X;
            int hit_width = width - 2 * WEB_MARGIN_X;
            if (line->image_index >= 0 && line->image_index < (int)web.image_count &&
                web.images[line->image_index].loaded) {
                hit_width = web.images[line->image_index].draw_width;
                if (hit_width > width - 2 * WEB_MARGIN_X) {
                    hit_width = width - 2 * WEB_MARGIN_X;
                }
                hit_x = (width - hit_width) / 2;
            } else if (line->link_index >= 0) {
                hit_width = (int)strlen(line->text) * web_text_metrics().char_width;
            }
            if (web.pointer_x < hit_x || web.pointer_x >= hit_x + hit_width) {
                pointed_item = -1;
            }
        }
        if (!web.editing && !web.address_editing) {
            web.selected_item = pointed_item;
        }
    }

    const bool primary_press = pointer->action == SOLAR_OS_INPUT_POINTER_PRESS &&
        (pointer->buttons == 0U ||
         (pointer->buttons & SOLAR_OS_INPUT_POINTER_BUTTON_PRIMARY) != 0U);
    if (primary_press && !web.stopping) {
        if (web.pointer_y < web_header_height(height)) {
            if (height <= 64) {
                if (width < 60 || web.pointer_x >= 32) web_focus_address();
                else if (web.pointer_x < 12) (void)web_history_back(ctx);
                else if (web.pointer_x < 24) (void)web_history_forward(ctx);
                else (void)web_reload(ctx);
                web.redraw = true;
                return true;
            }
            const web_toolbar_layout_t layout = web_toolbar_layout(width);
            const int x = web.pointer_x;
            if (web.pointer_y < WEB_NAV_MARGIN ||
                web.pointer_y >= WEB_NAV_MARGIN + WEB_NAV_BUTTON_SIZE) {
                return true;
            }
            if (x >= layout.address_x && x < layout.address_x + layout.address_width) {
                if (!web.address_editing) {
                    web_focus_address();
                } else {
                    const size_t start = web_address_window_start(layout.address_width);
                    const int offset = x - layout.address_x - 4;
                    const size_t col = offset > 0 ?
                        (size_t)((offset + WEB_NAV_CHAR_WIDTH / 2) / WEB_NAV_CHAR_WIDTH) : 0;
                    web.address_input.cursor = solar_os_tui_text_offset_at_column(
                        NULL, web.address, start, strlen(web.address), col);
                    web.address_selected = false;
                }
            } else if (x >= layout.go_x && x < layout.go_x + layout.button_width) {
                web_open_address(ctx);
            } else {
                for (int button = 0; button < 3; button++) {
                    const int button_x = WEB_NAV_MARGIN +
                        button * (layout.button_width + WEB_NAV_MARGIN);
                    if (x < button_x || x >= button_x + layout.button_width) {
                        continue;
                    }
                    if (button == 0 && web.back_history_count > 0U) {
                        (void)web_history_back(ctx);
                    } else if (button == 1 && web.forward_history_count > 0U) {
                        (void)web_history_forward(ctx);
                    } else if (button == 2) {
                        (void)web_reload(ctx);
                    }
                    break;
                }
            }
        } else {
            web.address_editing = false;
            web.address_selected = false;
            web.search.input_active = false;
            if (web.editing) {
                web_finish_edit(false);
            }
            if (pointed_item >= 0) {
                web.selected_item = pointed_item;
                (void)web_open_selected(ctx);
            }
        }
    }
    web.redraw = true;
    web_render(ctx);
    return true;
}

static bool web_search_segment(void *user,
                               size_t segment_index,
                               const char **text,
                               size_t *text_len)
{
    (void)user;
    if (web.lines == NULL || segment_index >= web.line_count ||
        text == NULL || text_len == NULL) {
        return false;
    }
    *text = web.lines[segment_index].text;
    *text_len = strlen(*text);
    return true;
}

static bool web_find_next(void)
{
    if (web.search.query_len == 0U || web.line_count == 0U) {
        web_set_status("no search");
        return false;
    }
    const bool continuing = web.search.match_valid;
    solar_os_text_search_match_t match;
    if (!solar_os_text_search_find_segments(web.line_count,
                                            web_search_segment,
                                            NULL,
                                            web.search.query,
                                            continuing ? web.search.match.segment_index :
                                                         (size_t)(web.scroll >= 0 ? web.scroll : 0),
                                            continuing ? web.search.match.offset : 0U,
                                            continuing,
                                            SOLAR_OS_TEXT_SEARCH_FORWARD,
                                            &match)) {
        web.search.match_valid = false;
        web_set_status("not found");
        return false;
    }
    web.search.match = match;
    web.search.match_valid = true;
    web.scroll = (int)match.segment_index;
    web_set_status(match.wrapped ? "found (wrapped)" : "found");
    return true;
}

static bool web_handle_search_input(uint8_t ch, const solar_os_event_t *event)
{
    switch (ch) {
    case SOLAR_OS_KEY_ESCAPE:
        solar_os_text_search_cancel_input(&web.search);
        break;
    case '\r':
    case '\n':
        if (solar_os_text_search_submit_input(&web.search)) {
            (void)web_find_next();
        } else {
            web_set_status("empty search");
        }
        break;
    default:
        if (solar_os_tui_input_tail_event(web.search.input, sizeof(web.search.input), event)) {
            web.search.input_len = strlen(web.search.input);
        }
        break;
    }
    web.redraw = true;
    return true;
}

static bool web_event(solar_os_context_t *ctx, const solar_os_event_t *event)
{
    if (event == NULL) {
        return false;
    }

    if (event->type == SOLAR_OS_EVENT_TICK) {
        web_drain_events(ctx);
        if (!web.suspended && web.redraw) {
            web_render(ctx);
        }
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_RESUME) {
        web_resume(ctx);
        return true;
    }
    if (event->type == SOLAR_OS_EVENT_POINTER) {
        return web_pointer_event(ctx, &event->data.pointer);
    }
    uint8_t ch;
    const bool key = solar_os_tui_event_key(event, &ch);
    if (!key && (event->type != SOLAR_OS_EVENT_TEXT ||
        (!web.address_editing && !web.editing && !web.search.input_active))) return false;
    if (ch == SOLAR_OS_KEY_APP_EXIT) {
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    }
    if (ch == 0x0cU) { // Ctrl+L
        web_focus_address();
        web_render(ctx);
        return true;
    }
    if (ch == SOLAR_OS_KEY_CTRL_PLUS || ch == SOLAR_OS_KEY_CTRL_MINUS) {
        (void)web_zoom_page(ctx, ch == SOLAR_OS_KEY_CTRL_PLUS ? 1 : -1);
        web_render(ctx);
        return true;
    }
#if SOLAR_OS_PACKAGE_JOB_PLUMB
    if (key && !web.address_editing && !web.editing && !web.search.input_active && solar_os_plumb_service_key(ch)) {
        web_plumb_current(ctx);
        web_render(ctx);
        return true;
    }
#endif
    if (web_handle_address_key(ctx, ch, event)) {
        web_render(ctx);
        return true;
    }
    if ((web.loading || web.stopping) && (ch == 0x06U || ch == SOLAR_OS_KEY_F3)) {
        return true;
    }
    if (web.search.input_active) {
        (void)web_handle_search_input(ch, event);
        web_render(ctx);
        return true;
    }
    if (ch == 0x06U) {
        if (web.editing) {
            web_finish_edit(false);
        }
        solar_os_text_search_begin_input(&web.search);
        web.redraw = true;
        web_render(ctx);
        return true;
    }
    if (ch == SOLAR_OS_KEY_F3) {
        (void)web_find_next();
        web_render(ctx);
        return true;
    }
    if (web_handle_edit_key(ch, event)) {
        if (web.redraw) {
            web_render(ctx);
        }
        return true;
    }

    if (ch == SOLAR_OS_KEY_ESCAPE) {
        solar_os_context_finish(ctx, 0, NULL);
        return true;
    }
    if (web.stopping) {
        return true;
    }
    if (web.loading && ch != SOLAR_OS_KEY_LEFT && ch != SOLAR_OS_KEY_RIGHT &&
        ch != 'b' && ch != 'B' && ch != 'f' && ch != 'F' && ch != 'r' && ch != 'R') {
        return true;
    }

    solar_os_gfx_t *gfx = solar_os_context_gfx(ctx);
    bool redraw = false;
    switch (ch) {
    case SOLAR_OS_KEY_LEFT:
    case 'b':
    case 'B':
        redraw = web_history_back(ctx);
        break;
    case SOLAR_OS_KEY_RIGHT:
    case 'f':
    case 'F':
        redraw = web_history_forward(ctx);
        break;
    case SOLAR_OS_KEY_UP:
    case 'k':
        web.scroll--;
        redraw = true;
        break;
    case SOLAR_OS_KEY_DOWN:
    case 'j':
        web.scroll++;
        redraw = true;
        break;
    case SOLAR_OS_KEY_PAGE_UP:
        web.scroll -= web_visible_line_count(gfx);
        redraw = true;
        break;
    case SOLAR_OS_KEY_PAGE_DOWN:
    case ' ':
        web.scroll += web_visible_line_count(gfx);
        redraw = true;
        break;
    case SOLAR_OS_KEY_HOME:
        web.scroll = 0;
        redraw = true;
        break;
    case SOLAR_OS_KEY_END:
        web.scroll = (int)web.line_count;
        redraw = true;
        break;
    case '\t':
    case 'n':
        web_select_next_item(gfx, 1);
        redraw = true;
        break;
    case 'p':
        web_select_next_item(gfx, -1);
        redraw = true;
        break;
    case '\r':
    case '\n':
        redraw = web_open_selected(ctx);
        break;
    case SOLAR_OS_KEY_CTRL_PLUS:
    case '+':
    case '=':
        redraw = web_zoom_page(ctx, 1);
        break;
    case SOLAR_OS_KEY_CTRL_MINUS:
    case '-':
        redraw = web_zoom_page(ctx, -1);
        break;
    case 'r':
    case 'R':
        redraw = web_reload(ctx);
        break;
    default:
        break;
    }

    if (redraw) {
        web_render(ctx);
    }
    return true;
}

const solar_os_app_t solar_os_web_app = {
    .name = "web",
    .summary = "simple web browser",
    .app_class = SOLAR_OS_APP_CLASS_GUI,
    .flags = SOLAR_OS_APP_FLAG_RESUMABLE | SOLAR_OS_APP_FLAG_POINTER_EVENTS | SOLAR_OS_APP_FLAG_TEXT_EVENTS,
    .start = web_start,
    .suspend = web_suspend,
    .resume = web_resume,
    .stop = web_stop,
    .event = web_event,
    .title = web_title,
    .worker_stack_bytes = WEB_TASK_STACK,
    .worker_stack_external = true,
};
