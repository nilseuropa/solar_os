#include "solar_os_robot.h"
#include <string.h>
#include <stdio.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "solar_os_native.h"
#include "solar_os_memory.h"
#include "solar_os_stream.h"
#include "solar_os_parameters.h"
#include "esp_timer.h"
#include <math.h>

typedef struct {
    uint32_t lease, joint;
    const solar_os_robot_api_v3_t *api;
    char name[SOLAR_OS_ROBOT_JOINT_NAME_MAX], owner[16];
    bool model_owned, closing, command_registered, position_registered;
    uint8_t kind;
    struct {
        solar_os_robot_joint_config_v3_t config;
        bool accepting, writer, pending;
        float target;
        uint64_t received_us;
    } command;
    struct {
        bool accepting, velocity_valid;
        float value, velocity;
        uint64_t sample_us, valid_until_us;
    } position;
} entry_t;
static EXT_RAM_BSS_ATTR entry_t entries[SOLAR_OS_ROBOT_JOINT_MAX];
static struct { uint32_t lease, id; const solar_os_robot_api_v3_t *api; bool started; } model;
static StaticSemaphore_t storage;
static SemaphoreHandle_t mutex;
static portMUX_TYPE init_lock = portMUX_INITIALIZER_UNLOCKED;
static void lock(void)
{
    portENTER_CRITICAL(&init_lock);
    if (!mutex) mutex = xSemaphoreCreateMutexStatic(&storage);
    portEXIT_CRITICAL(&init_lock);
    xSemaphoreTake(mutex, portMAX_DELAY);
}
static entry_t *find(const char *name)
{ for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; i++) if (entries[i].lease && name && !strcmp(entries[i].name, name)) return &entries[i]; return NULL; }
static esp_err_t result(int e)
{
    switch (e) {
    case SOLAR_OS_NATIVE_OK: return ESP_OK;
    case SOLAR_OS_NATIVE_ERROR_INVALID_ARGUMENT: return ESP_ERR_INVALID_ARG;
    case SOLAR_OS_NATIVE_ERROR_INVALID_STATE: return ESP_ERR_INVALID_STATE;
    case SOLAR_OS_NATIVE_ERROR_NOT_FOUND: return ESP_ERR_NOT_FOUND;
    case SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case SOLAR_OS_NATIVE_ERROR_NO_MEMORY: return ESP_ERR_NO_MEM;
    case SOLAR_OS_NATIVE_ERROR_TIMEOUT: return ESP_ERR_TIMEOUT;
    case SOLAR_OS_NATIVE_ERROR_INVALID_SIZE: return ESP_ERR_INVALID_SIZE;
    default: return ESP_FAIL;
    }
}

#include "solar_os_robot_diff_drive.inc"

static portMUX_TYPE joint_command_lock = portMUX_INITIALIZER_UNLOCKED;

static void joint_command_accept(entry_t *entry, bool accepting)
{
    portENTER_CRITICAL(&joint_command_lock);
    entry->command.accepting = accepting;
    if (!accepting) entry->command.pending = false;
    portEXIT_CRITICAL(&joint_command_lock);
}

static bool joint_command_take(void *user, float *target, uint64_t *received_us)
{
    entry_t *entry = user;
    portENTER_CRITICAL(&joint_command_lock);
    const bool pending = entry->command.pending;
    if (pending) {
        *target = entry->command.target;
        *received_us = entry->command.received_us;
        entry->command.pending = false;
    }
    portEXIT_CRITICAL(&joint_command_lock);
    return pending;
}

static esp_err_t joint_command_available(const entry_t *entry)
{
    if (!entry || !entry->joint) return ESP_ERR_NOT_FOUND;
    if (entry->closing || (entry->model_owned && !model.started)) return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

static void joint_command_stream_id(const entry_t *entry, char *id, size_t bytes)
{
    snprintf(id, bytes, "robot.joint.%s.command", entry->name);
}

/* Controller outputs can call these while holding the controller mutex.
 * The mailbox critical section never acquires the frontend or library mutex. */
static esp_err_t joint_command_stream_open(void *user, const char *owner,
    const solar_os_stream_open_options_t *options, solar_os_stream_handle_t *handle)
{
    (void)owner; (void)options; (void)handle;
    entry_t *entry = user;
    portENTER_CRITICAL(&joint_command_lock);
    const bool available = entry->command.accepting && !entry->command.writer;
    if (available) entry->command.writer = true;
    portEXIT_CRITICAL(&joint_command_lock);
    return available ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static void joint_command_stream_close(void *user, solar_os_stream_handle_t *handle)
{
    (void)handle;
    entry_t *entry = user;
    portENTER_CRITICAL(&joint_command_lock);
    entry->command.writer = false;
    portEXIT_CRITICAL(&joint_command_lock);
}

static esp_err_t joint_command_stream_write(void *user, solar_os_stream_handle_t *handle,
    const void *data, size_t bytes, uint32_t timeout_ms, size_t *written)
{
    (void)handle; (void)timeout_ms;
    *written = 0;
    float target;
    if (!data || bytes != sizeof(target)) return ESP_ERR_INVALID_ARG;
    memcpy(&target, data, sizeof(target));

    entry_t *entry = user;
    portENTER_CRITICAL(&joint_command_lock);
    esp_err_t err = ESP_OK;
    if (!entry->command.accepting) err = ESP_ERR_NOT_FOUND;
    else if (!entry->command.writer) err = ESP_ERR_INVALID_STATE;
    else if (!solar_os_robot_joint_target_valid(&entry->command.config, target)) err = ESP_ERR_INVALID_ARG;
    else {
        entry->command.target = target;
        entry->command.received_us = (uint64_t)esp_timer_get_time();
        entry->command.pending = true;
        *written = bytes;
    }
    portEXIT_CRITICAL(&joint_command_lock);
    return err;
}

static void refresh_joint_command_config(entry_t *entry)
{
    solar_os_robot_joint_info_v3_t status;
    if (entry->api->status(entry->joint, &status) != SOLAR_OS_NATIVE_OK) return;
    portENTER_CRITICAL(&joint_command_lock);
    entry->command.config = status.config;
    entry->command.pending = false;
    portEXIT_CRITICAL(&joint_command_lock);
}

static esp_err_t publish_joint_command_stream(entry_t *entry)
{
    if (entry->api->struct_size < SOLAR_OS_ROBOT_JOINT_COMMAND_API_SIZE || !entry->api->joint_command_input) return ESP_OK;
    esp_err_t err = result(entry->api->joint_command_input(entry->joint, joint_command_take, entry));
    if (err != ESP_OK) return err;
    refresh_joint_command_config(entry);
    solar_os_stream_driver_t driver = {
        .info = {
            .provider = "robot", .format = "f32",
            .type = SOLAR_OS_STREAM_TYPE_SCALAR, .direction = SOLAR_OS_STREAM_DIRECTION_SINK,
            .sharing = SOLAR_OS_STREAM_SHARING_EXCLUSIVE,
        },
        .open = joint_command_stream_open, .close = joint_command_stream_close,
        .write = joint_command_stream_write, .user = entry,
    };
    const bool servo = entry->kind == SOLAR_OS_ROBOT_SERVO_POSITION;
    if (entry->model_owned) {
        const solar_os_robot_joint_config_v3_t *c = &entry->command.config;
        driver.info.has_scalar_range = true;
        driver.info.scalar_minimum = servo ? c->position_min : -c->velocity_limit;
        driver.info.scalar_maximum = servo ? c->position_max : c->velocity_limit;
    }
    joint_command_stream_id(entry, driver.info.id, sizeof(driver.info.id));
    strlcpy(driver.info.device, entry->name, sizeof(driver.info.device));
    strlcpy(driver.info.unit, servo ? "rad" : "rad/s", sizeof(driver.info.unit));
    strlcpy(driver.info.summary, servo ? "robot joint position target" : "robot joint velocity target",
        sizeof(driver.info.summary));
    err = solar_os_stream_register(&driver);
    if (err == ESP_OK) entry->command_registered = true;
    return err;
}

/* Cache positions from the library worker. Readers can run under controller
 * locks, so they must never acquire the frontend or library mutex. */
static portMUX_TYPE joint_position_lock = portMUX_INITIALIZER_UNLOCKED;

static void joint_position_publish(void *user, float value, float velocity, bool velocity_valid,
                                   uint64_t sample_us, uint64_t valid_until_us)
{
    entry_t *entry = user;
    portENTER_CRITICAL(&joint_position_lock);
    entry->position.value = value;
    entry->position.velocity = velocity;
    entry->position.velocity_valid = velocity_valid;
    entry->position.sample_us = sample_us;
    entry->position.valid_until_us = valid_until_us;
    portEXIT_CRITICAL(&joint_position_lock);
}

static EXT_RAM_BSS_ATTR solar_os_stream_record_schema_t joint_state_schema;
static entry_t *joint_state_entries[SOLAR_OS_STREAM_RECORD_FIELDS_MAX];
static bool joint_state_velocity[SOLAR_OS_STREAM_RECORD_FIELDS_MAX];
static bool joint_state_registered, joint_state_accepting;

static esp_err_t joint_state_read(void *user,const solar_os_stream_read_options_t *options,solar_os_stream_record_t *record)
{
    (void)user;(void)options;
    portENTER_CRITICAL(&joint_position_lock);
    if(!joint_state_accepting) { portEXIT_CRITICAL(&joint_position_lock);return ESP_ERR_TIMEOUT; }
    uint64_t now=(uint64_t)esp_timer_get_time();
    record->timestamp_us=now;
    for(unsigned i=0;i<joint_state_schema.count;++i) {
        const entry_t *entry=joint_state_entries[i];
        if(!entry->position.accepting || entry->position.sample_us>now || now>=entry->position.valid_until_us ||
           (joint_state_velocity[i] && !entry->position.velocity_valid)) continue;
        record->valid|=1u<<i;
        record->values[i].real=joint_state_velocity[i]?entry->position.velocity:entry->position.value;
    }
    portEXIT_CRITICAL(&joint_position_lock);return ESP_OK;
}

static esp_err_t publish_joint_state_record(void)
{
    memset(&joint_state_schema,0,sizeof(joint_state_schema));
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) {
        entry_t *entry=&entries[i];
        if(!entry->model_owned || !entry->position_registered) continue;
        unsigned count=entry->kind==SOLAR_OS_ROBOT_SERVO_POSITION?1:2;
        for(unsigned j=0;j<count;++j) {
            unsigned index=joint_state_schema.count++;
            solar_os_stream_record_field_t *field=&joint_state_schema.fields[index];
            snprintf(field->name,sizeof(field->name),"%s.%s",entry->name,j?"velocity":"position");
            strlcpy(field->unit,j?"rad/s":"rad",sizeof(field->unit));field->type='f';
            joint_state_entries[index]=entry;joint_state_velocity[index]=j!=0;
        }
    }
    if(!joint_state_schema.count)return ESP_OK;
    const solar_os_stream_driver_t driver={.info={.id="robot.joints",.provider="robot",.format="record-v1",
        .summary="joint positions and measured velocities",.type=SOLAR_OS_STREAM_TYPE_RECORD,
        .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE,.sharing=SOLAR_OS_STREAM_SHARING_SHARED},
        .record_schema=&joint_state_schema,.read_record=joint_state_read};
    esp_err_t e=solar_os_stream_register(&driver);if(e==ESP_OK)joint_state_registered=true;return e;
}

static void joint_position_accept(entry_t *entry, bool accepting)
{
    portENTER_CRITICAL(&joint_position_lock);
    entry->position.accepting = accepting;
    portEXIT_CRITICAL(&joint_position_lock);
}

static esp_err_t joint_position_sample(void *user, const solar_os_stream_read_options_t *options,
    solar_os_stream_scalar_sample_t *sample)
{
    (void)options;
    entry_t *entry = user;
    portENTER_CRITICAL(&joint_position_lock);
    const uint64_t now = (uint64_t)esp_timer_get_time();
    const bool valid = entry->position.accepting && entry->position.sample_us <= now &&
        now < entry->position.valid_until_us;
    if (valid) *sample = (solar_os_stream_scalar_sample_t){
        .value = entry->position.value, .uptime_ms = entry->position.sample_us / 1000};
    portEXIT_CRITICAL(&joint_position_lock);
    return valid ? ESP_OK : ESP_ERR_TIMEOUT;
}

static void joint_position_stream_id(const entry_t *entry, char *id, size_t bytes)
{
    snprintf(id, bytes, "robot.joint.%s.position", entry->name);
}

static esp_err_t publish_joint_position_stream(entry_t *entry)
{
    if (entry->api->struct_size < sizeof(*entry->api) || !entry->api->joint_state_output) return ESP_OK;
    esp_err_t err = result(entry->api->joint_state_output(entry->joint, joint_position_publish, entry));
    if (err != ESP_OK) return err;
    solar_os_stream_driver_t driver = {
        .info = {
            .provider = "robot", .type = SOLAR_OS_STREAM_TYPE_SCALAR,
            .direction = SOLAR_OS_STREAM_DIRECTION_SOURCE,
            .sharing = SOLAR_OS_STREAM_SHARING_SHARED, .format = "f32", .unit = "rad",
        },
        .read_scalar_sample = joint_position_sample, .observe_scalar_sample = joint_position_sample,
        .user = entry,
    };
    joint_position_stream_id(entry, driver.info.id, sizeof(driver.info.id));
    strlcpy(driver.info.device, entry->name, sizeof(driver.info.device));
    strlcpy(driver.info.summary, entry->kind == SOLAR_OS_ROBOT_SERVO_POSITION ?
        "commanded model joint position; no measured feedback" : "measured model joint position",
        sizeof(driver.info.summary));
    err = solar_os_stream_register(&driver);
    if (err == ESP_OK) entry->position_registered = true;
    return err;
}

static esp_err_t close_entry(entry_t *entry)
{
    entry->closing = true;
    joint_command_accept(entry, false);
    joint_position_accept(entry, false);
    esp_err_t err = entry->joint ? result(entry->api->close(entry->joint)) : ESP_OK;
    if (err != ESP_OK) return err;
    entry->joint = 0;

    /* Stop hardware even if an open stream handle delays endpoint removal. */
    if (entry->position_registered) {
        char id[SOLAR_OS_STREAM_ID_MAX];
        joint_position_stream_id(entry, id, sizeof(id));
        err = solar_os_stream_unregister(id);
        if (err != ESP_OK) return err;
        entry->position_registered = false;
    }
    if (entry->command_registered) {
        char id[SOLAR_OS_STREAM_ID_MAX];
        joint_command_stream_id(entry, id, sizeof(id));
        err = solar_os_stream_unregister(id);
        if (err != ESP_OK) return err;
        entry->command_registered = false;
    }
    err = result(solar_os_native_library_release(entry->lease));
    if (err == ESP_OK) memset(entry, 0, sizeof(*entry));
    return err;
}

static bool model_controllers(void)
{
    if(drive_front.id || joint_state_registered) return true;
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(entries[i].model_owned) return true;
    return false;
}

esp_err_t solar_os_robot_joint_create(const char *name, uint32_t kind, const char *owner)
{
    if (!name || !*name || strlen(name) >= SOLAR_OS_ROBOT_JOINT_NAME_MAX || !owner || !*owner || strlen(owner) >= 16) return ESP_ERR_INVALID_ARG;
    lock();
    if (find(name)) { xSemaphoreGive(mutex); return ESP_ERR_INVALID_STATE; }
    entry_t *entry = NULL;
    for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; i++) if (!entries[i].lease) { entry = &entries[i]; break; }
    if (!entry) { xSemaphoreGive(mutex); return ESP_ERR_NO_MEM; }
    const void *table = NULL;
    uint32_t lease = 0, joint = 0;
    esp_err_t err = result(solar_os_native_library_acquire(SOLAR_OS_ROBOT_LIBRARY, SOLAR_OS_ROBOT_ABI,
        SOLAR_OS_ROBOT_JOINT_API_SIZE, &lease, &table));
    const solar_os_robot_api_v3_t *api = table;
    if (err == ESP_OK) err = result(api->create(name, kind, &joint));
    if (err == ESP_OK) {
        *entry = (entry_t){.lease = lease, .joint = joint, .api = api, .kind = kind};
        strlcpy(entry->name, name, sizeof(entry->name)); strlcpy(entry->owner, owner, sizeof(entry->owner));
        err = publish_joint_command_stream(entry);
        if (err != ESP_OK) {
            esp_err_t cleanup = close_entry(entry);
            if (cleanup != ESP_OK) err = cleanup;
        } else if (entry->command_registered) joint_command_accept(entry, true);
    } else if (lease) (void)solar_os_native_library_release(lease);
    xSemaphoreGive(mutex); return err;
}

esp_err_t solar_os_robot_joint_configure(const char *name, const char *key, float value)
{
    lock(); entry_t *e = find(name);
    esp_err_t err = e ? e->model_owned ? ESP_ERR_INVALID_STATE : result(e->api->configure(e->joint, key, value)) : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK && e->command_registered) refresh_joint_command_config(e);
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_bind_motor(const char *name, const char *motor, const char *encoder)
{
    lock(); entry_t *e = find(name);
    esp_err_t err = e ? e->model_owned ? ESP_ERR_INVALID_STATE : result(e->api->bind_motor(e->joint, motor, encoder)) : ESP_ERR_NOT_FOUND;
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_bind_servo(const char *name, const solar_os_native_servo_config_v1_t *config)
{
    lock(); entry_t *e = find(name);
    esp_err_t err = e ? e->model_owned ? ESP_ERR_INVALID_STATE : result(e->api->bind_servo(e->joint, config)) : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK && e->command_registered) refresh_joint_command_config(e);
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_command(const char *name, float value)
{
    lock(); entry_t *e = find(name);
    esp_err_t err = joint_command_available(e);
    if (err == ESP_OK && e->command_registered) {
        portENTER_CRITICAL(&joint_command_lock);
        if (e->command.writer) err = ESP_ERR_INVALID_STATE;
        else if (!solar_os_robot_joint_target_valid(&e->command.config, value)) err = ESP_ERR_INVALID_ARG;
        else {
            e->command.accepting = false;
            e->command.pending = false;
        }
        portEXIT_CRITICAL(&joint_command_lock);
        if (err == ESP_OK) {
            err = result(e->api->command(e->joint, value));
            joint_command_accept(e, true);
        }
    } else if (err == ESP_OK) err = result(e->api->command(e->joint, value));
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_close(const char *name)
{
    lock(); entry_t *e = find(name); esp_err_t err = e ? e->model_owned ? ESP_ERR_INVALID_STATE : close_entry(e) : ESP_ERR_NOT_FOUND;
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_enable(const char *name)
{
    lock(); entry_t *e = find(name); esp_err_t err = e ? e->model_owned ? ESP_ERR_INVALID_STATE : result(e->api->enable(e->joint)) : ESP_ERR_NOT_FOUND;
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_disable(const char *name)
{
    lock(); entry_t *e = find(name);
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (e && e->joint && !e->closing) {
        joint_command_accept(e, false);
        err = result(e->api->disable(e->joint));
        if (err == ESP_OK && e->command_registered) joint_command_accept(e, true);
    }
    xSemaphoreGive(mutex); return err;
}
esp_err_t solar_os_robot_joint_status(const char *name, solar_os_robot_joint_info_v3_t *info)
{
    if (!info) return ESP_ERR_INVALID_ARG;
    lock(); entry_t *e = find(name); esp_err_t err = e ? result(e->api->status(e->joint, info)) : ESP_ERR_NOT_FOUND;
    xSemaphoreGive(mutex); return err;
}
size_t solar_os_robot_joint_count(void)
{
    lock(); size_t count = 0; for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; i++) count += entries[i].lease != 0;
    xSemaphoreGive(mutex); return count;
}
bool solar_os_robot_joint_get_info(size_t index, solar_os_robot_joint_info_v3_t *info)
{
    if (!info) return false;
    lock(); bool found = false;
    for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; i++) if (entries[i].lease && index-- == 0) {
        found = entries[i].api->status(entries[i].joint, info) == SOLAR_OS_NATIVE_OK; break;
    }
    xSemaphoreGive(mutex); return found;
}
esp_err_t solar_os_robot_release_owner(const char *owner)
{
    if (!owner) return ESP_ERR_INVALID_ARG;
    lock(); esp_err_t err = ESP_OK;
    for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; i++) if (entries[i].lease && !entries[i].model_owned && !strcmp(entries[i].owner, owner)) {
        esp_err_t one = close_entry(&entries[i]); if (err == ESP_OK) err = one;
    }
    xSemaphoreGive(mutex); return err;
}

esp_err_t solar_os_robot_model_load_xml(const char *xml, size_t bytes, char *error, size_t error_bytes)
{
    if (error && error_bytes) *error = 0;
    if (!xml || !bytes || bytes > SOLAR_OS_ROBOT_MODEL_XML_MAX) return ESP_ERR_INVALID_ARG;
    lock();
    if(model.started || model_controllers()) {
        if(error && error_bytes) strlcpy(error,"Run robot stop before replacing the model",error_bytes);
        xSemaphoreGive(mutex); return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    if (!model.lease) {
        const void *table = NULL;
        err = result(solar_os_native_library_acquire(SOLAR_OS_ROBOT_LIBRARY, SOLAR_OS_ROBOT_ABI,
            offsetof(solar_os_robot_api_v3_t, model_device), &model.lease, &table));
        if (err == ESP_OK) model.api = table;
    }
    uint32_t next = 0;
    if (err == ESP_OK) err = result(model.api->model_load(xml, bytes, &next, error, error_bytes));
    if (err == ESP_OK && model.id) {
        err = result(model.api->model_close(model.id));
        if (err != ESP_OK) (void)model.api->model_close(next);
    }
    if (err == ESP_OK) model.id = next;
    if (err != ESP_OK && model.lease && !model.id) {
        /* Retain a failed release for explicit unload/retry. */
        if (solar_os_native_library_release(model.lease) == SOLAR_OS_NATIVE_OK) memset(&model, 0, sizeof(model));
    }
    xSemaphoreGive(mutex); return err;
}

esp_err_t solar_os_robot_model_load_file(const char *path, char *error, size_t error_bytes)
{
    if (error && error_bytes) *error = 0;
    if (!path || !*path) return ESP_ERR_INVALID_ARG;
    FILE *file = fopen(path, "rb");
    if (!file) return ESP_ERR_NOT_FOUND;
    esp_err_t err = ESP_FAIL;
    char *xml = NULL;
    if (fseek(file, 0, SEEK_END)) goto done;
    long length = ftell(file);
    if (length <= 0 || (unsigned long)length > SOLAR_OS_ROBOT_MODEL_XML_MAX) { err = ESP_ERR_INVALID_SIZE; goto done; }
    if (fseek(file, 0, SEEK_SET)) goto done;
    xml = solar_os_memory_alloc((size_t)length, SOLAR_OS_MEMORY_EXTERNAL_REQUIRED, "robot.urdf");
    if (!xml) { err = ESP_ERR_NO_MEM; goto done; }
    if (fread(xml, 1, (size_t)length, file) != (size_t)length || ferror(file)) goto done;
    /* Reject growth during the read rather than parsing a truncated prefix. */
    if (fgetc(file) != EOF || ferror(file)) goto done;
    err = solar_os_robot_model_load_xml(xml, (size_t)length, error, error_bytes);
done:
    solar_os_memory_free(xml);
    fclose(file);
    return err;
}

esp_err_t solar_os_robot_model_unload(void)
{
    lock();
    if(model.started || model_controllers()) { xSemaphoreGive(mutex); return ESP_ERR_INVALID_STATE; }
    esp_err_t err = model.id ? result(model.api->model_close(model.id)) : ESP_OK;
    if (err == ESP_OK) {
        model.id = 0;
        if (model.lease) err = result(solar_os_native_library_release(model.lease));
        if (err == ESP_OK) memset(&model, 0, sizeof(model));
    }
    xSemaphoreGive(mutex); return err;
}

/* Serialized by the frontend mutex. Never discard a failed close or lease
 * release: retaining the entry pins the model until robot stop can retry. */
static esp_err_t stop_model_controllers(void)
{
    model.started=false;
    drive_front_accept(false);
    portENTER_CRITICAL(&joint_position_lock);joint_state_accepting=false;portEXIT_CRITICAL(&joint_position_lock);
    for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; ++i)
        if (entries[i].model_owned) {
            joint_command_accept(&entries[i], false);
            joint_position_accept(&entries[i], false);
        }
    if(drive_front.id) (void)model.api->diff_drive_disable(drive_front.id);
    esp_err_t err=ESP_OK;
    if(joint_state_registered) {
        err=solar_os_stream_unregister("robot.joints");if(err==ESP_OK)joint_state_registered=false;
    }
    for(unsigned i=SOLAR_OS_ROBOT_JOINT_MAX;i>0;--i) if(entries[i-1].model_owned) {
        esp_err_t one=close_entry(&entries[i-1]);
        if(err==ESP_OK) err=one;
    }
    if(drive_front.id) {
        esp_err_t one=drive_front_unpublish();if(err==ESP_OK)err=one;
        if(err==ESP_OK) {
            err=result(model.api->diff_drive_close(drive_front.id));
            if(err==ESP_OK)memset(&drive_front,0,sizeof(drive_front));
        }
    }
    return err;
}

esp_err_t solar_os_robot_start(void)
{
    lock();
    if(!model.id) { xSemaphoreGive(mutex); return ESP_ERR_NOT_FOUND; }
    if(model.started || model_controllers()) { xSemaphoreGive(mutex); return ESP_ERR_INVALID_STATE; }
    solar_os_robot_joint_config_v3_t config;
    unsigned count=0, free_entries=0;
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) free_entries+=!entries[i].lease;
    esp_err_t err=ESP_OK;
    /* Check all names and capacity before allocating any controller. */
    for(;count<SOLAR_OS_ROBOT_JOINT_MAX;++count) {
        err=result(model.api->model_binding(model.id,count,&config));
        if(err==ESP_ERR_NOT_FOUND) { err=ESP_OK; break; }
        if(err!=ESP_OK) break;
        if(find(config.name)) { err=ESP_ERR_INVALID_STATE; break; }
    }
    if(err==ESP_OK && !count) err=ESP_ERR_NOT_FOUND;
    if(err==ESP_OK && count>free_entries) err=ESP_ERR_NO_MEM;
    for(unsigned i=0;err==ESP_OK && i<count;++i) {
        entry_t *e=NULL;
        for(unsigned j=0;j<SOLAR_OS_ROBOT_JOINT_MAX;++j) if(!entries[j].lease) { e=&entries[j]; break; }
        const void *table=NULL;
        uint32_t lease=0;
        err=result(solar_os_native_library_acquire(SOLAR_OS_ROBOT_LIBRARY,SOLAR_OS_ROBOT_ABI,
            SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE,&lease,&table));
        if(err!=ESP_OK) break;
        *e=(entry_t){.lease=lease,.api=table,.model_owned=true};
        err=result(model.api->model_binding(model.id,i,&config));
        if(err==ESP_OK) {
            strlcpy(e->name,config.name,sizeof(e->name)); strlcpy(e->owner,"robot",sizeof(e->owner));
            e->kind=config.kind;
            err=result(e->api->model_create_joint(model.id,i,&e->joint));
        }
    }
    /* Configure every binding before enabling any. Outputs wait for commands. */
    for(unsigned i=0;err==ESP_OK && i<SOLAR_OS_ROBOT_JOINT_MAX;++i)
        if(entries[i].model_owned) err=result(entries[i].api->enable(entries[i].joint));
    if(err==ESP_OK)err=drive_front_start();
    for (unsigned i = 0; err == ESP_OK && i < SOLAR_OS_ROBOT_JOINT_MAX; ++i) {
        entry_t *entry = &entries[i];
        if (!entry->model_owned) continue;
        err = publish_joint_position_stream(entry);
        if (err != ESP_OK) break;
        if (drive_front.id && (!strcmp(entry->name, drive_front.config.left_joint) ||
                              !strcmp(entry->name, drive_front.config.right_joint))) continue;
        err = publish_joint_command_stream(entry);
    }
    if(err==ESP_OK)err=publish_joint_state_record();
    if(err==ESP_OK) {
        model.started=true;
        drive_front_accept(true);
        for (unsigned i = 0; i < SOLAR_OS_ROBOT_JOINT_MAX; ++i) {
            if (entries[i].model_owned && entries[i].command_registered) joint_command_accept(&entries[i], true);
            if (entries[i].model_owned && entries[i].position_registered) joint_position_accept(&entries[i], true);
        }
        portENTER_CRITICAL(&joint_position_lock);joint_state_accepting=joint_state_registered;portEXIT_CRITICAL(&joint_position_lock);
    }
    else {
        esp_err_t cleanup_error=stop_model_controllers();
        if(cleanup_error!=ESP_OK) err=cleanup_error;
    }
    xSemaphoreGive(mutex); return err;
}

esp_err_t solar_os_robot_stop(void)
{
    lock();
    esp_err_t err=stop_model_controllers();
    xSemaphoreGive(mutex); return err;
}

#define MODEL_FRONTEND(expression) do { \
    lock(); esp_err_t err = model.id ? result(expression) : ESP_ERR_NOT_FOUND; \
    xSemaphoreGive(mutex); return err; \
} while (0)
esp_err_t solar_os_robot_model_get_info(solar_os_robot_model_info_t *out)
{ MODEL_FRONTEND(model.api->model_info(model.id, out)); }
esp_err_t solar_os_robot_model_get_link(uint32_t index, char *out, size_t bytes)
{ MODEL_FRONTEND(model.api->model_link(model.id, index, out, bytes)); }
esp_err_t solar_os_robot_model_get_joint(uint32_t index, solar_os_robot_model_joint_info_t *out)
{ return solar_os_robot_model_get_joint_state(index, out, NULL); }
esp_err_t solar_os_robot_model_get_joint_state(uint32_t index, solar_os_robot_model_joint_info_t *out,
    const char **position_source)
{
    lock();
    esp_err_t err = model.id ? result(model.api->model_joint(model.id, index, out)) : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK && position_source) {
        *position_source = "unknown";
        if (out->position_known) {
            entry_t *entry = find(out->name);
            if (entry && entry->model_owned && entry->joint)
                *position_source = entry->kind == SOLAR_OS_ROBOT_SERVO_POSITION ? "commanded" : "measured";
            else
                *position_source = out->kind == SOLAR_OS_ROBOT_MODEL_FIXED ? "fixed" : "manual";
        }
    }
    xSemaphoreGive(mutex);
    return err;
}
esp_err_t solar_os_robot_model_update(const char *const *names, const float *positions, uint32_t count)
{ MODEL_FRONTEND(model.api->model_set_positions(model.id, names, positions, count)); }
esp_err_t solar_os_robot_model_transform(const char *target, const char *source, solar_os_robot_transform_t *out)
{ MODEL_FRONTEND(model.api->model_lookup(model.id, target, source, out)); }
esp_err_t solar_os_robot_model_get_extension(char *out, size_t bytes)
{ MODEL_FRONTEND(model.api->model_extension(model.id, out, bytes)); }
esp_err_t solar_os_robot_model_get_device(uint32_t index, solar_os_robot_model_device_t *out)
{ MODEL_FRONTEND(model.api->struct_size < SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE || !model.api->model_device ?
    SOLAR_OS_NATIVE_ERROR_NOT_SUPPORTED : model.api->model_device(model.id, index, out)); }
esp_err_t solar_os_robot_model_frame(const char *device_or_stream, char *out, size_t bytes)
{
    if (!device_or_stream || !*device_or_stream || !out || !bytes) return ESP_ERR_INVALID_ARG;
    solar_os_stream_info_t stream;
    lock();
    esp_err_t e = ESP_ERR_NOT_FOUND;
    if (model.id) {
        if (model.api->struct_size < SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE || !model.api->model_device_frame) e = ESP_ERR_NOT_SUPPORTED;
        else {
            e = result(model.api->model_device_frame(model.id, device_or_stream, out, bytes));
            if (e == ESP_ERR_NOT_FOUND && solar_os_stream_get_info(device_or_stream, &stream) == ESP_OK && stream.device[0])
                e = result(model.api->model_device_frame(model.id, stream.device, out, bytes));
        }
    }
    xSemaphoreGive(mutex); return e;
}
#undef MODEL_FRONTEND

static bool model_parent_locked(const char *child, uint32_t count, solar_os_robot_model_joint_info_t *out)
{
    for (uint32_t i = 0; i < count; ++i)
        if (model.api->model_joint(model.id, i, out) == SOLAR_OS_NATIVE_OK && !strcmp(out->child, child)) return true;
    return false;
}

void solar_os_robot_model_transform_error(const char *target, const char *source, char *error, size_t bytes)
{
    if (!error || !bytes) return;
    strlcpy(error, "Joint position unavailable; inspect robot model joints", bytes);
    if (!target || !source) return;
    lock();
    solar_os_robot_model_info_t info;
    if (!model.id || model.api->model_info(model.id, &info) != SOLAR_OS_NATIVE_OK) { xSemaphoreGive(mutex); return; }
    char links[2][SOLAR_OS_ROBOT_MODEL_NAME_MAX];
    unsigned depths[2] = {0};
    solar_os_robot_model_joint_info_t joint;
    const char *frames[2] = {target, source};
    for (unsigned side = 0; side < 2; ++side) {
        strlcpy(links[side], frames[side], sizeof(links[side]));
        while (depths[side] < info.joints && model_parent_locked(links[side], info.joints, &joint)) {
            ++depths[side]; strlcpy(links[side], joint.parent, sizeof(links[side]));
        }
        strlcpy(links[side], frames[side], sizeof(links[side]));
    }
    /* Walk only to the common ancestor: unknown positions above it do not
     * affect this query. No tree-sized allocation on the shell task stack. */
    for (uint32_t step = 0; step < 2 * info.joints && strcmp(links[0], links[1]); ++step) {
        unsigned side = depths[0] > depths[1] ? 0 : 1;
        if (!model_parent_locked(links[side], info.joints, &joint)) break;
        if (!joint.position_known) {
            snprintf(error, bytes, "Joint '%s' has no current position; inspect robot model joints and robot joint status", joint.name);
            break;
        }
        --depths[side]; strlcpy(links[side], joint.parent, sizeof(links[side]));
    }
    xSemaphoreGive(mutex);
}

esp_err_t solar_os_robot_model_apply(const char *target, const char *source, const float in[3], bool direction, float out[3])
{
    lock();
    solar_os_robot_transform_t transform;
    esp_err_t err = model.id ? result(model.api->model_lookup(model.id, target, source, &transform)) : ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) err = result(model.api->transform_apply(&transform, in, direction, out));
    xSemaphoreGive(mutex); return err;
}
