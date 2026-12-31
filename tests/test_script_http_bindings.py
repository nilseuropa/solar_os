import subprocess
import tempfile
import unittest
from pathlib import Path

from host_cc import host_sanitizer_flags
from script_sources import script_source
from test_foreground_presenter import production_functions


REPOSITORY = Path(__file__).resolve().parents[1]
PYTHON_SOURCE = script_source(REPOSITORY / "src/apps/solar_os_python.c")
LUA_SOURCE = script_source(REPOSITORY / "src/apps/solar_os_lua.c")
API_DESCRIPTOR = (REPOSITORY / "src/apps/solar_os_script_api.inc").read_text(
    encoding="utf-8"
)
HTTP_HEADER = (REPOSITORY / "src/services/solar_os_http_client.h").read_text(
    encoding="utf-8"
)
HTTP_SOURCE = (REPOSITORY / "src/services/solar_os_http_client.c").read_text(
    encoding="utf-8"
)


class ScriptHttpBindingsTest(unittest.TestCase):
    def test_python_and_lua_register_the_same_http_methods(self):
        for method in (
            "request", "get", "post", "put", "patch", "delete", "head",
            "session_open", "session_request", "session_close",
            "session_close_all",
            "stream_open", "stream_read", "stream_close", "stream_close_all",
        ):
            self.assertIn(
                f"SOLAR_OS_SCRIPT_API_FUNCTION(http, {method}, {method});",
                API_DESCRIPTOR,
            )

        for source in (PYTHON_SOURCE, LUA_SOURCE):
            self.assertIn('#include "solar_os_script_api.inc"', source)
            self.assertIn("solar_os_http_perform_buffered", source)
        self.assertIn("#if SOLAR_OS_PACKAGE_SERVICE_HTTP_CLIENT", API_DESCRIPTOR)

    def test_lua_get_and_head_never_send_a_body(self):
        functions = production_functions(LUA_SOURCE, (
            "solua_http_headers_from_table", "solua_http_max_bytes",
            "solua_http_timeout_ms", "solua_http_push_response",
            "solua_http_perform", "solua_http_request", "solua_http_get",
            "solua_http_head",
        ))
        parse = production_functions(HTTP_SOURCE, ("solar_os_http_method_parse",))
        code = (REPOSITORY / "tests/host/http_lua_bindings_test.inc").read_text(
            encoding="utf-8"
        ).replace("/* HTTP_BINDINGS */", parse + "\n" + functions)
        lua = REPOSITORY / "components/lua/lua/src"
        with tempfile.TemporaryDirectory() as directory:
            test = Path(directory) / "test.c"
            test.write_text(code, encoding="utf-8")
            result = subprocess.run(
                ["cc", *host_sanitizer_flags(), "-std=c11", "-D_GNU_SOURCE",
                 "-Wall", "-Wextra", "-Werror",
                 "-include", str(REPOSITORY / "tests/host/compat.h"),
                 "-I", str(REPOSITORY / "tests/host"),
                 "-I", str(REPOSITORY / "src/services"), "-I", str(lua),
                 str(test),
                 *(str(path) for path in sorted(lua.glob("*.c"))
                   if path.name not in {"lua.c", "luac.c"}),
                 "-lm", "-ldl", "-o", str(test.with_suffix(""))],
                capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(test.with_suffix(""))],
                                    capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_stream_bindings_are_bounded_and_have_python_lua_parity(self):
        stream_header = (
            REPOSITORY / "src/services/solar_os_http_stream.h"
        ).read_text(encoding="utf-8")
        stream_source = (
            REPOSITORY / "src/services/solar_os_http_stream.c"
        ).read_text(encoding="utf-8")
        for token in (
            "SOLAR_OS_HTTP_STREAM_SESSION_MAX_HANDLES 2U",
            "SOLAR_OS_HTTP_STREAM_GLOBAL_MAX_HANDLES 4U",
            "SOLAR_OS_HTTP_STREAM_EVENT_DATA_MAX 1024U",
            "SOLAR_OS_HTTP_STREAM_EVENT_COMPLETE",
            "SOLAR_OS_HTTP_STREAM_EVENT_ERROR",
        ):
            self.assertIn(token, stream_header)
        self.assertIn("solar_os_queue_create(HTTP_STREAM_QUEUE_LEN", stream_source)
        self.assertIn("while (!http_stream_cancelled(stream))", stream_source)
        self.assertIn("HTTP_STREAM_QUEUE_POLL_MS", stream_source)
        self.assertIn("return ESP_ERR_NO_MEM", stream_source)
        self.assertIn("solar_os_task_create_pinned_internal", stream_source)
        for source in (PYTHON_SOURCE, LUA_SOURCE):
            self.assertIn("solar_os_http_stream_session_destroy", source)
            self.assertIn('"deadline_exceeded"', source)

    def test_python_and_lua_return_the_same_response_fields(self):
        for field in (
            "status_code",
            "content_length",
            "bytes_received",
            "duration_ms",
            "truncated",
            "headers_truncated",
            "headers",
            "body",
        ):
            self.assertIn(f'"{field}"', PYTHON_SOURCE)
            self.assertIn(f'"{field}"', LUA_SOURCE)

    def test_python_content_length_uses_small_int_aware_conversion(self):
        self.assertIn(
            'python_dict_store_i64(result,\n'
            '                          "content_length",\n'
            '                          response->response.content_length);',
            PYTHON_SOURCE,
        )
        self.assertNotIn(
            "mp_obj_new_int_from_ll(response->response.content_length)",
            PYTHON_SOURCE,
        )
        self.assertIn("value >= (int64_t)MP_SMALL_INT_MIN", PYTHON_SOURCE)
        self.assertIn("value <= (int64_t)MP_SMALL_INT_MAX", PYTHON_SOURCE)

    def test_buffered_client_is_bounded_and_cancellation_aware(self):
        self.assertIn("SOLAR_OS_HTTP_BUFFERED_DEFAULT_MAX_BODY", HTTP_HEADER)
        self.assertIn("SOLAR_OS_HTTP_BUFFERED_MAX_BODY", HTTP_HEADER)
        self.assertIn("solar_os_http_cancel_fn", HTTP_HEADER)
        self.assertIn("request->options.should_cancel", HTTP_SOURCE)
        self.assertIn("response->body_truncated = true", HTTP_SOURCE)
        self.assertIn("response->headers_truncated = true", HTTP_SOURCE)

    def test_http_client_expands_tx_buffer_for_long_request_headers(self):
        self.assertIn("solar_os_http_transmit_buffer_size", HTTP_SOURCE)
        self.assertIn("SOLAR_OS_HTTP_HEADER_LINE_RESERVE", HTTP_SOURCE)
        self.assertIn("if (configured < required)", HTTP_SOURCE)
        self.assertIn(".buffer_size_tx = transmit_buffer_size", HTTP_SOURCE)

    def test_persistent_sessions_are_bounded_same_origin_and_runtime_owned(self):
        for token in (
            "SOLAR_OS_HTTP_SESSION_MAX_HANDLES 2U",
            "SOLAR_OS_HTTP_SESSION_GLOBAL_MAX_HANDLES 4U",
            "solar_os_http_url_matches_origin",
            "esp_http_client_delete_all_headers",
            "esp_http_client_set_user_data",
            '"Host",\n                                         connection->host_header',
            "solar_os_task_create_pinned_internal",
            "solar_os_http_request_abort",
            "err == ESP_ERR_NOT_SUPPORTED",
            "esp_http_client_get_status_code(connection->client) == 401",
            "request->options.method == SOLAR_OS_HTTP_METHOD_GET",
            "request->options.method == SOLAR_OS_HTTP_METHOD_HEAD",
        ):
            self.assertIn(token, HTTP_HEADER + HTTP_SOURCE)
        for source in (PYTHON_SOURCE, LUA_SOURCE):
            self.assertIn("solar_os_http_session_context_destroy", source)
            self.assertIn("solar_os_http_session_request", source)


if __name__ == "__main__":
    unittest.main()
