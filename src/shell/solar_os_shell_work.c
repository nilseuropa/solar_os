#include "solar_os_shell_work.h"

#include <stdatomic.h>
#include <string.h>

#include "solar_os_keys.h"
#include "solar_os_memory.h"
#include "solar_os_queue.h"
#include "solar_os_shutdown.h"
#include "solar_os_task.h"

#define SHELL_WORK_STACK 6144U
#define SHELL_WORK_QUEUE_LENGTH 8U
#define SHELL_WORK_SEND_WAIT_MS 25U

struct solar_os_shell_work {
    const solar_os_shell_work_ops_t *ops;
    void *state;
    QueueHandle_t messages;
    void *message;
    atomic_uint references;
    atomic_bool done;
    atomic_bool cancelled;
};

static void shell_work_unref(solar_os_shell_work_t *work)
{
    if (atomic_fetch_sub(&work->references, 1U) == 1U) {
        if (work->messages) solar_os_queue_delete(work->messages);
        solar_os_memory_free(work->message);
        solar_os_memory_free(work->state);
        solar_os_memory_free(work);
    }
}

static void shell_work_run(void *arg)
{
    solar_os_shell_work_t *work = arg;
    work->ops->run(work, work->state);
    atomic_store(&work->done, true);
    shell_work_unref(work);
    solar_os_task_delete_internal(NULL);
}

esp_err_t solar_os_shell_work_create(const solar_os_shell_work_ops_t *ops,
                                     const void *state, solar_os_shell_work_t **out)
{
    solar_os_shell_work_t *work = solar_os_memory_calloc(
        1, sizeof(*work), SOLAR_OS_MEMORY_INTERNAL_CRITICAL, "shell.work");
    if (work == NULL) return ESP_ERR_NO_MEM;
    atomic_init(&work->references, 1U);
    atomic_init(&work->done, false);
    atomic_init(&work->cancelled, false);
    work->ops = ops;
    work->state = solar_os_memory_alloc(ops->state_size,
        SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.work.state");
    if (ops->message_size != 0U) {
        work->messages = solar_os_queue_create(SHELL_WORK_QUEUE_LENGTH, ops->message_size);
        work->message = solar_os_memory_alloc(ops->message_size,
            SOLAR_OS_MEMORY_EXTERNAL_PREFERRED, "shell.work.message");
    }
    if (work->state == NULL || (ops->message_size != 0U &&
        (work->messages == NULL || work->message == NULL))) {
        shell_work_unref(work);
        return ESP_ERR_NO_MEM;
    }
    memcpy(work->state, state, ops->state_size);
    atomic_store(&work->references, 2U);
    const uint32_t stack_bytes = ops->stack_bytes != 0U ? ops->stack_bytes : SHELL_WORK_STACK;
    if (solar_os_task_create_pinned_internal(shell_work_run, "shell-command",
        stack_bytes, work, tskIDLE_PRIORITY + 1U, NULL, tskNO_AFFINITY,
        SOLAR_OS_TASK_ROLE_FOREGROUND) != pdPASS) {
        atomic_store(&work->references, 1U);
        shell_work_unref(work);
        return ESP_ERR_NO_MEM;
    }
    *out = work;
    return ESP_OK;
}

bool solar_os_shell_work_cancelled(const solar_os_shell_work_t *work)
{
    return atomic_load(&work->cancelled) || solar_os_shutdown_requested();
}

bool solar_os_shell_work_send(solar_os_shell_work_t *work, const void *message)
{
    const TickType_t delay = pdMS_TO_TICKS(SHELL_WORK_SEND_WAIT_MS);
    while (!solar_os_shell_work_cancelled(work)) {
        if (xQueueSend(work->messages, message, delay ? delay : 1U) == pdTRUE) {
            return true;
        }
    }
    return false;
}

bool solar_os_shell_work_poll(solar_os_shell_work_t *work, solar_os_shell_io_t *io,
                              int *exit_code)
{
    if (work->messages != NULL) {
        for (size_t i = 0; i < SHELL_WORK_QUEUE_LENGTH; i++) {
            if (xQueueReceive(work->messages, work->message, 0) != pdTRUE) break;
            work->ops->present(io, work->message);
        }
    }
    if (!atomic_load(&work->done) ||
        (work->messages != NULL && uxQueueMessagesWaiting(work->messages) != 0U)) {
        return false;
    }
    if (work->ops->finish != NULL) work->ops->finish(io, work->state, exit_code);
    return true;
}

void solar_os_shell_work_handle_key(solar_os_shell_work_t *work, uint8_t key)
{
    if (key == SOLAR_OS_KEY_APP_EXIT ||
        (work->ops->cancel_escape && (key == SOLAR_OS_KEY_ESCAPE || key == 0x03U))) {
        atomic_store(&work->cancelled, true);
    }
}

void solar_os_shell_work_release(solar_os_shell_work_t *work)
{
    if (work == NULL) return;
    atomic_store(&work->cancelled, true);
    shell_work_unref(work);
}
