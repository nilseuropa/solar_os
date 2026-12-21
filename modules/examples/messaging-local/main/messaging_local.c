/* Start at main() and discover() below to see how SolarOS finds this class.
 * The callbacks here manage instances. transport.c handles one message
 * at a time, driven by the worker in local_sync.c. */
#include <string.h>
#include "solar_os_native_library_abi.h"
#include "solar_os_native_thread_abi.h"
#include "messaging_local_api.h"
#include "transport.h"

const solar_os_native_messages_api_v1_t *messages;
const solar_os_native_contacts_api_v1_t *contacts;
static const solar_os_native_message_provider_api_v1_t *providers;
static const solar_os_native_thread_api_v1_t *threads;

/* SolarOS stores each instance's ID, name and class. These two bytes are
 * the complete provider-owned profile on disk. */
#define PROFILE_VERSION 1
typedef struct {
    uint8_t version;
    uint8_t enabled;
} profile_t;

/* The two slots are a choice for this example. Their addresses stay valid
 * from attach_instance through finish_retire. ID zero marks a free slot.
 * The mutex serializes registry callbacks and the worker's delivery pass. */
static local_instance_t instances[2];
static solar_os_native_handle_t registration;
static bool worker_running;
static void *mutex;

static local_instance_t *free_slot(void)
{
    if (!instances[0].id) return &instances[0];
    if (!instances[1].id) return &instances[1];
    return NULL;
}

static local_instance_t *peer_of(const local_instance_t *instance)
{
    return instance == &instances[0] ? &instances[1] : &instances[0];
}

/* "messages connect" enables one instance. "job start local-sync" starts
 * the shared worker. A connection needs both enabled instances and the job.
 * Update Contacts on these transitions to avoid writing on every poll. */
static void refresh_connections(void)
{
    for (size_t i = 0; i < 2; ++i) {
        local_instance_t *instance = &instances[i];
        if (!instance->id || instance->retiring) continue;

        local_instance_t *peer = peer_of(instance);
        bool active = worker_running && instance->enabled;
        bool paired = active && peer->enabled && !peer->retiring;
        int error = paired ? local_discover_peer(instance, peer) : 0;

        const char *detail = peer->name;
        if (!instance->enabled) detail = "Disabled";
        else if (!worker_running) detail = "Start " LOCAL_JOB_ID;
        else if (!paired) detail = "Waiting for peer";
        else if (error) detail = "Contact discovery failed";
        messages->provider_set_status(instance->id, active, paired && !error, error, detail);
    }
}

/* New and restored profiles take the same path. SolarOS passes the slot
 * pointer to instance callbacks such as set_enabled and query. */
static int attach(local_instance_t *slot, solar_os_messaging_provider_id_t id,
                  const char *name, profile_t profile)
{
    size_t length = strlen(name);
    if (profile.version != PROFILE_VERSION || profile.enabled > 1 || length >= sizeof(slot->name))
        return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    *slot = (local_instance_t){ .id = id, .enabled = profile.enabled };
    memcpy(slot->name, name, length + 1);
    int error = providers->attach_instance(registration, id, slot);
    if (error) *slot = (local_instance_t){0};
    return error;
}

static int create_local_instance(const char *name, bool enabled, solar_os_messaging_provider_id_t *id)
{
    if (strlen(name) > SOLAR_OS_CONTACT_NAME_MAX) return SOLAR_OS_NATIVE_ERROR_INVALID_SIZE;
    profile_t profile = { .version = PROFILE_VERSION, .enabled = enabled };

    threads->mutex_lock(mutex);
    local_instance_t *slot = free_slot();
    int error = SOLAR_OS_NATIVE_ERROR_NO_SPACE;
    if (slot) error = providers->create_instance(registration, name, &profile, sizeof(profile), id);
    if (!error) {
        /* Creation already saved the profile. Roll it back if attachment fails. */
        error = attach(slot, *id, name, profile);
        if (error) messages->provider_remove(*id);
        else refresh_connections();
    }
    threads->mutex_unlock(mutex);
    return error;
}

static int create_from_args(void *user, const char *name, int argc, const char *const *argv,
                            solar_os_messaging_provider_id_t *id)
{
    (void)user;
    (void)argv;
    /* "messages add local alice" supplies just the name. Start disabled. */
    if (argc) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    return create_local_instance(name, false, id);
}

static int set_enabled(void *context, bool enabled)
{
    local_instance_t *instance = context;
    profile_t profile = { .version = PROFILE_VERSION, .enabled = enabled };

    /* Publish the change only after the new setting is durable. */
    threads->mutex_lock(mutex);
    int error = 0;
    if (instance->enabled != enabled)
        error = providers->profile_write(registration, instance->id, &profile, sizeof(profile));
    if (!error) {
        instance->enabled = enabled;
        refresh_connections();
    }
    threads->mutex_unlock(mutex);
    return error;
}

/* Messages requests form zero for both Add (ID zero) and Edit. Returning
 * NOT_FOUND for later forms ends enumeration. The worker name lets the
 * Connections tab start the same job as the shell. */
static int settings_read(void *user, void *context, solar_os_messaging_provider_id_t id,
                         uint32_t form, solar_os_message_settings_v1_t *settings)
{
    (void)user;
    if (form) return SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    if (id && !context) return SOLAR_OS_NATIVE_ERROR_INVALID_STATE;
    local_instance_t *instance = context;
    threads->mutex_lock(mutex);
    bool enabled = instance && instance->enabled;
    threads->mutex_unlock(mutex);

    memcpy(settings->label, "Local", sizeof("Local"));
    memcpy(settings->worker, LOCAL_JOB_ID, sizeof(LOCAL_JOB_ID));
    settings->enabled = enabled;
    settings->fields[0] = (solar_os_message_setting_v1_t){
        .label = "Enabled (0 or 1)", .capacity = 2, .required = true,
    };
    settings->data.count = 1;
    settings->data.values[0][0] = enabled ? '1' : '0';
    settings->data.present[0] = true;
    return 0;
}

static int settings_write(void *user, void *context, solar_os_messaging_provider_id_t id,
                          uint32_t form, const char *name, const solar_os_message_setting_values_v1_t *data,
                          solar_os_messaging_provider_id_t *result)
{
    (void)user;
    if (form || data->count != 1) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    char value = data->values[0][0];
    if (value != '0' && value != '1') return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;

    /* Reuse the shell's creation and connection logic. */
    if (!id) return create_local_instance(name, value == '1', result);
    *result = id;
    return set_enabled(context, value == '1');
}

/* "messages query alice bob" resolves Bob in Alice's Contacts and returns
 * the conversation ID that "messages send" expects. */
static int query(void *context, const char *target, solar_os_conversation_id_t *id)
{
    if (!id) return SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT;
    local_instance_t *instance = context;
    threads->mutex_lock(mutex);
    local_instance_t *peer = peer_of(instance);
    int error = SOLAR_OS_NATIVE_ERROR_NOT_FOUND;
    if (peer->id && !peer->retiring && messages->provider_find(target) == peer->id) {
        solar_os_messaging_conversation_t thread;
        error = local_open_direct(instance, peer, &thread);
        if (!error) *id = thread.id;
    }
    threads->mutex_unlock(mutex);
    return error;
}

/* Removal and library detach use the same two callbacks. Taking the lock
 * waits for any current delivery. Keep the slot until SolarOS confirms
 * success so a failed removal can resume without losing the instance. */
static int prepare_retire(void *context)
{
    local_instance_t *instance = context;
    threads->mutex_lock(mutex);
    instance->retiring = true;
    threads->mutex_unlock(mutex);
    return 0;
}

static void finish_retire(void *context, bool retired)
{
    local_instance_t *instance = context;
    threads->mutex_lock(mutex);
    if (retired) *instance = (local_instance_t){0};
    else instance->retiring = false;
    refresh_connections();
    threads->mutex_unlock(mutex);
}

/* Discovery can run repeatedly. Only attach our own saved instances that
 * have no live slot yet. The enabled flag survives a reboot. */
static int restore(void)
{
    solar_os_messaging_provider_id_t id = 0;
    solar_os_messaging_provider_status_t status;
    while (messages->provider_next(&id, &status)) {
        if (!messages->provider_is_class(id, LOCAL_CLASS_NAME)) continue;
        if (id == instances[0].id || id == instances[1].id) continue;

        local_instance_t *slot = free_slot();
        if (!slot) return SOLAR_OS_NATIVE_ERROR_NO_SPACE;
        profile_t profile;
        int error = providers->profile_read(registration, id, &profile, sizeof(profile));
        if (!error) error = attach(slot, id, status.name, profile);
        if (error) return error;
    }
    return 0;
}

/* SolarOS calls discover with a temporary library lease. Registering the
 * class keeps the callbacks loaded until close_class. Discovery restores
 * saved instances without starting the transport. */
static int discover(solar_os_native_handle_t lease)
{
    const solar_os_native_message_class_v1_t type = {
        .name = LOCAL_CLASS_NAME,
        .library_lease = lease,
        .connection_oriented = true,
        .capabilities = SOLAR_OS_ENDPOINT_CAP_DIRECT,
        .operations = {
            .create = create_from_args,
            .connect = set_enabled,
            .direct_open = query,
            .settings_read = settings_read,
            .settings_write = settings_write,
            .prepare_retire = prepare_retire,
            .finish_retire = finish_retire,
        },
    };

    /* The UI and the job can race on first discovery, before a mutex exists. */
    static uint32_t discovering;
    if (threads->exchange_32(&discovering, 1)) return SOLAR_OS_NATIVE_ERROR_BUSY;
    int error = 0;
    if (!mutex && threads->mutex_create(&mutex, 0)) error = SOLAR_OS_NATIVE_ERROR_NO_MEMORY;
    if (!error) {
        threads->mutex_lock(mutex);
        if (!registration) error = providers->register_library_class(&type, &registration);
        if (!error) error = restore();
        threads->mutex_unlock(mutex);
    }
    threads->exchange_32(&discovering, 0);
    return error;
}

static void set_running(bool running)
{
    threads->mutex_lock(mutex);
    worker_running = running;
    refresh_connections();
    threads->mutex_unlock(mutex);
}

/* Give each direction one turn even when the other outbox stays busy. */
static void poll(solar_os_messaging_outbound_t *out)
{
    threads->mutex_lock(mutex);
    for (size_t i = 0; i < 2; ++i) {
        local_instance_t *sender = &instances[i];
        if (worker_running && sender->enabled && !sender->retiring)
            local_deliver(sender, peer_of(sender), out);
    }
    threads->mutex_unlock(mutex);
}

/* Detach releases the live slots through the retirement callbacks above.
 * The saved profiles remain available to the next discover call. */
static int shutdown(void)
{
    for (size_t i = 0; i < 2; ++i) {
        if (!instances[i].id) continue;
        int error = providers->detach_instance(registration, instances[i].id);
        if (error) return error;
    }
    if (registration) {
        int error = providers->close_class(registration);
        if (error) return error;
        registration = 0;
    }
    if (mutex && threads->mutex_destroy(mutex)) return SOLAR_OS_NATIVE_ERROR_BUSY;
    mutex = NULL;
    return 0;
}

/* The loader calls main to register a library descriptor. The service
 * names, ABI versions and required table sizes match module.toml.
 * Resource allocation and transport startup belong to later callbacks. */
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    const solar_os_native_library_host_api_v1_t *host = solar_os_native_library_host_v1();
    if (!host || host->abi_version != SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI ||
        host->struct_size < sizeof(*host) || !host->register_library || !host->get_service)
        return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;

    messages = host->get_service("messages", 1, sizeof(*messages));
    providers = host->get_service("messages.provider", 1, sizeof(*providers));
    contacts = host->get_service("contacts", 1, sizeof(*contacts));
    threads = host->get_service("thread", 1, sizeof(*threads));
    if (!messages || !providers || !contacts || !threads) return SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED;

    static const local_api_v1_t api = {
        .discovery = {
            .abi_version = SOLAR_OS_NATIVE_MESSAGE_PROVIDER_DISCOVERY_ABI,
            .struct_size = sizeof(api),
            .discover = discover,
        },
        .set_running = set_running,
        .poll = poll,
    };
    static const solar_os_native_library_descriptor_v1_t library = {
        .abi_version = SOLAR_OS_NATIVE_LIBRARY_LIFECYCLE_ABI,
        .struct_size = sizeof(library),
        .id = LOCAL_LIBRARY_ID,
        .summary = "Local direct messaging provider",
        .api = (const solar_os_native_library_api_header_v1_t *)&api,
        .shutdown = shutdown,
    };
    return host->register_library(&library);
}
