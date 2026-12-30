from pathlib import Path
import subprocess
import tempfile
import unittest
from test_foreground_presenter import production_functions
from host_cc import host_sanitizer_flags, host_section_gc_flags
ROOT = Path(__file__).resolve().parents[1]


class NativeRemoteApiTest(unittest.TestCase):
    def test_scp_session_preserves_port_and_remote_glob(self):
        source = (ROOT / 'src/services/solar_os_scp.c').read_text()
        session = source.split('struct solar_os_scp_session {', 1)[1].split('};', 1)[0]
        default_port = next(line for line in source.splitlines()
                            if line.startswith('#define SOLAR_OS_SCP_DEFAULT_PORT '))
        harness = '''
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "solar_os_scp.h"

typedef void *QueueHandle_t;
typedef void *TaskHandle_t;
typedef int BaseType_t;
#define pdPASS 1
''' + default_port + '''
#define solar_os_memory_calloc(count, size, policy, tag) calloc(count, size)
#define solar_os_queue_create(count, size) ((QueueHandle_t)1)
#define solar_os_task_create_pinned_internal(...) pdPASS
#define strlcpy(dst, src, size) snprintf(dst, size, "%s", src)

struct solar_os_scp_session {''' + session + '''};

bool solar_os_scp_stop(solar_os_scp_session_t *session)
{
    free(session);
    return true;
}
''' + production_functions(source, ('solar_os_scp_start',)) + '''
int main(void)
{
    solar_os_scp_config_t options = {
        .direction = SOLAR_OS_SCP_DOWNLOAD,
        .host = "server",
        .username = "user",
        .local_path = "/local",
        .remote_path = "/remote/*.txt",
    };
    solar_os_scp_session_t *session = NULL;
    assert(solar_os_scp_start(&options, &session) == ESP_OK);
    assert(session->port == 22);
    assert(!session->remote_glob);
    assert(solar_os_scp_stop(session));

    options.port = 2222;
    options.remote_glob = true;
    assert(solar_os_scp_start(&options, &session) == ESP_OK);
    assert(session->port == 2222);
    assert(session->remote_glob);
    assert(strcmp(session->local_path, options.local_path) == 0);
    assert(strcmp(session->remote_path, options.remote_path) == 0);
    assert(solar_os_scp_stop(session));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'scp-session'
            subprocess.run(['cc', *host_sanitizer_flags(), '-x', 'c', '-std=c11', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-I', str(ROOT / 'tests/host'),
                '-I', str(ROOT / 'src/services'), '-I', str(ROOT / 'include'),
                '-o', str(binary), '-'], input=harness, text=True, check=True)
            subprocess.run([str(binary)], check=True)

    def test_ssh_transfer_values_handles_and_sftp_callback_lifetimes(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'remote'
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-Wall', '-Wextra', '-Werror', '-pthread',
                '-fsanitize=address,undefined', *host_sanitizer_flags(),
                '-DSOLAR_OS_PACKAGE_SERVICE_SSH=1', '-DSOLAR_OS_PACKAGE_SERVICE_SFTP=1', '-DSOLAR_OS_PACKAGE_SERVICE_SFTPSYNC=1',
                '-DSOLAR_OS_PACKAGE_SERVICE_REMOTE_FILES=1',
                '-I', str(ROOT / 'tests/host/native_abi_stubs'), '-I', str(ROOT / 'tests/host'),
                '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'), '-I', str(ROOT / 'src/services'),
                str(ROOT / 'tests/host/native_remote_api_test.c'),
                str(ROOT / 'src/services/solar_os_native_handles.c'),
                str(ROOT / 'src/services/solar_os_remote_files.c'),
                str(ROOT / 'src/services/solar_os_native_remote.c'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_ssh_command_channel_binary_io_and_cleanup(self):
        with tempfile.TemporaryDirectory() as tmp:
            binary = Path(tmp) / 'ssh-exec'
            subprocess.run(['cc', *host_sanitizer_flags(), '-std=c11', '-D_POSIX_C_SOURCE=200809L',
                '-Wall', '-Wextra', '-Werror', '-pthread',
                '-fsanitize=address,undefined', *host_sanitizer_flags(),
                '-DSOLAR_OS_PACKAGE_SERVICE_SSH=1',
                '-I', str(ROOT / 'tests/host/native_abi_stubs'),
                '-I', str(ROOT / 'tests/host/ssh_exec_stubs'), '-I', str(ROOT / 'tests/host'),
                '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'), '-I', str(ROOT / 'src/services'),
                str(ROOT / 'tests/host/ssh_exec_test.c'),
                str(ROOT / 'src/services/solar_os_native_handles.c'),
                str(ROOT / 'src/services/solar_os_native_ssh_exec.c'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=20)

    def test_strict_ssh_scp_and_sync_stop_preserves_worker_on_timeout(self):
        for name in ('ssh', 'scp', 'sftpsync'):
            function = 'solar_os_' + name + '_stop_wait'
            source = (ROOT / ('src/services/solar_os_' + name + '.c')).read_text()
            harness = '''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct { void *task; bool task_done, stop_requested, detached; } solar_os_NAME_session_t;
static unsigned destroyed;
static bool solar_os_task_wait_done(void *task, const volatile bool *done, uint32_t timeout)
{ assert(task && timeout <= 60000); return *done; }
static void NAME_session_destroy(solar_os_NAME_session_t *session) { assert(session->task_done); ++destroyed; }
'''.replace('NAME', name) + production_functions(source, (function,)) + '''
int main(void) {
    solar_os_NAME_session_t state = {.task = (void *)1};
    assert(solar_os_NAME_stop_wait(&state, 7) == ESP_ERR_TIMEOUT);
    assert(state.stop_requested && !state.detached && !destroyed);
    assert(solar_os_NAME_stop_wait(&state, 60001) == ESP_ERR_INVALID_ARG);
    state.task_done = true; assert(!solar_os_NAME_stop_wait(&state, 0)); assert(destroyed == 1);
    return 0;
}
'''.replace('NAME', name)
            with self.subTest(service=name), tempfile.TemporaryDirectory() as tmp:
                binary = Path(tmp) / name
                subprocess.run(['cc', *host_sanitizer_flags(), '-x', 'c', '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', *host_sanitizer_flags(), '-I', str(ROOT / 'tests/host'),
                    '-o', str(binary), '-'], input=harness, text=True, check=True)
                subprocess.run([str(binary)], check=True)
