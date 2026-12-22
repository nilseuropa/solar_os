/* Exercise the real browser, Messaging archive, and widgets with fake transport
 * and terminal endpoints. */
#define main messaging_existing_tests_main
#include "messaging_service_test.c"
#undef main
#include "../../src/apps/solar_os_messages.c"

#define TEST_ROWS 32U
#define TEST_COLS 100U
static char screen[TEST_ROWS][TEST_COLS + 1U];
static size_t rows = 10, cols = 32;
static bool cursor_visible;
static size_t cursor_row, cursor_col;
static messages_app_state_t app_state;
static solar_os_context_t context;
const solar_os_app_t solar_os_chat_app = {.name = "chat"};
static unsigned launches;
static char launch_selector[48];
static solar_os_launch_policy_t launch_policy;
static solar_os_job_state_t worker_state = SOLAR_OS_JOB_STOPPED;
static bool worker_available = true, resource_worker, popup_pending, popup_flushed;
static unsigned worker_starts;
static esp_err_t worker_start_error;
static bool reticulum_installed;
static solar_os_job_state_t reticulum_state = SOLAR_OS_JOB_STOPPED;
static bool screen_has(const char *text);
void solar_os_context_finish(solar_os_context_t *ctx, int code, const char *message)
{ (void)message; assert(!code); ctx->exit_requested = true; }
esp_err_t solar_os_context_request_launch_ex(solar_os_context_t *ctx, const solar_os_app_t *app,
    int argc, char **argv, solar_os_launch_policy_t policy)
{
    (void)ctx; assert(app == &solar_os_chat_app && argc >= 1 && !strcmp(argv[0], "chat"));
    launches++; launch_policy = policy;
    strlcpy(launch_selector, argc == 2 ? argv[1] : "", sizeof(launch_selector)); return ESP_OK;
}
bool solar_os_jobs_get_by_name(const char *name, solar_os_job_status_t *status)
{
    if (!strcmp(name, "reticulum")) {
        *status = (solar_os_job_status_t){.name = "reticulum", .state = reticulum_state};
        return true;
    }
    assert(!strcmp(name, "test-worker"));
    if (!worker_available) return false;
    *status = (solar_os_job_status_t){.name = "test-worker", .state = worker_state};
    return true;
}
esp_err_t solar_os_jobs_start(solar_os_context_t *ctx, const char *name, int argc, char **argv)
{
    if (!strcmp(name, "reticulum")) {
        assert(ctx == &context && reticulum_state == SOLAR_OS_JOB_STOPPED);
        assert(argc == 6 && !strcmp(argv[0], "reticulum") && !strcmp(argv[1], "node.local") &&
            !strcmp(argv[2], "4242") && !strcmp(argv[3], "lora") &&
            !strcmp(argv[4], "radio0") && !strcmp(argv[5], "test-profile"));
        reticulum_state = SOLAR_OS_JOB_RUNNING;
        return ESP_OK;
    }
    assert(ctx == &context && !strcmp(name, "test-worker") && argc >= 1 && !strcmp(argv[0], name));
    if (resource_worker) assert(argc == 2 && !strcmp(argv[1], "test-link"));
    else assert(argc == 1);
    worker_starts++;
    if (worker_start_error == ESP_OK) worker_state = SOLAR_OS_JOB_RUNNING;
    return worker_start_error;
}
size_t solar_os_jobs_count(void) { return resource_worker && worker_available ? 1 : 0; }
bool solar_os_jobs_get(size_t index, solar_os_job_status_t *status)
{
    assert(index == 0);
    if (!solar_os_jobs_get_by_name("test-worker", status)) return false;
    status->resource_count = 1;
    strlcpy(status->resources[0].name, "test-link", sizeof(status->resources[0].name));
    return true;
}
const char *solar_os_job_state_name(solar_os_job_state_t state)
{ return state == SOLAR_OS_JOB_RUNNING ? "running" : "stopped"; }

typedef struct { bool enabled; char endpoint[48], secret[48]; } form_config_t;
static form_config_t configs[256];
static const solar_os_messaging_setting_t fields[] = {
    {"Endpoint", "Server hostname", 48, false, true},
    {"Secret", "Empty clears", 48, true, false},
};
static esp_err_t fake_read(void *ctx, unsigned form, solar_os_messaging_settings_t *out)
{
    if (form) return ESP_ERR_NOT_FOUND;
    solar_os_messaging_settings_form(out, "Test provider", fields, 2);
    strlcpy(out->worker, resource_worker ? "test-link" : "test-worker", sizeof(out->worker));
    out->worker_is_resource = resource_worker;
    if (ctx) {
        form_config_t *config = ctx; out->enabled = config->enabled;
        solar_os_messaging_settings_value(out, 0, config->endpoint);
        solar_os_messaging_settings_value(out, 1, config->secret);
    }
    return ESP_OK;
}
static esp_err_t fake_create(const char *name, int argc, const char *const *argv,
    solar_os_messaging_provider_id_t *id)
{
    assert(argc == 1);
    form_config_t config = {0}; strlcpy(config.endpoint, argv[0], sizeof(config.endpoint));
    esp_err_t error = solar_os_messaging_instance_create("test", name, &config, sizeof(config), id);
    if (error != ESP_OK) return error;
    configs[*id] = config;
    return solar_os_messaging_instance_register(*id, "test", name, &configs[*id]);
}
static esp_err_t fake_write(void *ctx, unsigned form, const char *name,
    const solar_os_message_setting_values_v1_t *in, solar_os_messaging_provider_id_t *id)
{
    (void)form;
    if (!ctx) { const char *args[] = {in->values[0]}; return fake_create(name, 1, args, id); }
    form_config_t *config = ctx;
    *id = (solar_os_messaging_provider_id_t)(config - configs);
    if (in->changed[0]) strlcpy(config->endpoint, in->values[0], sizeof(config->endpoint));
    if (in->changed[1]) strlcpy(config->secret, in->values[1], sizeof(config->secret));
    return ESP_OK;
}
static esp_err_t fake_connect(void *ctx, bool enabled)
{ ((form_config_t *)ctx)->enabled = enabled; return ESP_OK; }
static esp_err_t fake_remove(void *ctx)
{ (void)ctx; assert(popup_flushed); popup_flushed = false; return ESP_OK; }
static void fake_removed(void *ctx, bool removed) { (void)ctx; (void)removed; }
static const solar_os_messaging_provider_class_t fake_class = {
    .name = "test", .create = fake_create, .settings_read = fake_read, .settings_write = fake_write,
    .connect = fake_connect, .remove_prepare = fake_remove, .remove_finish = fake_removed,
};

static esp_err_t lxmf_create(const char *name, int argc, const char *const *argv,
    solar_os_messaging_provider_id_t *id)
{
    (void)argc; (void)argv;
    form_config_t config = {0};
    esp_err_t error = solar_os_messaging_instance_create("lxmf", name, &config, sizeof(config), id);
    if (error == ESP_OK) error = solar_os_messaging_instance_register(*id, "lxmf", name, &configs[*id]);
    return error;
}

static esp_err_t lxmf_read(void *ctx, unsigned form, solar_os_messaging_settings_t *out)
{
    static const solar_os_messaging_setting_t display_name = {"Display name", "Empty uses the hostname", 48, false, false};
    static const solar_os_messaging_setting_t transport[] = {
        {"TCP host", "", 64, false, false}, {"TCP port", "", 6, false, false},
        {"LoRa radio", "", 32, false, false}, {"LoRa profile", "", 32, false, false},
    };
    if (ctx && form == SOLAR_OS_MESSAGING_WORKER_FORM) {
        solar_os_messaging_settings_form(out, "Test shared transport", transport, 4);
        solar_os_messaging_settings_value(out, 1, "4242");
    } else {
        if (form) return ESP_ERR_NOT_FOUND;
        solar_os_messaging_settings_form(out, "LXMF (Reticulum)", &display_name, 1);
        if (ctx) solar_os_messaging_settings_value(out, 0, "My LXMF identity");
    }
    strlcpy(out->worker, "reticulum", sizeof(out->worker));
    out->enabled = true;
    return ESP_OK;
}

static esp_err_t lxmf_write(void *ctx, unsigned form, const char *name,
    const solar_os_message_setting_values_v1_t *in, solar_os_messaging_provider_id_t *id)
{
    if (ctx && form == SOLAR_OS_MESSAGING_WORKER_FORM) {
        if (!in->values[0][0] || !in->values[2][0] || !in->values[3][0]) return ESP_ERR_INVALID_ARG;
        assert(*id == solar_os_messaging_provider_find("lxmf-test"));
        char *args[] = {"reticulum", (char *)in->values[0], (char *)in->values[1],
            "lora", (char *)in->values[2], (char *)in->values[3]};
        return solar_os_jobs_start(&context, args[0], 6, args);
    }
    assert(!ctx && form == 0 && in->changed[0] && !strcmp(in->values[0], "Łódź Київ"));
    return lxmf_create(name, 0, NULL, id);
}

esp_err_t solar_os_messaging_discover(void)
{
    static const solar_os_messaging_provider_class_t lxmf_class = {
        .name = "lxmf", .create = lxmf_create, .settings_read = lxmf_read, .settings_write = lxmf_write,
    };
    return reticulum_installed ? solar_os_messaging_class_register(&lxmf_class) : ESP_ERR_NOT_FOUND;
}

size_t solar_os_tui_rows(const solar_os_tui_t *tui) { (void)tui; return rows; }
size_t solar_os_tui_cols(const solar_os_tui_t *tui) { (void)tui; return cols; }
bool solar_os_tui_has_viewport(const solar_os_tui_t *tui) { (void)tui; return false; }
void solar_os_tui_pan(solar_os_tui_t *tui, int rows, int cols)
{ (void)tui; (void)rows; (void)cols; assert(false); }
esp_err_t solar_os_tui_begin(solar_os_tui_t *tui, solar_os_context_t *ctx)
{ (void)tui; (void)ctx; return ESP_OK; }
void solar_os_tui_end(solar_os_tui_t *tui) { (void)tui; }
void solar_os_tui_attach_session(solar_os_tui_t *tui) { (void)tui; }
esp_err_t solar_os_tui_enable_diff(solar_os_tui_t *tui, bool enabled)
{ tui->diff_enabled = enabled; return ESP_OK; }
bool solar_os_terminal_status_bar_visible(const solar_os_terminal_t *terminal)
{ (void)terminal; return true; }
esp_err_t solar_os_terminal_set_status_bar_visible_transient(solar_os_terminal_t *terminal, bool visible)
{ (void)terminal; (void)visible; return ESP_OK; }
void solar_os_tui_clear(solar_os_tui_t *tui)
{
    (void)tui;
    cursor_row = cursor_col = 0U;
    for (size_t row = 0; row < TEST_ROWS; row++) {
        memset(screen[row], ' ', cols); screen[row][cols] = '\0';
    }
}
void solar_os_tui_refresh(solar_os_tui_t *tui)
{ (void)tui; if (popup_pending) { popup_flushed = true; popup_pending = false; } }
esp_err_t solar_os_tui_text_popup(solar_os_tui_t *tui, const solar_os_tui_rect_t *bounds,
    const char *title, const char *text, solar_os_tui_rect_t *popup)
{
    (void)tui; (void)bounds; (void)text; (void)popup;
    assert(!strcmp(title, "Deleting...") || !strcmp(title, "Saving..."));
    if (!strcmp(title, "Deleting...")) popup_pending = true;
    return ESP_OK;
}
esp_err_t solar_os_tui_set_cursor_visible(solar_os_tui_t *tui, bool visible)
{ (void)tui; cursor_visible = visible; return ESP_OK; }
esp_err_t solar_os_tui_fill(solar_os_tui_t *tui, size_t row, size_t col,
    size_t height, size_t width, uint32_t ch, uint8_t attr)
{
    (void)tui; (void)attr; assert(row + height <= rows && col + width <= cols);
    for (size_t y = row; y < row + height; y++)
        for (size_t x = col; x < col + width; x++)
            solar_os_tui_putch(tui, y, x, ch, attr);
    return ESP_OK;
}
esp_err_t solar_os_tui_putch(solar_os_tui_t *tui, size_t row, size_t col, uint32_t ch, uint8_t attr)
{
    (void)tui; (void)attr; assert(row < rows && col < cols);
    screen[row][col] = ch < 128 ? (char)ch : '?';
    cursor_row = row;
    cursor_col = col + 1U;
    if (cursor_col == cols) {
        cursor_col = 0U;
        if (cursor_row + 1U < rows) cursor_row++;
    }
    return ESP_OK;
}
esp_err_t solar_os_tui_move(solar_os_tui_t *tui, size_t row, size_t col)
{ (void)tui; assert(row < rows && col < cols); cursor_row = row; cursor_col = col; return ESP_OK; }


static void key(uint8_t ch)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_CHAR, .data.ch = (char)ch};
    assert(messages_event(&context, &event));
}
static bool text_event(const char *text)
{
    solar_os_event_t event = {.type = SOLAR_OS_EVENT_TEXT};
    assert(strlcpy(event.data.text, text, sizeof(event.data.text)) < sizeof(event.data.text));
    return messages_event(&context, &event);
}
static void text(const char *value) { assert(text_event(value)); }
static void type(const char *text) { while (*text) key((uint8_t)*text++); }
static bool screen_has(const char *text)
{
    for (size_t row = 0; row < rows; row++) if (strstr(screen[row], text)) return true;
    return false;
}

int main(void)
{
    assert(mkdtemp(test_root));
    assert(solar_os_messaging_class_register(&fake_class) == ESP_OK);
    const char *args[] = {"server"};
    solar_os_messaging_provider_id_t first, second;
    assert(fake_create("first", 1, args, &first) == ESP_OK);
    assert(fake_create("second", 1, args, &second) == ESP_OK);
    strlcpy(configs[first].secret, "synthetic-secret", sizeof(configs[first].secret));
    messages_app_state = &app_state;
    assert(solar_os_messages_app.flags & SOLAR_OS_APP_FLAG_TEXT_EVENTS);
    assert(messages_start(&context) == ESP_OK);
    assert(screen_has("a Actions") && screen_has("? Help"));
    app_state.selected = first; messages_refresh(); messages_render();

    /* Form editing keeps secrets out of both readback and terminal output. */
    key('e'); assert(app_state.mode == MESSAGES_FORM);
    assert(app_state.settings.data.present[1] && !app_state.settings.data.values[1][0]);
    assert(!screen_has("synthetic-secret"));
    key('\r'); assert(app_state.mode == MESSAGES_EDIT_FIELD && cursor_visible);
    assert(cursor_row == 3 && cursor_col == strlen("Endpoint: server"));
    assert(strstr(screen[3], "Endpoint: server") && strstr(screen[4], "Secret: [saved]"));
    key(SOLAR_OS_KEY_HOME); assert(cursor_row == 3 && cursor_col == strlen("Endpoint: "));
    key(SOLAR_OS_KEY_END); type("-edited"); key('\r'); key('s');
    assert(!strcmp(configs[first].endpoint, "server-edited"));
    assert(!strcmp(configs[first].secret, "synthetic-secret"));
    text("e"); key(SOLAR_OS_KEY_DOWN); key('\r'); text("q");
    assert(cursor_visible && cursor_row == 4 && cursor_col == strlen("Secret: ") + 1);
    assert(strstr(screen[4], "Secret: *") && !strstr(screen[4], "Secret: q"));
    text("ż"); text("界"); text("😀");
    assert(!strcmp(app_state.edit, "qż界😀") && strstr(screen[4], "Secret: **** "));
    key(SOLAR_OS_KEY_LEFT); key('\b'); key(SOLAR_OS_KEY_DELETE);
    assert(!strcmp(app_state.edit, "qż") && strstr(screen[4], "Secret: ** "));
    key(SOLAR_OS_KEY_ESCAPE);
    assert(!app_state.edit[0] && !app_state.settings.data.changed[1]);
    key(SOLAR_OS_KEY_ESCAPE);
    assert(!context.exit_requested && !strcmp(configs[first].secret, "synthetic-secret"));

    /* Enabled and worker-stopped are separate from transport connection state. */
    key('\t'); key('c'); assert(configs[first].enabled);
    assert(screen_has("worker stopped"));
    key('a'); assert(screen_has("s Start worker"));
    key(SOLAR_OS_KEY_DOWN); key('\r');
    assert(worker_starts == 1 && worker_state == SOLAR_OS_JOB_RUNNING && configs[first].enabled);
    key('s'); assert(worker_starts == 1 && strstr(app_state.feedback, "already running"));
    worker_state = SOLAR_OS_JOB_WAITING;
    key('s'); assert(worker_starts == 1 && strstr(app_state.feedback, "waiting for memory"));
    key('\r'); assert(app_state.mode == MESSAGES_CONNECTION_DETAIL);
    worker_state = SOLAR_OS_JOB_STOPPED;
    key('s'); assert(worker_starts == 2 && app_state.mode == MESSAGES_CONNECTION_DETAIL);
    key(SOLAR_OS_KEY_END); key(SOLAR_OS_KEY_ESCAPE);
    key('x'); assert(!configs[first].enabled);
    worker_state = SOLAR_OS_JOB_FAILED; worker_start_error = ESP_FAIL;
    key('s'); assert(worker_starts == 3 && strstr(app_state.feedback, esp_err_to_name(ESP_FAIL)));
    assert(!configs[first].enabled);
    worker_start_error = ESP_OK; worker_available = false;
    key('s'); assert(worker_starts == 3 && strstr(app_state.feedback, "not in this build"));
    worker_available = true; resource_worker = true;
    key('s'); assert(app_state.mode == MESSAGES_WORKER_COMMAND && cursor_visible);
    key('\r'); assert(app_state.mode == MESSAGES_WORKER_COMMAND && worker_starts == 3);
    type("test-worker test-link"); key('\r');
    assert(app_state.mode == MESSAGES_BROWSE && worker_starts == 4);
    key('s'); assert(worker_starts == 4 && strstr(app_state.feedback, "already active"));
    worker_state = SOLAR_OS_JOB_STOPPED;
    text("s"); type("test-worker "); text("ł"); text("s");
    assert(!strcmp(app_state.edit, "test-worker łs") && worker_starts == 4);
    key(SOLAR_OS_KEY_ESCAPE);
    assert(app_state.mode == MESSAGES_BROWSE && worker_starts == 4 && !app_state.edit[0]);
    resource_worker = false;

    solar_os_messaging_inbound_t inbound = {.provider = first, .conversation_key = "room",
        .conversation_kind = SOLAR_OS_CONVERSATION_ROOM, .conversation_title = "Room",
        .sender = "Sender", .body = "first body\nsecond line"};
    bool inserted; solar_os_message_key_t message, neighbor;
    inbound.provider_message_key = 111;
    assert(solar_os_messaging_publish_inbound(&inbound, &inserted, &message) == ESP_OK && inserted);
    inbound.provider_message_key = 112; inbound.body = "keep this message";
    assert(solar_os_messaging_publish_inbound(&inbound, &inserted, &neighbor) == ESP_OK && inserted);
    key('\t'); assert(app_state.tab == MESSAGES_BROWSER && app_state.count == 1);
    key('\r'); assert(app_state.view == MESSAGES_HISTORY && app_state.count == 2);
    key('c'); assert(launches == 1 && launch_policy == SOLAR_OS_LAUNCH_CHILD_RETURN && launch_selector[0]);
    size_t cursor_before = app_state.browser.cursor;
    messages_suspend(&context); messages_resume(&context);
    assert(app_state.tab == MESSAGES_BROWSER && app_state.view == MESSAGES_HISTORY && app_state.browser.cursor == cursor_before);
    key('\r'); assert(app_state.mode == MESSAGES_DETAIL && app_state.detail.key == message);
    text("d");
    assert(!text_event("Ż") && !text_event("yes") && app_state.mode == MESSAGES_CONFIRM_DELETE);
    text("n");
    assert(solar_os_messaging_message_get(message, &app_state.detail) == ESP_OK);
    text("d"); text("y");
    assert(solar_os_messaging_message_get(message, &app_state.detail) == ESP_ERR_NOT_FOUND);
    assert(solar_os_messaging_message_get(neighbor, &app_state.detail) == ESP_OK);

    /* Pending message deletion fails without hiding it; explicit cancellation
     * removes it from the outbox and allows individual history deletion. */
    solar_os_conversation_id_t conversation = app_state.detail.conversation_id;
    solar_os_message_key_t pending;
    assert(solar_os_messaging_send(conversation, "queued", false, &pending) == ESP_OK);
    messages_refresh();
    for (size_t i = 0; i < app_state.count; i++) if (app_state.page.messages[i].key == pending) app_state.browser.cursor = i;
    key('d'); key('y');
    assert(strstr(app_state.feedback, "cancel") && solar_os_messaging_message_get(pending, &app_state.detail) == ESP_OK);
    key('x'); key('y'); key('d'); key('y');
    assert(solar_os_messaging_message_get(pending, &app_state.detail) == ESP_ERR_NOT_FOUND);

    key(SOLAR_OS_KEY_ESCAPE); key('v'); assert(app_state.view == MESSAGES_UNREAD);
    assert(app_state.count == 1 && app_state.page.messages[0].key == neighbor);
    key('r'); assert(app_state.count == 0);
    key('v'); assert(app_state.view == MESSAGES_OUTBOX && app_state.count == 0);
    key('f'); key('\r'); assert(app_state.selected == 0);
    key('\t'); assert(app_state.tab == MESSAGES_INSTANCES);
    app_state.selected = first; messages_refresh();
    key(SOLAR_OS_KEY_DOWN); assert(app_state.selected == second);
    key('d'); key(SOLAR_OS_KEY_ESCAPE);
    assert(solar_os_messaging_provider_find("second") == second);

    /* Creation uses provider metadata, including on a compact terminal. */
    key('n'); assert(app_state.mode == MESSAGES_CLASSES);
    key('\r'); assert(app_state.mode == MESSAGES_FORM);
    key('\r'); assert(cursor_visible && cursor_row == 3 && cursor_col == strlen("Instance name: "));
    type("third-"); text("Ł"); key('\r'); key(SOLAR_OS_KEY_DOWN);
    key('\r'); type("new-server"); key('\r'); text("s");
    assert(solar_os_messaging_provider_find("third-Ł") && app_state.mode == MESSAGES_BROWSE);
    key('d'); key('y');
    assert(!solar_os_messaging_provider_find("third-Ł") && solar_os_messaging_provider_find("first") == first);
    assert(solar_os_messaging_message_get(neighbor, &app_state.detail) == ESP_OK);

    inbound.provider = first; inbound.body = "paged unread";
    for (unsigned i = 0; i < 20; i++) {
        inbound.provider_message_key = 200 + i;
        assert(solar_os_messaging_publish_inbound(&inbound, &inserted, NULL) == ESP_OK && inserted);
    }
    app_state.tab = MESSAGES_BROWSER; app_state.view = MESSAGES_UNREAD;
    app_state.selected = first; messages_reset_browser();
    assert(app_state.count == 16 && app_state.more);
    key(SOLAR_OS_KEY_PAGE_UP); assert(app_state.offset == 16 && app_state.count == 4 && !app_state.more);
    key(SOLAR_OS_KEY_PAGE_DOWN); assert(app_state.offset == 0 && app_state.count == 16);
    key('v'); key('v');
    assert(app_state.view == MESSAGES_CONVERSATIONS && app_state.count == 1);
    key('a');
    assert(app_state.mode == MESSAGES_ACTIONS && app_state.menu.cursor == 0);
    text("d");
    assert(app_state.mode == MESSAGES_CONFIRM_DELETE_CONVERSATION);
    assert(screen_has("Delete conversation?") && screen_has("Room"));
    key('n');
    assert(app_state.count == 1);
    key('a'); key('\r');
    assert(app_state.view == MESSAGES_HISTORY);
    key(SOLAR_OS_KEY_ESCAPE);
    key('d'); key('y');
    assert(app_state.mode == MESSAGES_BROWSE && app_state.view == MESSAGES_CONVERSATIONS);
    assert(screen_has("Conversation deleted"));
    assert(app_state.count == 0 && solar_os_messaging_provider_find("first") == first);
    assert(solar_os_messaging_message_get(neighbor, &app_state.detail) == ESP_ERR_NOT_FOUND);

    for (cols = 20; cols <= 80; cols += 12) {
        for (rows = 7; rows <= 24; rows += 5) {
            messages_render(); key('?'); key(SOLAR_OS_KEY_END); key(SOLAR_OS_KEY_ESCAPE);
        }
    }
    rows = 10; cols = 32;
    key('\t'); assert(app_state.tab == MESSAGES_INSTANCES);
    key('n'); assert(!screen_has("LXMF (Reticulum)")); key(SOLAR_OS_KEY_ESCAPE);
    reticulum_installed = true;
    key('n'); assert(screen_has("LXMF (Reticulum)") && reticulum_state == SOLAR_OS_JOB_STOPPED);
    key('\r'); key('\r'); type("lxmf-test"); key('\r');
    key(SOLAR_OS_KEY_DOWN); key('\r');
    /* With two bytes free, reject a three-byte character and accept a two-byte one. */
    const size_t capacity = app_state.settings.fields[0].capacity;
    for (size_t i = 0; i < capacity - 3; i++) key('a');
    text("界"); text("ó"); text("s");
    assert(strlen(app_state.edit) == capacity - 1 && !strcmp(app_state.edit + capacity - 3, "ó"));
    key(SOLAR_OS_KEY_ESCAPE); key('\r');
    text("Ł"); text("ó"); key('d'); text("ź"); key(' ');
    text("К"); text("и"); text("ї"); text("в");
    key('\r'); text("s");
    assert(solar_os_messaging_provider_find("lxmf-test") == app_state.selected && app_state.selected);
    assert(reticulum_state == SOLAR_OS_JOB_STOPPED);
    key('\t'); key('s'); assert(app_state.worker_form && screen_has("TCP host") && screen_has("LoRa radio"));
    key('s'); assert(app_state.worker_form && reticulum_state == SOLAR_OS_JOB_STOPPED);
    key('\r'); type("node.local"); key('\r');
    key(SOLAR_OS_KEY_DOWN); key(SOLAR_OS_KEY_DOWN); key('\r'); type("radio0"); key('\r');
    key('s'); assert(app_state.worker_form && reticulum_state == SOLAR_OS_JOB_STOPPED);
    key(SOLAR_OS_KEY_DOWN); key('\r'); type("test-profile"); key('\r'); key('s');
    assert(app_state.mode == MESSAGES_BROWSE && reticulum_state == SOLAR_OS_JOB_RUNNING);
    key('s'); assert(app_state.mode == MESSAGES_BROWSE && screen_has("Worker already active"));

    messages_stop(&context);
    puts("messages browser, deletion, forms and child-return tests: ok");
    return 0;
}
