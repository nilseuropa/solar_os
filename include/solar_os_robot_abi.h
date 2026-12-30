#pragma once
#include "solar_os_native_library_abi.h"
#include "solar_os_native_motion_abi.h"
#include "solar_os_robot_model.h"
#include "solar_os_robot_diff_drive.h"

#define SOLAR_OS_ROBOT_LIBRARY "robot"
#define SOLAR_OS_ROBOT_ABI 3U
#define SOLAR_OS_ROBOT_JOINT_MAX 8U
#define SOLAR_OS_ROBOT_JOINT_NAME_MAX 24U

typedef enum { SOLAR_OS_ROBOT_SERVO_POSITION = 1, SOLAR_OS_ROBOT_MOTOR_VELOCITY = 2 } solar_os_robot_joint_kind_t;
typedef enum { SOLAR_OS_ROBOT_READY, SOLAR_OS_ROBOT_ACTIVE, SOLAR_OS_ROBOT_FAULT,
    SOLAR_OS_ROBOT_WAITING } solar_os_robot_joint_state_t;

typedef struct {
    char name[SOLAR_OS_ROBOT_JOINT_NAME_MAX], motor[20], encoder[20];
    uint32_t kind;
    /* PPR = A-channel periods/encoder-shaft revolution. Decoder factor comes
     * from the encoder provider. Ratio = motor rev/output rev, always > 0.
     * Motor joints report zero for either calibration until explicitly set. */
    float ppr, gear_ratio;
    int32_t motor_polarity, encoder_polarity; /* Independently +1 or -1. */
    uint32_t encoder_on_output;
    float position_min, position_max, position_zero;
    float velocity_limit, acceleration_limit, max_drive, velocity_tau;
    /* Continuous friction feedforward magnitudes in joint-positive/negative
     * directions, bounded by max_drive. These are not breakaway thresholds.
     * Command deadband is in rad/s. */
    float friction_bias_forward, friction_bias_reverse, velocity_deadband;
    float kp, ki, kd, derivative_tau;
    uint32_t period_ms, command_timeout_ms, feedback_timeout_ms, max_gap_ms, brake;
    solar_os_native_servo_config_v1_t servo;
} solar_os_robot_joint_config_v3_t;

static inline float solar_os_robot_servo_shaft_angle(const solar_os_robot_joint_config_v3_t *c, float position)
{
    return c->motor_polarity * (position - c->position_zero) * c->gear_ratio;
}

static inline bool solar_os_robot_joint_target_valid(const solar_os_robot_joint_config_v3_t *c, float target)
{
    if (c->kind == SOLAR_OS_ROBOT_MOTOR_VELOCITY)
        return target >= -c->velocity_limit && target <= c->velocity_limit;
    if (!(target >= c->position_min && target <= c->position_max)) return false;
    const float shaft = solar_os_robot_servo_shaft_angle(c, target);
    return shaft >= c->servo.angle_min && shaft <= c->servo.angle_max;
}

typedef struct {
    solar_os_robot_joint_config_v3_t config;
    uint32_t state, claimed, command_valid, position_valid, velocity_valid;
    uint32_t referenced, decoding, saturated, steps, faults;
    int32_t raw_count, last_error;
    uint64_t sample_us, command_expires_us;
    /* Read-only: PPR * actual decoding * transmission factor. Zero until
     * calibration and the encoder's decoder mode are known. */
    float encoder_counts_per_rev;
    float target, setpoint, position, velocity, commanded_position, output, feedforward, p, i, d;
} solar_os_robot_joint_info_v3_t;

/* Optional external library. Joint control needs no model or graphics. Creation and
 * configuration do not claim outputs. Enable starts a joinable periodic loop;
 * motor velocity joints configure and tick bound OS controller instances.
 * Calibration, sampling and actuator handling execute in shared OS services. Motor output stays
 * stopped until the first fresh command, which arms the
 * command watchdog. Expiry stops output and waits for a new command while
 * retaining ownership. Hardware, feedback and timing faults latch.
 * Disable/close join the worker and
 * stop/release hardware; failed cleanup keeps the object usable for retry.
 * Keep the library lease until close succeeds. */
typedef struct {
    uint32_t abi_version, struct_size;
    int (*create)(const char *name, uint32_t kind, uint32_t *joint);
    int (*configure)(uint32_t joint, const char *key, float value);
    int (*bind_motor)(uint32_t joint, const char *motor, const char *encoder);
    int (*bind_servo)(uint32_t joint, const solar_os_native_servo_config_v1_t *config);
    int (*command)(uint32_t joint, float target);
    int (*enable)(uint32_t joint);
    int (*disable)(uint32_t joint);
    int (*status)(uint32_t joint, solar_os_robot_joint_info_v3_t *info);
    int (*close)(uint32_t joint);
    /* Optional model extension, appended to ABI 3. Older joint-only clients
     * require only the prefix ending before model_load. All model objects
     * must be closed before releasing their library lease. Loading has no
     * hardware side effects. Output buffers are copied, never borrowed. */
    int (*model_load)(const char *xml, size_t bytes, uint32_t *model, char *error, size_t error_bytes);
    int (*model_close)(uint32_t model);
    int (*model_info)(uint32_t model, solar_os_robot_model_info_t *out);
    int (*model_link)(uint32_t model, uint32_t index, char *out, size_t bytes);
    int (*model_joint)(uint32_t model, uint32_t index, solar_os_robot_model_joint_info_t *out);
    int (*model_set_positions)(uint32_t model, const char *const *names, const float *positions, uint32_t count);
    int (*model_lookup)(uint32_t model, const char *target, const char *source, solar_os_robot_transform_t *out);
    int (*model_extension)(uint32_t model, char *out, size_t bytes);
    int (*transform_from_rpy)(const float xyz[3], const float rpy[3], solar_os_robot_transform_t *out);
    int (*transform_compose)(const solar_os_robot_transform_t *a, const solar_os_robot_transform_t *b, solar_os_robot_transform_t *out);
    int (*transform_inverse)(const solar_os_robot_transform_t *in, solar_os_robot_transform_t *out);
    int (*transform_apply)(const solar_os_robot_transform_t *transform, const float in[3], uint32_t direction, float out[3]);
    /* Declarative controllers. Creating copies a validated binding into a
     * READY joint without claiming hardware. Caller owns and must close it. */
    int (*model_binding)(uint32_t model, uint32_t index, solar_os_robot_joint_config_v3_t *out);
    int (*model_create_joint)(uint32_t model, uint32_t index, uint32_t *joint);
    /* One URDF-declared drive per model. open reserves its wheel joints;
     * enable follows both joint enables. disable precedes joint cleanup;
     * close follows it. The model lease pins all drive objects. */
    int (*model_diff_drive)(uint32_t model, uint32_t index, solar_os_robot_diff_drive_config_t *out);
    int (*diff_drive_open)(uint32_t model, uint32_t left, uint32_t right,
        const solar_os_robot_diff_drive_io_t *io,void *context,uint32_t *drive);
    int (*diff_drive_enable)(uint32_t drive);
    int (*diff_drive_command)(uint32_t drive, float linear, float angular, uint64_t linear_us, uint64_t angular_us);
    int (*diff_drive_status)(uint32_t drive, solar_os_robot_diff_drive_status_t *out);
    int (*diff_drive_disable)(uint32_t drive);
    int (*diff_drive_close)(uint32_t drive);
    /* Optional append-only device/frame associations; no hardware side effects. */
    int (*model_device)(uint32_t model, uint32_t index, solar_os_robot_model_device_t *out);
    int (*model_device_frame)(uint32_t model, const char *device, char *out, size_t bytes);
    /* Optional stream input. The existing joint worker takes the newest
     * pending command, with its original monotonic receive time. The callback
     * is also polled before enable for a command staged while READY. It must
     * be nonblocking and must not call back into the library or OS controllers.
     * Keep context alive until joint close succeeds. */
    int (*joint_command_input)(uint32_t joint,
        bool (*take)(void *context, float *target, uint64_t *received_us), void *context);
    /* Optional model-joint position output. Called with the provider mutex
     * held; the callback must only cache the sample, without calling services.
     * A zero validity deadline clears the position. Keep context until close. */
    int (*joint_position_output)(uint32_t joint,
        void (*publish)(void *context, float position, uint64_t sample_us, uint64_t valid_until_us), void *context);
    int (*joint_state_output)(uint32_t joint,
        void (*publish)(void *context, float position, float velocity, bool velocity_valid, uint64_t sample_us,
                        uint64_t valid_until_us), void *context);
} solar_os_robot_api_v3_t;

#define SOLAR_OS_ROBOT_JOINT_API_SIZE offsetof(solar_os_robot_api_v3_t, model_load)
#define SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE offsetof(solar_os_robot_api_v3_t, joint_command_input)
#define SOLAR_OS_ROBOT_JOINT_COMMAND_API_SIZE offsetof(solar_os_robot_api_v3_t, joint_position_output)
