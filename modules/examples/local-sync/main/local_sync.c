/* "job start local-sync" starts one worker for both local instances.
 * The job keeps the library loaded while the worker calls its API. */
#include <stdatomic.h>
#include "solar_os_native_job_abi.h"
#include "solar_os_native_library_abi.h"
#include "solar_os_native_thread_abi.h"
#include "solar_os_native_time_abi.h"
#include "messaging_local_api.h"

#define WORKER_STACK_BYTES 8192
#define POLL_INTERVAL_MS   250

static const solar_os_native_library_service_api_v1_t *libraries;
static const solar_os_native_thread_api_v1_t *threads;
static const solar_os_native_time_api_v1_t *clock_api;

static const local_api_v1_t *local;
static solar_os_native_handle_t lease;
static void *worker;
static atomic_bool stopping;

/* History and Inbox can write to storage. Run them outside the UI tick. */
static void run(void *arg)
{
    (void)arg;
    /* Only this worker uses the buffer. Reuse it for both directions and
     * keep the 4 KiB message body off the worker's stack. */
    static solar_os_messaging_outbound_t out;

    local->set_running(true);
    while (!atomic_load(&stopping)) {
        local->poll(&out);
        clock_api->sleep_ms(POLL_INTERVAL_MS);
    }
    local->set_running(false);
}

static void stop(void)
{
    /* Join before releasing the lease. The worker makes one last call to
     * set_running(false) to update the Connections tab. */
    if (worker) {
        atomic_store(&stopping, true);
        threads->worker_join(worker);
        worker = NULL;
    }
    local = NULL;
    if (lease) libraries->release(lease);
    lease = 0;
}

static int start(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    /* Request the full local_api_v1_t defined in messaging_local_api.h. A library with
     * only the standard discovery table cannot run this job. */
    const void *api = NULL;
    int error = libraries->acquire(LOCAL_LIBRARY_ID, SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
                                   sizeof(*local), &lease, &api);
    if (error) return error;
    local = api;

    /* After reboot this job may run before anyone opens Messages. */
    error = local->discovery.discover(lease);
    atomic_store(&stopping, false);
    if (!error && threads->worker_start(&worker, run, NULL, WORKER_STACK_BYTES, 0))
        error = SOLAR_OS_NATIVE_ERROR_FAILED;
    if (error) stop();
    return error;
}

/* This is the job's own ELF entry point. Register the callbacks now and
 * wait for SolarOS to call start before acquiring the library. */
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const solar_os_native_job_host_api_v1_t *host = solar_os_native_job_host_v1();
    if (!host || host->abi_version != SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI ||
        host->struct_size < sizeof(*host) || !host->register_job || !host->get_service)
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;

    libraries = host->get_service("library", 1, sizeof(*libraries));
    threads = host->get_service("thread", 1, sizeof(*threads));
    clock_api = host->get_service("time", 1, sizeof(*clock_api));
    if (!libraries || !threads || !clock_api) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;

    static const solar_os_native_job_descriptor_v1_t job = {
        .abi_version = SOLAR_OS_NATIVE_JOB_LIFECYCLE_ABI,
        .struct_size = sizeof(job),
        .id = LOCAL_JOB_ID,
        .summary = "Deliver local direct messages",
        .start = start,
        .stop = stop,
    };
    return host->register_job(&job);
}
