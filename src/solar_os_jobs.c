#include "solar_os_jobs.h"
#include "solar_os_shutdown.h"

#include <stdio.h>
#include <inttypes.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "jobs/solar_os_job_registry.h"
#include "solar_os_log.h"
#include "solar_os_memory.h"
#include "solar_os_task.h"

typedef solar_os_arguments_t solar_os_job_pending_start_t;

typedef struct {
    const solar_os_job_registry_entry_t *entry;
    solar_os_job_registry_entry_t dynamic_entry;
    bool dynamic;
    solar_os_job_state_t state;
    esp_err_t last_error;
    uint32_t tick_count;
    uint32_t last_tick_ms;
    uint32_t generation;
    solar_os_tick_stats_t tick_stats;
    size_t callback_refs;
    size_t detail_refs;
    TaskHandle_t callback_task;
    bool stop_after_callback;
    bool lifecycle_busy;
    solar_os_job_pending_start_t *pending_start;
    char owner[SOLAR_OS_JOB_OWNER_MAX];
    size_t resource_count;
    solar_os_job_resource_t resources[SOLAR_OS_JOB_RESOURCE_MAX];
} solar_os_job_runtime_t;

#define SOLAR_OS_DYNAMIC_JOBS_MAX 16U
#define SOLAR_OS_JOB_RUNTIME_CAPACITY (SOLAR_OS_JOBS_MAX + SOLAR_OS_DYNAMIC_JOBS_MAX)

static EXT_RAM_BSS_ATTR solar_os_job_runtime_t job_runtimes[SOLAR_OS_JOB_RUNTIME_CAPACITY];
static size_t job_runtime_count;
static size_t static_job_runtime_count;
static uint32_t next_job_generation;
static bool jobs_initialized;
static portMUX_TYPE jobs_lock = portMUX_INITIALIZER_UNLOCKED;

_Static_assert(SOLAR_OS_JOB_OWNER_MAX == SOLAR_OS_PORT_OWNER_MAX, "job owner names fit port handles");
_Static_assert(SOLAR_OS_JOB_KIND_BACKGROUND == SOLAR_OS_NATIVE_JOB_BACKGROUND &&
    SOLAR_OS_JOB_KIND_INTERACTIVE == SOLAR_OS_NATIVE_JOB_INTERACTIVE, "native job kind values");

static int job_index_by_name(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return -1;
    }

    for (size_t i = 0; i < job_runtime_count; i++) {
        if (job_runtimes[i].entry != NULL &&
            job_runtimes[i].entry->name != NULL &&
            strcmp(job_runtimes[i].entry->name, name) == 0) {
            return (int)i;
        }
    }

    return -1;
}

static int job_index_by_owner(const char *owner)
{
    if (owner == NULL || owner[0] == '\0') {
        return -1;
    }

    for (size_t i = 0; i < job_runtime_count; i++) {
        const solar_os_job_runtime_t *runtime = &job_runtimes[i];
        if (runtime->entry == NULL || runtime->entry->name == NULL) {
            continue;
        }
        if (runtime->owner[0] != '\0' && strcmp(runtime->owner, owner) == 0) {
            return (int)i;
        }
        if (strcmp(runtime->entry->name, owner) == 0) {
            return (int)i;
        }
        if (strncmp(owner, "job:", 4) == 0 && strcmp(runtime->entry->name, owner + 4) == 0) {
            return (int)i;
        }
    }

    return -1;
}

static int job_index_by_ordinal(size_t ordinal)
{
    for (size_t i = 0; i < job_runtime_count; i++) {
        if (job_runtimes[i].entry == NULL) {
            continue;
        }
        if (ordinal == 0U) {
            return (int)i;
        }
        ordinal--;
    }
    return -1;
}

static esp_err_t job_start_callback(const solar_os_job_t *job,
                                    solar_os_context_t *ctx,
                                    int argc,
                                    char **argv)
{
    if (job == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (job->start_with_user != NULL) {
        return job->start_with_user(job->callback_user, ctx, argc, argv);
    }
    return job->start != NULL ? job->start(ctx, argc, argv) : ESP_OK;
}

static void job_stop_callback(const solar_os_job_t *job,
                              solar_os_context_t *ctx)
{
    if (job == NULL) {
        return;
    }
    if (job->stop_with_user != NULL) {
        job->stop_with_user(job->callback_user, ctx);
    } else if (job->stop != NULL) {
        job->stop(ctx);
    }
}

static bool job_event_callback(const solar_os_job_t *job,
                               solar_os_context_t *ctx,
                               const solar_os_event_t *event)
{
    if (job == NULL) {
        return false;
    }
    if (job->event_with_user != NULL) {
        return job->event_with_user(job->callback_user, ctx, event);
    }
    return job->event != NULL && job->event(ctx, event);
}

static bool job_has_start(const solar_os_job_t *job)
{
    return job != NULL && (job->start != NULL || job->start_with_user != NULL);
}

static bool job_has_event(const solar_os_job_t *job)
{
    return job != NULL && (job->event != NULL || job->event_with_user != NULL);
}

static solar_os_job_kind_t job_kind_from_runtime(const solar_os_job_runtime_t *runtime)
{
    if (runtime == NULL ||
        runtime->entry == NULL ||
        runtime->entry->job == NULL) {
        return SOLAR_OS_JOB_KIND_BACKGROUND;
    }
    return runtime->entry->job->kind;
}

static void job_clear_resources_by_index(size_t index)
{
    if (index >= job_runtime_count) {
        return;
    }

    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    runtime->resource_count = 0;
    memset(runtime->resources, 0, sizeof(runtime->resources));
}

static uint32_t job_next_generation(solar_os_job_runtime_t *runtime)
{
    if (++next_job_generation == 0) ++next_job_generation;
    runtime->generation = next_job_generation;
    return runtime->generation;
}

static solar_os_job_pending_start_t *job_pending_start_create(
    int argc,
    char **argv)
{
    solar_os_job_pending_start_t *pending =
        solar_os_memory_calloc(1,
                               sizeof(*pending),
                               SOLAR_OS_MEMORY_EXTERNAL_REQUIRED,
                               "job.pending");
    if (pending == NULL) {
        return NULL;
    }
    if (solar_os_arguments_set(pending, argc, (const char *const *)argv,
            NULL, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED) != ESP_OK) {
        solar_os_memory_free(pending);
        return NULL;
    }
    return pending;
}

static void job_pending_start_destroy(solar_os_job_pending_start_t *pending)
{
    if (pending == NULL) return;
    solar_os_arguments_clear(pending);
    solar_os_memory_free(pending);
}

static void job_pending_start_free(solar_os_job_pending_start_t *pending,
                                   bool launched)
{
    if (pending == NULL) {
        return;
    }
    job_pending_start_destroy(pending);
    solar_os_task_note_wait_finished(launched);
}

static void job_complete_stop(solar_os_job_runtime_t *runtime,
                              uint32_t generation,
                              const solar_os_job_t *job,
                              solar_os_context_t *ctx)
{
    job_stop_callback(job, ctx);

    portENTER_CRITICAL(&jobs_lock);
    if (runtime->generation == generation && runtime->lifecycle_busy) {
        runtime->last_error = ESP_OK;
        runtime->lifecycle_busy = false;
    }
    portEXIT_CRITICAL(&jobs_lock);
}

static esp_err_t job_call_start(const solar_os_job_t *job,
                                solar_os_context_t *ctx,
                                solar_os_job_pending_start_t *pending)
{
    if (job == NULL || pending == NULL || !job_has_start(job)) {
        return ESP_OK;
    }
    char *argv[SOLAR_OS_APP_ARG_MAX] = {0};
    for (int i = 0; i < pending->argc; i++) {
        argv[i] = (char *)solar_os_arguments_get(pending, i);
    }
    return job_start_callback(job, ctx, pending->argc, argv);
}

static bool job_status_from_runtime(size_t index, solar_os_job_status_t *status)
{
    if (status == NULL || index >= job_runtime_count || job_runtimes[index].entry == NULL) {
        return false;
    }

    const solar_os_job_runtime_t *runtime = &job_runtimes[index];
    *status = (solar_os_job_status_t){
        .kind = job_kind_from_runtime(runtime),
        .state = runtime->state,
        .last_error = runtime->last_error,
        .tick_count = runtime->tick_count,
        .last_tick_ms = runtime->last_tick_ms,
        .generation = runtime->generation,
        .has_event = job_has_event(runtime->entry->job),
        .has_detail = runtime->entry->job != NULL &&
            (runtime->entry->job->detail || runtime->entry->job->detail_with_user),
        .worker_stack_bytes =
            runtime->entry->job != NULL ? runtime->entry->job->worker_stack_bytes : 0,
        .worker_stack_external =
            runtime->entry->job != NULL && runtime->entry->job->worker_stack_external,
        .tick_stats = runtime->tick_stats,
        .resource_count = runtime->resource_count,
    };
    strlcpy(status->name, runtime->entry->name, sizeof(status->name));
    if (runtime->entry->summary) strlcpy(status->summary, runtime->entry->summary, sizeof(status->summary));
    strlcpy(status->owner, runtime->owner, sizeof(status->owner));
    memcpy(status->resources,
           runtime->resources,
           runtime->resource_count * sizeof(runtime->resources[0]));
    return true;
}

/* A longer list would be cut when it is read, and the value of a lost option
 * would reach the shell history. Refuse the job instead. */
static bool job_secret_options_fit(const solar_os_job_t *job)
{
    return job == NULL || job->secret_options == NULL ||
        strlen(job->secret_options) < SOLAR_OS_NATIVE_JOB_SECRET_OPTIONS_MAX;
}

esp_err_t solar_os_jobs_init(void)
{
    esp_err_t ret = ESP_OK;
    bool refused = false;

    portENTER_CRITICAL(&jobs_lock);
    if (!jobs_initialized) {
        memset(job_runtimes, 0, sizeof(job_runtimes));
        static_job_runtime_count = solar_os_job_registry_count();
        job_runtime_count = static_job_runtime_count;
        if (static_job_runtime_count != SOLAR_OS_JOBS_MAX) {
            ret = ESP_ERR_INVALID_SIZE;
        }

        for (size_t i = 0; ret == ESP_OK && i < job_runtime_count; i++) {
            const solar_os_job_registry_entry_t *entry = solar_os_job_registry_get(i);
            if (entry != NULL && !job_secret_options_fit(entry->job)) {
                refused = true;
                entry = NULL;
            }
            job_runtimes[i].entry = entry;
            job_runtimes[i].state = SOLAR_OS_JOB_STOPPED;
            job_runtimes[i].last_error = ESP_OK;
            if (job_runtimes[i].entry != NULL) {
                (void)solar_os_jobs_owner_name(job_runtimes[i].entry->name,
                                               job_runtimes[i].owner,
                                               sizeof(job_runtimes[i].owner));
            }
        }
        jobs_initialized = ret == ESP_OK;
    }
    portEXIT_CRITICAL(&jobs_lock);

    for (size_t i = 0; refused && i < solar_os_job_registry_count(); i++) {
        const solar_os_job_registry_entry_t *entry = solar_os_job_registry_get(i);
        if (entry != NULL && !job_secret_options_fit(entry->job)) {
            SOLAR_OS_LOGE("solar_os_jobs", "job %s refused: secret options are too long", entry->name);
        }
    }
    return ret;
}

esp_err_t solar_os_jobs_register_dynamic(const char *name,
                                         const char *summary,
                                         const solar_os_job_t *job)
{
    if (name == NULL || name[0] == '\0' || strlen(name) >= SOLAR_OS_JOB_NAME_MAX ||
        summary == NULL || strlen(summary) >= SOLAR_OS_JOB_SUMMARY_MAX ||
        !job_secret_options_fit(job) ||
        job == NULL || job->name == NULL ||
        strcmp(name, job->name) != 0 || !job_has_start(job)) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }

    portENTER_CRITICAL(&jobs_lock);
    if (job_index_by_name(name) >= 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    size_t index = static_job_runtime_count;
    while (index < SOLAR_OS_JOB_RUNTIME_CAPACITY &&
           job_runtimes[index].entry != NULL) {
        index++;
    }
    if (index >= SOLAR_OS_JOB_RUNTIME_CAPACITY) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NO_MEM;
    }

    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    memset(runtime, 0, sizeof(*runtime));
    runtime->dynamic_entry = (solar_os_job_registry_entry_t) {
        .name = name,
        .summary = summary,
        .job = job,
    };
    runtime->entry = &runtime->dynamic_entry;
    runtime->dynamic = true;
    runtime->state = SOLAR_OS_JOB_STOPPED;
    runtime->last_error = ESP_OK;
    (void)solar_os_jobs_owner_name(name, runtime->owner, sizeof(runtime->owner));
    if (index >= job_runtime_count) {
        job_runtime_count = index + 1U;
    }
    portEXIT_CRITICAL(&jobs_lock);
    return ESP_OK;
}

esp_err_t solar_os_jobs_unregister_dynamic(const char *name,
                                           const solar_os_job_t *job)
{
    if (name == NULL || job == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }

    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NOT_FOUND;
    }
    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (!runtime->dynamic || runtime->entry == NULL ||
        runtime->entry->job != job) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_ARG;
    }
    if (runtime->state != SOLAR_OS_JOB_STOPPED || runtime->lifecycle_busy ||
        runtime->callback_refs != 0U || runtime->detail_refs != 0U || runtime->pending_start != NULL) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    memset(runtime, 0, sizeof(*runtime));
    while (job_runtime_count > static_job_runtime_count &&
           job_runtimes[job_runtime_count - 1U].entry == NULL) {
        job_runtime_count--;
    }
    portEXIT_CRITICAL(&jobs_lock);
    return ESP_OK;
}

size_t solar_os_jobs_count(void)
{
    if (solar_os_jobs_init() != ESP_OK) {
        return 0;
    }
    portENTER_CRITICAL(&jobs_lock);
    size_t count = 0U;
    for (size_t i = 0; i < job_runtime_count; i++) {
        if (job_runtimes[i].entry != NULL) {
            count++;
        }
    }
    portEXIT_CRITICAL(&jobs_lock);
    return count;
}

bool solar_os_jobs_get(size_t index, solar_os_job_status_t *status)
{
    if (solar_os_jobs_init() != ESP_OK) {
        return false;
    }
    portENTER_CRITICAL(&jobs_lock);
    const int runtime_index = job_index_by_ordinal(index);
    const bool found = runtime_index >= 0 &&
        job_status_from_runtime((size_t)runtime_index, status);
    portEXIT_CRITICAL(&jobs_lock);
    return found;
}

bool solar_os_jobs_get_by_name(const char *name, solar_os_job_status_t *status)
{
    if (solar_os_jobs_init() != ESP_OK) {
        return false;
    }

    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    const bool found = index >= 0 && job_status_from_runtime((size_t)index, status);
    portEXIT_CRITICAL(&jobs_lock);
    return found;
}

bool solar_os_jobs_get_by_owner(const char *owner, solar_os_job_status_t *status)
{
    if (solar_os_jobs_init() != ESP_OK) {
        return false;
    }

    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_owner(owner);
    const bool found = index >= 0 && job_status_from_runtime((size_t)index, status);
    portEXIT_CRITICAL(&jobs_lock);
    return found;
}

static void job_finish_inspection(solar_os_job_inspection_t *inspection,
                                  bool lifecycle_busy,
                                  bool startable)
{
    if (inspection == NULL) {
        return;
    }
    if (lifecycle_busy) {
        inspection->disposition = SOLAR_OS_JOB_START_BLOCKED;
        inspection->reason = SOLAR_OS_JOB_START_REASON_LIFECYCLE_BUSY;
    } else if (inspection->status.state == SOLAR_OS_JOB_WAITING) {
        inspection->disposition = SOLAR_OS_JOB_START_WAITING_MEMORY;
        inspection->reason = SOLAR_OS_JOB_START_REASON_WORKER_STACK_MEMORY;
    } else if (inspection->status.state == SOLAR_OS_JOB_RUNNING) {
        inspection->disposition = SOLAR_OS_JOB_START_RUNNING;
        inspection->reason = SOLAR_OS_JOB_START_REASON_ALREADY_RUNNING;
    } else if (!startable) {
        inspection->disposition = SOLAR_OS_JOB_START_BLOCKED;
        inspection->reason = SOLAR_OS_JOB_START_REASON_NOT_STARTABLE;
    } else if (inspection->status.worker_stack_bytes > 0 &&
               !solar_os_task_can_create(
                   inspection->status.worker_stack_bytes,
                   SOLAR_OS_TASK_ROLE_BACKGROUND,
                   inspection->status.worker_stack_external)) {
        inspection->disposition = SOLAR_OS_JOB_START_WAITING_MEMORY;
        inspection->reason = SOLAR_OS_JOB_START_REASON_WORKER_STACK_MEMORY;
    } else {
        inspection->disposition = SOLAR_OS_JOB_START_READY;
        inspection->reason = SOLAR_OS_JOB_START_REASON_NONE;
    }
}

static bool job_inspection_from_runtime(
    size_t index,
    solar_os_job_inspection_t *inspection,
    bool *lifecycle_busy,
    bool *startable)
{
    if (inspection == NULL || lifecycle_busy == NULL || startable == NULL ||
        !job_status_from_runtime(index, &inspection->status)) {
        return false;
    }
    const solar_os_job_runtime_t *runtime = &job_runtimes[index];
    *lifecycle_busy = runtime->lifecycle_busy;
    *startable = runtime->entry != NULL && job_has_start(runtime->entry->job);
    return true;
}

static bool job_inspect(size_t ordinal, const char *key, bool by_owner,
                         solar_os_job_inspection_t *inspection)
{
    if (!inspection) return false;
    memset(inspection, 0, sizeof(*inspection));
    if (solar_os_jobs_init() != ESP_OK) return false;
    bool lifecycle_busy = false;
    bool startable = false;
    portENTER_CRITICAL(&jobs_lock);
    const int runtime_index = key ? (by_owner ? job_index_by_owner(key) : job_index_by_name(key)) :
        job_index_by_ordinal(ordinal);
    const bool found = runtime_index >= 0 &&
        job_inspection_from_runtime((size_t)runtime_index,
                                    inspection,
                                    &lifecycle_busy,
                                    &startable);
    portEXIT_CRITICAL(&jobs_lock);
    if (found) {
        job_finish_inspection(inspection, lifecycle_busy, startable);
    }
    return found;
}

bool solar_os_jobs_inspect(size_t index, solar_os_job_inspection_t *inspection)
{
    return job_inspect(index, NULL, false, inspection);
}

bool solar_os_jobs_inspect_by_name(
    const char *name,
    solar_os_job_inspection_t *inspection)
{
    return name && job_inspect(0, name, false, inspection);
}

bool solar_os_jobs_inspect_by_owner(const char *owner, solar_os_job_inspection_t *inspection)
{
    return owner && job_inspect(0, owner, true, inspection);
}

esp_err_t solar_os_jobs_start(solar_os_context_t *ctx, const char *name, int argc, char **argv)
{
    if (solar_os_shutdown_requested()) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }

    ret = solar_os_arguments_measure(argc, (const char *const *)argv, NULL);
    if (ret != ESP_OK) return ret;

    /* Dynamic descriptors can be released by a concurrent unregister. Copy
     * admission facts under the registry lock; no borrowed descriptor escapes
     * into the memory preflight. Lifecycle ownership is acquired below. */
    uint32_t admission_stack = 0;
    bool admission_external = false;
    portENTER_CRITICAL(&jobs_lock);
    const int admission_index = job_index_by_name(name);
    if (admission_index >= 0 && job_runtimes[admission_index].entry != NULL) {
        const solar_os_job_t *job = job_runtimes[admission_index].entry->job;
        if (job != NULL) {
            admission_stack = job->worker_stack_bytes;
            admission_external = job->worker_stack_external;
        }
    }
    portEXIT_CRITICAL(&jobs_lock);
    if (admission_index < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    const bool wait_for_memory =
        admission_stack > 0 &&
        !solar_os_task_can_create(admission_stack,
                                  SOLAR_OS_TASK_ROLE_BACKGROUND,
                                  admission_external);
    solar_os_job_pending_start_t *new_pending = NULL;
    if (wait_for_memory) {
        new_pending = job_pending_start_create(argc, argv);
        if (new_pending == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    const solar_os_job_t *active_job = NULL;
    solar_os_job_pending_start_t *old_pending = NULL;
    uint32_t generation = 0;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        job_pending_start_destroy(new_pending);
        return ESP_ERR_NOT_FOUND;
    }
    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (runtime->lifecycle_busy || runtime->entry == NULL || runtime->entry->job == NULL) {
        portEXIT_CRITICAL(&jobs_lock);
        job_pending_start_destroy(new_pending);
        return ESP_ERR_INVALID_STATE;
    }
    if (runtime->callback_refs != 0 &&
        runtime->callback_task == xTaskGetCurrentTaskHandle()) {
        portEXIT_CRITICAL(&jobs_lock);
        job_pending_start_destroy(new_pending);
        return ESP_ERR_INVALID_STATE;
    }
    runtime->lifecycle_busy = true;
    active_job = runtime->entry->job;
    const bool was_running = runtime->state == SOLAR_OS_JOB_RUNNING;
    old_pending = runtime->pending_start;
    runtime->pending_start = NULL;
    generation = job_next_generation(runtime);
    runtime->state = SOLAR_OS_JOB_STOPPED;
    job_clear_resources_by_index((size_t)index);
    portEXIT_CRITICAL(&jobs_lock);

    for (;;) {
        portENTER_CRITICAL(&jobs_lock);
        const size_t callback_refs = runtime->callback_refs;
        portEXIT_CRITICAL(&jobs_lock);
        if (callback_refs == 0) {
            break;
        }
        vTaskDelay(1);
    }
    if (was_running) {
        job_stop_callback(active_job, ctx);
    }
    job_pending_start_free(old_pending, false);

    if (new_pending != NULL) {
        bool queued = false;
        portENTER_CRITICAL(&jobs_lock);
        if (runtime->generation == generation && runtime->lifecycle_busy) {
            runtime->pending_start = new_pending;
            runtime->last_error = ESP_OK;
            runtime->tick_count = 0;
            runtime->last_tick_ms = 0;
            solar_os_tick_stats_reset(&runtime->tick_stats);
            runtime->state = SOLAR_OS_JOB_WAITING;
            runtime->lifecycle_busy = false;
            queued = true;
        }
        portEXIT_CRITICAL(&jobs_lock);
        if (queued) {
            solar_os_task_note_wait_queued();
            SOLAR_OS_LOGI("solar_os_jobs",
                          "queued %s until %u-byte background stack is available",
                          name,
                          (unsigned)admission_stack);
            return ESP_OK;
        }
        job_pending_start_destroy(new_pending);
        return ESP_ERR_INVALID_STATE;
    }

    ret = ESP_OK;
    if (job_has_start(active_job)) {
        ret = job_start_callback(active_job, ctx, argc, argv);
    }

    /*
     * The descriptor preflight is intentionally advisory: another subsystem
     * can consume SRAM before the worker reaches the centralized create call.
     * Preserve the request in PSRAM when that race is lost so all background
     * launches have the same wait-and-retry behavior.
     */
    if (ret == ESP_ERR_NO_MEM &&
        admission_stack > 0) {
        new_pending = job_pending_start_create(argc, argv);
    }

    bool queued_after_race = false;
    portENTER_CRITICAL(&jobs_lock);
    if (runtime->generation == generation && runtime->lifecycle_busy) {
        runtime->tick_count = 0;
        runtime->last_tick_ms = 0;
        solar_os_tick_stats_reset(&runtime->tick_stats);
        if (new_pending != NULL) {
            runtime->pending_start = new_pending;
            runtime->last_error = ESP_OK;
            runtime->state = SOLAR_OS_JOB_WAITING;
            queued_after_race = true;
        } else {
            runtime->last_error = ret;
            runtime->state = ret == ESP_OK ?
                SOLAR_OS_JOB_RUNNING : SOLAR_OS_JOB_FAILED;
        }
        runtime->lifecycle_busy = false;
        if (ret != ESP_OK && !queued_after_race) {
            job_clear_resources_by_index((size_t)index);
        }
    }
    portEXIT_CRITICAL(&jobs_lock);
    if (queued_after_race) {
        solar_os_task_note_wait_queued();
        SOLAR_OS_LOGI("solar_os_jobs",
                      "queued %s after a concurrent SRAM allocation",
                      name);
        return ESP_OK;
    }
    job_pending_start_destroy(new_pending);
    return ret;
}

static solar_os_job_runtime_t *job_retain_for_detail(const char *name)
{
    if (solar_os_jobs_init() != ESP_OK) return NULL;
    solar_os_job_runtime_t *runtime = NULL;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index >= 0 && job_runtimes[index].entry->job) {
        runtime = &job_runtimes[index];
        runtime->detail_refs++;
    }
    portEXIT_CRITICAL(&jobs_lock);
    return runtime;
}

static void job_release_detail(solar_os_job_runtime_t *runtime)
{
    portENTER_CRITICAL(&jobs_lock);
    runtime->detail_refs--;
    portEXIT_CRITICAL(&jobs_lock);
}

bool solar_os_jobs_get_error_detail(const char *name, char *buffer, size_t buffer_len)
{
    if (!buffer || !buffer_len) return false;
    buffer[0] = '\0';
    solar_os_job_runtime_t *runtime = job_retain_for_detail(name);
    if (!runtime) return false;
    const solar_os_job_t *job = runtime->entry->job;
    if (job->error_detail) job->error_detail(buffer, buffer_len);
    job_release_detail(runtime);
    buffer[buffer_len - 1U] = '\0';
    return buffer[0] != '\0';
}

bool solar_os_jobs_get_secret_options(const char *name, char *options, size_t options_len)
{
    if (!options || !options_len) return false;
    options[0] = '\0';
    if (solar_os_jobs_init() != ESP_OK) return false;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    const solar_os_job_t *job = index >= 0 ? job_runtimes[index].entry->job : NULL;
    if (job && job->secret_options) strlcpy(options, job->secret_options, options_len);
    portEXIT_CRITICAL(&jobs_lock);
    return index >= 0;
}

esp_err_t solar_os_jobs_print_detail(solar_os_context_t *ctx, const char *name)
{
    if (!ctx || !name || !*name) return ESP_ERR_INVALID_ARG;
    solar_os_job_runtime_t *runtime = job_retain_for_detail(name);
    if (!runtime) return ESP_ERR_NOT_FOUND;
    const solar_os_job_t *job = runtime->entry->job;
    const bool supported = job->detail || job->detail_with_user;
    if (job->detail_with_user) job->detail_with_user(job->callback_user, ctx);
    else if (job->detail) job->detail(ctx);
    job_release_detail(runtime);
    return supported ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

esp_err_t solar_os_jobs_stop(solar_os_context_t *ctx, const char *name)
{
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }

    const solar_os_job_t *active_job = NULL;
    uint32_t generation = 0;
    bool stop_after_callback = false;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NOT_FOUND;
    }
    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (runtime->lifecycle_busy) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (solar_os_shutdown_requested() && runtime->callback_refs != 0) {
        /* Keep the scheduler free to drain requests from the callback. */
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (runtime->state != SOLAR_OS_JOB_RUNNING) {
        solar_os_job_pending_start_t *pending = runtime->pending_start;
        runtime->pending_start = NULL;
        runtime->state = SOLAR_OS_JOB_STOPPED;
        job_clear_resources_by_index((size_t)index);
        portEXIT_CRITICAL(&jobs_lock);
        job_pending_start_free(pending, false);
        return ESP_OK;
    }
    runtime->lifecycle_busy = true;
    active_job = runtime->entry != NULL ? runtime->entry->job : NULL;
    stop_after_callback =
        runtime->callback_refs != 0 &&
        runtime->callback_task == xTaskGetCurrentTaskHandle();
    /*
     * A job callback can dispatch a shell command (displayd does this for
     * browser input). It cannot wait for its own callback reference; finish
     * teardown immediately after that callback returns instead.
     */
    runtime->stop_after_callback = stop_after_callback;
    generation = job_next_generation(runtime);
    runtime->state = SOLAR_OS_JOB_STOPPED;
    job_clear_resources_by_index((size_t)index);
    portEXIT_CRITICAL(&jobs_lock);

    if (stop_after_callback) {
        return ESP_OK;
    }

    for (;;) {
        portENTER_CRITICAL(&jobs_lock);
        const size_t callback_refs = runtime->callback_refs;
        portEXIT_CRITICAL(&jobs_lock);
        if (callback_refs == 0) {
            break;
        }
        vTaskDelay(1);
    }
    job_complete_stop(runtime, generation, active_job, ctx);
    return ESP_OK;
}

esp_err_t solar_os_jobs_prepare_shutdown(solar_os_context_t *ctx)
{
    const size_t count = solar_os_jobs_count();
    for (size_t i = 0; i < count; i++) {
        solar_os_job_status_t status;
        if (!solar_os_jobs_get(i, &status)) continue;
        /* STOPPED may still have an outstanding stop callback. */
        const esp_err_t err = solar_os_jobs_stop(ctx, status.name);
        if (err == ESP_ERR_INVALID_STATE) return ESP_ERR_NOT_FINISHED;
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) return err;
    }
    return ESP_OK;
}

esp_err_t solar_os_jobs_get_generation(const char *name, uint32_t *generation)
{
    if (generation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NOT_FOUND;
    }
    *generation = job_runtimes[index].generation;
    portEXIT_CRITICAL(&jobs_lock);
    return ESP_OK;
}

esp_err_t solar_os_jobs_mark_stopped(const char *name,
                                     uint32_t generation,
                                     esp_err_t last_error)
{
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NOT_FOUND;
    }
    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (generation == 0 || runtime->generation != generation ||
        runtime->state != SOLAR_OS_JOB_RUNNING || runtime->lifecycle_busy) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    runtime->state = SOLAR_OS_JOB_STOPPED;
    runtime->last_error = last_error;
    job_clear_resources_by_index((size_t)index);
    portEXIT_CRITICAL(&jobs_lock);
    return ESP_OK;
}

static void job_retry_pending_start(size_t index, solar_os_context_t *ctx)
{
    if (solar_os_shutdown_requested()) return;
    const solar_os_job_t *job = NULL;
    solar_os_job_pending_start_t *pending = NULL;
    uint32_t generation = 0;
    uint32_t worker_stack = 0;
    bool worker_external = false;

    portENTER_CRITICAL(&jobs_lock);
    if (index < job_runtime_count) {
        solar_os_job_runtime_t *runtime = &job_runtimes[index];
        if (runtime->state == SOLAR_OS_JOB_WAITING &&
            !runtime->lifecycle_busy &&
            runtime->pending_start != NULL &&
            runtime->entry != NULL &&
            runtime->entry->job != NULL) {
            worker_stack = runtime->entry->job->worker_stack_bytes;
            worker_external = runtime->entry->job->worker_stack_external;
            pending = runtime->pending_start;
            generation = runtime->generation;
        }
    }
    portEXIT_CRITICAL(&jobs_lock);

    if (pending == NULL ||
        !solar_os_task_can_create(worker_stack,
                                  SOLAR_OS_TASK_ROLE_BACKGROUND,
                                  worker_external)) {
        return;
    }

    bool claimed = false;
    portENTER_CRITICAL(&jobs_lock);
    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (runtime->generation == generation &&
        runtime->state == SOLAR_OS_JOB_WAITING &&
        !runtime->lifecycle_busy &&
        runtime->pending_start == pending &&
        runtime->entry != NULL && runtime->entry->job != NULL) {
        runtime->lifecycle_busy = true;
        job = runtime->entry->job;
        claimed = true;
    }
    portEXIT_CRITICAL(&jobs_lock);
    if (!claimed) {
        return;
    }

    const esp_err_t ret = job_call_start(job, ctx, pending);
    bool finished = false;
    portENTER_CRITICAL(&jobs_lock);
    if (runtime->generation == generation &&
        runtime->state == SOLAR_OS_JOB_WAITING &&
        runtime->lifecycle_busy &&
        runtime->pending_start == pending) {
        runtime->last_error = ret;
        runtime->lifecycle_busy = false;
        if (ret != ESP_ERR_NO_MEM) {
            runtime->pending_start = NULL;
            runtime->state = ret == ESP_OK ?
                SOLAR_OS_JOB_RUNNING : SOLAR_OS_JOB_FAILED;
            if (ret != ESP_OK) {
                job_clear_resources_by_index(index);
            }
            finished = true;
        }
    }
    portEXIT_CRITICAL(&jobs_lock);

    if (finished) {
        job_pending_start_free(pending, ret == ESP_OK);
        if (ret == ESP_OK) {
            SOLAR_OS_LOGI("solar_os_jobs", "started queued job %s", job->name);
        } else {
            SOLAR_OS_LOGW("solar_os_jobs",
                          "queued job %s failed: %s",
                          job->name,
                          esp_err_to_name(ret));
        }
    }
}

void solar_os_jobs_tick(solar_os_context_t *ctx, uint32_t now_ms)
{
    if (solar_os_jobs_init() != ESP_OK) {
        return;
    }

    const solar_os_event_t event = {
        .type = SOLAR_OS_EVENT_TICK,
        .data.tick_ms = now_ms,
    };

    const size_t job_count = job_runtime_count;
    for (size_t i = 0; i < job_count; i++) {
        if (job_runtimes[i].entry == NULL) {
            continue;
        }
        job_retry_pending_start(i, ctx);

        const solar_os_job_t *callback_job = NULL;
        uint32_t generation = 0;
        int64_t started_us = 0;
        portENTER_CRITICAL(&jobs_lock);
        solar_os_job_runtime_t *runtime = &job_runtimes[i];
        if (runtime->state == SOLAR_OS_JOB_RUNNING &&
            !runtime->lifecycle_busy &&
            runtime->entry != NULL &&
            runtime->entry->job != NULL &&
            job_has_event(runtime->entry->job) &&
            solar_os_tick_due(&runtime->tick_stats,
                              runtime->entry->job->tick_interval_ms,
                              runtime->entry->job->tick_deadline_ms,
                              SOLAR_OS_TICK_INTERVAL_DEFAULT_MS,
                              SOLAR_OS_TICK_DEADLINE_DEFAULT_MS,
                              now_ms)) {
            callback_job = runtime->entry->job;
            generation = runtime->generation;
            runtime->callback_refs++;
            runtime->callback_task = xTaskGetCurrentTaskHandle();
        }
        portEXIT_CRITICAL(&jobs_lock);
        if (callback_job == NULL) {
            continue;
        }

        started_us = solar_os_tick_begin();
        (void)job_event_callback(callback_job, ctx, &event);
        bool deadline_missed = false;
        bool complete_deferred_stop = false;
        const solar_os_job_t *deferred_job = NULL;
        uint32_t deferred_generation = 0;
        solar_os_tick_stats_t tick_stats = {0};
        portENTER_CRITICAL(&jobs_lock);
        if (runtime->callback_refs > 0) {
            runtime->callback_refs--;
        }
        if (runtime->callback_refs == 0) {
            runtime->callback_task = NULL;
            if (runtime->stop_after_callback &&
                runtime->lifecycle_busy &&
                runtime->state == SOLAR_OS_JOB_STOPPED) {
                runtime->stop_after_callback = false;
                deferred_job = runtime->entry != NULL ?
                    runtime->entry->job : NULL;
                deferred_generation = runtime->generation;
                complete_deferred_stop = true;
            }
        }
        if (runtime->generation == generation &&
            runtime->state == SOLAR_OS_JOB_RUNNING) {
            deadline_missed = solar_os_tick_end(&runtime->tick_stats, started_us);
            runtime->tick_count = runtime->tick_stats.dispatch_count;
            runtime->last_tick_ms = now_ms;
            tick_stats = runtime->tick_stats;
        }
        portEXIT_CRITICAL(&jobs_lock);
        if (complete_deferred_stop) {
            job_complete_stop(runtime, deferred_generation, deferred_job, ctx);
        }
        if (deadline_missed && solar_os_tick_should_log_miss(&tick_stats)) {
            SOLAR_OS_LOGW("solar_os_jobs",
                          "tick miss: %s %" PRIu32 "us>%" PRIu32 "ms n=%" PRIu32,
                          runtime->entry->name,
                          tick_stats.last_duration_us,
                          tick_stats.deadline_ms,
                          tick_stats.deadline_miss_count);
        }
    }
}

uint32_t solar_os_jobs_next_tick_wait_ms(uint32_t now_ms)
{
    uint32_t wait_ms = SOLAR_OS_TICK_INTERVAL_DEFAULT_MS;
    portENTER_CRITICAL(&jobs_lock);
    for (size_t i = 0; i < job_runtime_count; i++) {
        const solar_os_job_runtime_t *runtime = &job_runtimes[i];
        const solar_os_job_t *job = runtime->entry != NULL ? runtime->entry->job : NULL;
        if (runtime->state != SOLAR_OS_JOB_RUNNING || runtime->lifecycle_busy || !job_has_event(job)) continue;
        uint32_t remaining = solar_os_tick_wait_ms(&runtime->tick_stats,
            job->tick_interval_ms, SOLAR_OS_TICK_INTERVAL_DEFAULT_MS, now_ms);
        if (remaining < wait_ms) wait_ms = remaining;
    }
    portEXIT_CRITICAL(&jobs_lock);
    return wait_ms;
}

esp_err_t solar_os_jobs_owner_name(const char *name, char *owner, size_t owner_len)
{
    if (name == NULL || name[0] == '\0' || owner == NULL || owner_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const int written = snprintf(owner, owner_len, "job:%s", name);
    if (written < 0 || (size_t)written >= owner_len) {
        owner[0] = '\0';
        return ESP_ERR_INVALID_SIZE;
    }
    return ESP_OK;
}

static bool job_generation_matches(const solar_os_job_runtime_t *runtime, uint32_t generation)
{
    return runtime->generation == generation &&
        (runtime->state == SOLAR_OS_JOB_RUNNING || runtime->lifecycle_busy);
}

esp_err_t solar_os_jobs_check_generation(const char *name, uint32_t generation)
{
    if (!generation) return ESP_ERR_INVALID_ARG;
    const esp_err_t error = solar_os_jobs_init();
    if (error != ESP_OK) return error;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    const esp_err_t result = index < 0 ? ESP_ERR_NOT_FOUND :
        job_generation_matches(&job_runtimes[index], generation) ? ESP_OK : ESP_ERR_INVALID_STATE;
    portEXIT_CRITICAL(&jobs_lock);
    return result;
}

static esp_err_t job_note_resource(const char *name, uint32_t generation,
    solar_os_job_resource_type_t type, const char *resource, const char *detail)
{
    esp_err_t ret = solar_os_jobs_init();
    if (ret != ESP_OK) {
        return ret;
    }
    if (type == SOLAR_OS_JOB_RESOURCE_NONE ||
        resource == NULL ||
        resource[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    if (index < 0) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NOT_FOUND;
    }

    solar_os_job_runtime_t *runtime = &job_runtimes[index];
    if (generation && !job_generation_matches(runtime, generation)) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_INVALID_STATE;
    }
    for (size_t i = 0; i < runtime->resource_count; i++) {
        solar_os_job_resource_t *existing = &runtime->resources[i];
        if (existing->type == type && strcmp(existing->name, resource) == 0) {
            strlcpy(existing->detail,
                    detail != NULL ? detail : "",
                    sizeof(existing->detail));
            portEXIT_CRITICAL(&jobs_lock);
            return ESP_OK;
        }
    }

    if (runtime->resource_count >= SOLAR_OS_JOB_RESOURCE_MAX) {
        portEXIT_CRITICAL(&jobs_lock);
        return ESP_ERR_NO_MEM;
    }

    solar_os_job_resource_t *slot = &runtime->resources[runtime->resource_count++];
    memset(slot, 0, sizeof(*slot));
    slot->type = type;
    strlcpy(slot->name, resource, sizeof(slot->name));
    strlcpy(slot->detail, detail != NULL ? detail : "", sizeof(slot->detail));
    portEXIT_CRITICAL(&jobs_lock);
    return ESP_OK;
}

esp_err_t solar_os_jobs_note_resource(const char *name, solar_os_job_resource_type_t type,
    const char *resource, const char *detail)
{
    return job_note_resource(name, 0, type, resource, detail);
}

esp_err_t solar_os_jobs_note_run_resource(const char *name, uint32_t generation,
    solar_os_job_resource_type_t type, const char *resource, const char *detail)
{
    if (!generation || type <= SOLAR_OS_JOB_RESOURCE_NONE || type > SOLAR_OS_JOB_RESOURCE_CUSTOM)
        return ESP_ERR_INVALID_ARG;
    return job_note_resource(name, generation, type, resource, detail);
}

static esp_err_t job_clear_resources(const char *name, uint32_t generation)
{
    const esp_err_t error = solar_os_jobs_init();
    if (error != ESP_OK) return error;
    portENTER_CRITICAL(&jobs_lock);
    const int index = job_index_by_name(name);
    esp_err_t result = ESP_ERR_NOT_FOUND;
    if (index >= 0) {
        result = ESP_ERR_INVALID_STATE;
        if (!generation || job_generation_matches(&job_runtimes[index], generation)) {
            job_clear_resources_by_index((size_t)index);
            result = ESP_OK;
        }
    }
    portEXIT_CRITICAL(&jobs_lock);
    return result;
}

void solar_os_jobs_clear_resources(const char *name)
{
    (void)job_clear_resources(name, 0);
}

esp_err_t solar_os_jobs_clear_run_resources(const char *name, uint32_t generation)
{
    return generation ? job_clear_resources(name, generation) : ESP_ERR_INVALID_ARG;
}

esp_err_t solar_os_jobs_claim_port(const char *name,
                                   const char *port_name,
                                   solar_os_port_handle_t *handle)
{
    char owner[SOLAR_OS_JOB_OWNER_MAX];
    esp_err_t err = solar_os_jobs_owner_name(name, owner, sizeof(owner));
    if (err != ESP_OK) {
        return err;
    }

    err = solar_os_port_claim(port_name, owner, handle);
    if (err != ESP_OK) {
        return err;
    }

    (void)solar_os_jobs_note_resource(name, SOLAR_OS_JOB_RESOURCE_PORT, port_name, "rw");
    return ESP_OK;
}

const char *solar_os_job_state_name(solar_os_job_state_t state)
{
    switch (state) {
    case SOLAR_OS_JOB_STOPPED:
        return "stopped";
    case SOLAR_OS_JOB_WAITING:
        return "waiting";
    case SOLAR_OS_JOB_RUNNING:
        return "running";
    case SOLAR_OS_JOB_FAILED:
        return "failed";
    default:
        return "unknown";
    }
}

const char *solar_os_job_kind_name(solar_os_job_kind_t kind)
{
    switch (kind) {
    case SOLAR_OS_JOB_KIND_BACKGROUND:
        return "background";
    case SOLAR_OS_JOB_KIND_INTERACTIVE:
        return "interactive";
    default:
        return "unknown";
    }
}

const char *solar_os_job_resource_type_name(solar_os_job_resource_type_t type)
{
    switch (type) {
    case SOLAR_OS_JOB_RESOURCE_PORT:
        return "port";
    case SOLAR_OS_JOB_RESOURCE_FILE:
        return "file";
    case SOLAR_OS_JOB_RESOURCE_NET:
        return "net";
    case SOLAR_OS_JOB_RESOURCE_STREAM:
        return "stream";
    case SOLAR_OS_JOB_RESOURCE_CUSTOM:
        return "custom";
    case SOLAR_OS_JOB_RESOURCE_NONE:
    default:
        return "none";
    }
}

const char *solar_os_job_start_disposition_name(
    solar_os_job_start_disposition_t disposition)
{
    switch (disposition) {
    case SOLAR_OS_JOB_START_READY:
        return "ready";
    case SOLAR_OS_JOB_START_RUNNING:
        return "running";
    case SOLAR_OS_JOB_START_WAITING_MEMORY:
        return "waiting_for_memory";
    case SOLAR_OS_JOB_START_BLOCKED:
        return "blocked";
    default:
        return "unknown";
    }
}

const char *solar_os_job_start_reason_name(
    solar_os_job_start_reason_t reason)
{
    switch (reason) {
    case SOLAR_OS_JOB_START_REASON_NONE:
        return "none";
    case SOLAR_OS_JOB_START_REASON_ALREADY_RUNNING:
        return "already_running";
    case SOLAR_OS_JOB_START_REASON_WORKER_STACK_MEMORY:
        return "worker_stack_memory";
    case SOLAR_OS_JOB_START_REASON_LIFECYCLE_BUSY:
        return "lifecycle_busy";
    case SOLAR_OS_JOB_START_REASON_NOT_STARTABLE:
        return "not_startable";
    default:
        return "unknown";
    }
}
