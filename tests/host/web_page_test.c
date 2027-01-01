#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "solar_os_gfx.h"
#include "solar_os_http_client.h"
#include "solar_os_memory.h"
#include "solar_os_mjpeg.h"
#include "solar_os_text_search.h"
#include "solar_os_tui_widgets.h"

typedef void *TaskHandle_t;
typedef void *QueueHandle_t;
#define tskIDLE_PRIORITY 0
#define ESP_ERR_HTTP_CONNECT 0x7002
#define ESP_ERR_HTTP_MAX_REDIRECT 0x7001
#define SOLAR_OS_LOGD(...) ((void)0)

#include "web_types.inc"

static web_state_t state;
#define web state

/* Host C libraries differ in whether they have this one. */
#define strlcpy test_strlcpy
static size_t test_strlcpy(char *out, const char *in, size_t capacity)
{
    const size_t len = strlen(in);
    if (capacity > 0) {
        const size_t copied = len < capacity - 1 ? len : capacity - 1;
        memcpy(out, in, copied);
        out[copied] = '\0';
    }
    return len;
}

const char *esp_err_to_name(esp_err_t err) { (void)err; return "ESP_OTHER"; }

typedef struct { int line_height; } web_text_metrics_t;
static web_text_metrics_t web_text_metrics(void) { return (web_text_metrics_t){14}; }
static void web_free_image_data(web_image_t *image) { (void)image; }
static const char *web_current_base_url(void) { return web.base_url; }
static bool web_resolve_url(const char *base, const char *href, char *out, size_t out_len)
{ (void)base; return strlcpy(out, href, out_len) < out_len; }

static unsigned fetched_blocks, decoded_images;
static size_t fetched_len;
void solar_os_memory_free(void *data) { fetched_blocks -= data != NULL; free(data); }
static const char *web_file_url_path(const char *url) { (void)url; return NULL; }
static bool test_network(const void *unused) { (void)unused; return true; }
#define solar_os_network_path_get_preferred test_network
static bool web_url_is_unsupported_image(const char *url) { (void)url; return false; }
static void web_send_message(web_event_type_t type, const char *message) { (void)type; (void)message; }
static void web_update_image_line_heights(void) {}
static esp_err_t web_fetch_bytes(const char *url, size_t max_len, uint8_t **data, size_t *len,
                                 bool *truncated, int *status)
{
    (void)url; (void)max_len;
    *data = malloc(64); *len = fetched_len; *truncated = false; *status = 200;
    fetched_blocks++;
    return ESP_OK;
}
static esp_err_t web_decode_image_bytes(web_image_t *image, const uint8_t *data, size_t len,
                                        const char *src)
{ (void)image; (void)data; (void)len; (void)src; decoded_images++; return ESP_OK; }
#define SOLAR_OS_LOGW(...) ((void)0)

#include "web_page.inc"

static void parse(const char *page)
{
    free(web.html);
    free(web.lines);
    free(web.links);
    free(web.controls);
    free(web.forms);
    free(web.images);
    free(web.items);
    memset(&web, 0, sizeof(web));
    web.html = malloc(WEB_HTML_MAX + 1U);
    web.html_len = strlen(page);
    assert(web.html_len <= WEB_HTML_MAX);
    memcpy(web.html, page, web.html_len + 1U);
    web.lines = calloc(WEB_LINE_COUNT, sizeof(*web.lines));
    web.links = calloc(WEB_LINK_COUNT, sizeof(*web.links));
    web.controls = calloc(WEB_CONTROL_COUNT, sizeof(*web.controls));
    web.forms = calloc(WEB_FORM_COUNT, sizeof(*web.forms));
    web.images = calloc(WEB_IMAGE_COUNT, sizeof(*web.images));
    web.items = calloc(WEB_ITEM_COUNT, sizeof(*web.items));
    web.wrap_cols = 50;
    web_parse_html();
}

/* An answer without a body must give its download buffer back. */
static void test_empty_image(void)
{
    for (fetched_len = 0; fetched_len <= 8; fetched_len += 8) {
        parse("<img src=/a.gif><img src=/b.gif>");
        decoded_images = 0;
        web_load_images();
        assert(fetched_blocks == 0 && decoded_images == (fetched_len ? 2U : 0U));
    }
}

static void test_addresses(void)
{
    parse("<a href='/x?a=1&amp;b=2&#38;c=3&copy=4&x;'>go</a><img src='/p?w=1&amp;h=2' alt='A &amp; B'>");
    assert(!strcmp(web.links[0].href, "/x?a=1&b=2&c=3&copy=4&x;"));
    assert(!strcmp(web.images[0].src, "/p?w=1&h=2") && !strcmp(web.images[0].alt, "A & B"));

    /* An address that fits is kept even in a long tag; one that does not leaves its text. */
    char page[2000], address[1000];
    memset(address, 'x', sizeof(address) - 1U);
    address[sizeof(address) - 1U] = '\0';
    snprintf(page, sizeof(page), "<a class=\"%.300s\" href=\"/%.254s\">fits</a>", address, address);
    parse(page);
    assert(web.link_count == 1 && strlen(web.links[0].href) == 255);
    snprintf(page, sizeof(page), "<a href=\"/%.255s\">long</a><a href=/b>b</a>", address);
    parse(page);
    assert(web.link_count == 1 && !strcmp(web.links[0].href, "/b"));
    assert(!strcmp(web.lines[0].text, "long[1] b"));
    snprintf(page, sizeof(page), "<a class=\"%.700s\" href=\"/%.200s\">cut tag</a>", address, address);
    parse(page);
    assert(web.link_count == 0 && !strcmp(web.lines[0].text, "cut tag"));
}

static void test_input_without_type(void)
{
    parse("<form action=/s><input name=q><input type=hidden name=h value=1></form>");
    assert(web.form_count == 1 && web.control_count == 2);
    assert(web.controls[0].type == WEB_CONTROL_TEXT && web.controls[0].visible);
    assert(!web.controls[1].visible && web.item_count == 1);
}

static void test_comments(void)
{
    parse("a<!-- <link href='x'> it's \"hidden\" --->b<!-->c<!---->d<!DOCTYPE html>e");
    assert(web.line_count == 1 && !strcmp(web.lines[0].text, "abcde"));
    parse("a<!-- never closed <b>x</b>");
    assert(web.line_count == 1 && !strcmp(web.lines[0].text, "a"));
}

static void expect_lines(const char *page, const char *const *lines)
{
    parse(page);
    for (size_t i = 0; i < web.line_count; i++) {
        if (lines[i] == NULL || strcmp(web.lines[i].text, lines[i]) != 0) {
            fprintf(stderr, "line %zu is '%s'\n", i, web.lines[i].text);
            abort();
        }
    }
    assert(lines[web.line_count] == NULL);
}

/* A link's number always stands next to a label. */
static void test_link_labels(void)
{
    expect_lines("<a href=/><div><img src=/l.png alt=Logo></div> Home page </a>",
                 (const char *const[]){"[image: Logo]", "[1] Home page ", NULL});
    expect_lines("<a href=/><div><p>Home</div></a><a href=/b>&lt;b</a>",
                 (const char *const[]){"[1] Home", "[2] <b", NULL});
    expect_lines("<a href=/><img src=/l.png alt=Logo></a> after",
                 (const char *const[]){"[image: Logo]", "[1] Logo after", NULL});
    expect_lines("<a href=/><img src=/l.png alt=Logo>",
                 (const char *const[]){"[image: Logo]", "[1] Logo", NULL});
    expect_lines("<a href=/><img alt=Logo></a>",
                 (const char *const[]){"[1] [image: Logo]", NULL});
    /* Without any label the link can still be selected. */
    expect_lines("<a href=/a></a><a href=/b>b</a>",
                 (const char *const[]){"[1] [2] b", NULL});
    assert(web.link_count == 2);
}

static void expect_error(esp_err_t err, int status, const char *expected)
{
    char message[WEB_STATUS_MAX];
    web_describe_http_error(err, status, message, sizeof(message));
    assert(!strcmp(message, expected));
}

static void test_error_messages(void)
{
    expect_error(ESP_FAIL, -1, "server closed connection");
    expect_error(ESP_FAIL, 200, "connection lost while loading");
    expect_error(ESP_FAIL, 301, "after redirect, server closed connection");
    expect_error(ESP_ERR_HTTP_CONNECT, 302, "after redirect, could not connect");
    expect_error(ESP_ERR_HTTP_MAX_REDIRECT, 302, "too many redirects");
    expect_error(ESP_ERR_TIMEOUT, -1, "server did not answer in time");
    expect_error(12345, -1, "ESP_OTHER");
}

int main(void)
{
    test_empty_image();
    test_addresses();
    test_input_without_type();
    test_comments();
    test_link_labels();
    test_error_messages();
    parse("");
    return 0;
}
