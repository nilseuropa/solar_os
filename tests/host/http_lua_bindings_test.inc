#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "solar_os_http_client.h"

#define SOLAR_OS_VERSION "test"
#define SOLUA_HTTP_MAX_REQUEST_HEADERS 16U
#define SOLUA_HTTP_MAX_BODY (256U * 1024U)
#define SOLUA_HTTP_DEFAULT_TIMEOUT_MS 10000U
#define SOLUA_HTTP_READ_POLL_MS 100U
#define SOLUA_HTTP_NO_BODY 0

#define solar_os_memory_calloc(count, size, memory_class, owner) calloc(count, size)
#define solar_os_memory_free free

const char *esp_err_to_name(esp_err_t error) { (void)error; return "error"; }
static bool solua_should_cancel(void *user) { (void)user; return false; }
static int solua_check_esp(lua_State *L, esp_err_t error)
{ return error == ESP_OK ? 0 : luaL_error(L, "http error %d", (int)error); }
static void solua_set_int(lua_State *L, int table, const char *key, lua_Integer value)
{ table = lua_absindex(L, table); lua_pushinteger(L, value); lua_setfield(L, table, key); }
static void solua_set_bool(lua_State *L, int table, const char *key, bool value)
{ table = lua_absindex(L, table); lua_pushboolean(L, value); lua_setfield(L, table, key); }

/* The fake service records what the binding asked it to send. */
static struct {
    unsigned requests;
    solar_os_http_method_t method;
    char body[64];
    size_t body_len;
    size_t header_count;
    uint32_t timeout_ms;
    size_t max_bytes;
    bool follow_redirects;
} sent;

esp_err_t solar_os_http_perform_buffered(const solar_os_http_request_options_t *options,
                                         size_t max_body_bytes,
                                         solar_os_http_buffered_response_t *response)
{
    static uint8_t body[] = "previous response";
    static solar_os_http_response_header_t headers[] = {{"Server", "fake"}};
    sent.requests++;
    sent.method = options->method;
    assert(options->body_len < sizeof(sent.body));
    assert(options->body_len == 0 || options->body != NULL);
    memset(sent.body, 0, sizeof(sent.body));
    if (options->body_len > 0) {
        memcpy(sent.body, options->body, options->body_len);
    }
    sent.body_len = options->body_len;
    sent.header_count = options->header_count;
    sent.timeout_ms = options->timeout_ms;
    sent.max_bytes = max_body_bytes;
    sent.follow_redirects = options->follow_redirects;
    response->response.status_code = 200;
    response->body = max_body_bytes > 0 ? body : NULL;
    response->body_len = max_body_bytes > 0 ? sizeof(body) - 1 : 0;
    response->headers = headers;
    response->header_count = 1;
    return ESP_OK;
}

void solar_os_http_buffered_response_clear(solar_os_http_buffered_response_t *response)
{ memset(response, 0, sizeof(*response)); }

/* HTTP_BINDINGS */

static int http_post(lua_State *L)
{ return solua_http_perform(L, SOLAR_OS_HTTP_METHOD_POST, 1, 2, 3, 4, 5, 6); }

static int sent_get(lua_State *L)
{
    lua_newtable(L);
    solua_set_int(L, -1, "requests", sent.requests);
    solua_set_int(L, -1, "method", sent.method);
    lua_pushlstring(L, sent.body, sent.body_len);
    lua_setfield(L, -2, "body");
    solua_set_int(L, -1, "headers", (lua_Integer)sent.header_count);
    solua_set_int(L, -1, "timeout_ms", sent.timeout_ms);
    solua_set_int(L, -1, "max_bytes", (lua_Integer)sent.max_bytes);
    solua_set_bool(L, -1, "redirects", sent.follow_redirects);
    return 1;
}

/* Calls a binding with one URL while VALUE sits just past the stack top. */
static void call_with_stale_value(lua_State *L, lua_CFunction function, bool table)
{
    lua_settop(L, 0);
    lua_pushcfunction(L, function);
    lua_pushliteral(L, "http://host/");
    if (table) {
        lua_newtable(L);
    } else {
        lua_pushliteral(L, "stale");
    }
    lua_pop(L, 1);
    const int ret = lua_pcall(L, 1, 1, 0);
    if (ret != LUA_OK) fprintf(stderr, "Lua: %s\n", lua_tostring(L, -1));
    assert(ret == LUA_OK);
    assert(sent.body_len == 0);
    lua_settop(L, 0);
}

int main(void)
{
    lua_State *L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);

    const lua_CFunction bodyless[] = {solua_http_get, solua_http_head};
    for (size_t i = 0; i < sizeof(bodyless) / sizeof(bodyless[0]); i++) {
        call_with_stale_value(L, bodyless[i], false);
        call_with_stale_value(L, bodyless[i], true);
    }

    const luaL_Reg api[] = {{"get", solua_http_get}, {"head", solua_http_head},
        {"request", solua_http_request}, {"post", http_post}, {"sent", sent_get}, {NULL, NULL}};
    luaL_newlib(L, api);
    lua_setglobal(L, "http");
    lua_pushinteger(L, SOLAR_OS_HTTP_METHOD_GET);
    lua_setglobal(L, "GET");
    lua_pushinteger(L, SOLAR_OS_HTTP_METHOD_HEAD);
    lua_setglobal(L, "HEAD");
    const char *script =
        "local url = 'http://host/'\n"
        "for name, method in pairs({get = GET, head = HEAD}) do\n"
        "  local call, before = http[name], http.sent().requests\n"
        /* Result dropped, then result kept: the leftover values differ. */
        "  for _ = 1, 3 do call(url); assert(http.sent().body == '') end\n"
        "  local first = call(url); local second = call(url)\n"
        "  local s = http.sent()\n"
        "  assert(first.status_code == 200 and second.headers.Server == 'fake')\n"
        "  assert(s.requests == before + 5 and s.method == method and s.body == '')\n"
        "  call(url, {Accept = 'text/plain'}, 1234, 99, false); s = http.sent()\n"
        "  assert(s.body == '' and s.headers == 1 and s.timeout_ms == 1234)\n"
        "  assert(s.max_bytes == (method == HEAD and 0 or 99) and not s.redirects)\n"
        "end\n"
        "http.post(url, 'payload'); assert(http.sent().body == 'payload')\n"
        "http.request('GET', url); assert(http.sent().body == '')\n"
        "http.request('GET', url, 'payload'); assert(http.sent().body == 'payload')\n"
        "assert(not pcall(http.post, url, {}))\n";
    const int ret = luaL_dostring(L, script);
    if (ret != LUA_OK) fprintf(stderr, "Lua: %s\n", lua_tostring(L, -1));
    assert(ret == LUA_OK);
    lua_close(L);
    puts("Lua HTTP bindings: real interpreter, bodyless GET and HEAD, arguments PASS");
    return 0;
}
