#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "solar_os_motor.h"
#include "solar_os_encoder.h"
#include "solar_os_robot.h"
#include "solar_os_native_motion.h"
#include "solar_os_native_robot_abi.h"
#include "solar_os_memory.h"
#include "../../modules/robot/main/robot.c"
#include "robot_controller_stubs.inc"
#ifndef ROBOT_MODEL_FIXTURE
#define ROBOT_MODEL_FIXTURE "../fixtures/solbot.urdf"
#endif

static uint64_t time_value=100000;
static int32_t encoder_count;
static float motor_value;
static bool fail_coast, fail_release;
static unsigned device_allocations, provider_allocations, leases, workers;
static uint32_t motor_status_delay_us;
static const solar_os_robot_api_v3_t *provider;

int64_t esp_timer_get_time(void) { return time_value; }
void vTaskDelay(uint32_t ticks) { time_value+=(uint64_t)ticks*1000; }
static void *provider_alloc(size_t n) { void *p=calloc(1,n); if (p) provider_allocations++; return p; }
static void provider_free(void *p) { if(p) { provider_allocations--;free(p); } }
void *solar_os_memory_calloc(size_t n,size_t size,solar_os_memory_class_t cls,const char *tag)
{ (void)cls;(void)tag;void *p=calloc(n,size);if(p)device_allocations++;return p; }
void solar_os_memory_free(void *p) { if(p) { device_allocations--;free(p); } }
void *solar_os_memory_alloc(size_t n,solar_os_memory_class_t cls,const char *tag)
{ return solar_os_memory_calloc(1,n,cls,tag); }
static int native_mutex_create(void **p,uint32_t recursive)
{ (void)recursive;*p=malloc(sizeof(pthread_mutex_t));return *p?pthread_mutex_init(*p,NULL):1; }
static int native_mutex_lock(void *p) { return pthread_mutex_lock(p); }
static int native_mutex_unlock(void *p) { return pthread_mutex_unlock(p); }
static int native_mutex_destroy(void *p) { int e=pthread_mutex_destroy(p);if(!e)free(p);return e; }
static void time_sleep(uint32_t ms) { time_value+=ms*1000; }
static int worker_start(void **p,void(*fn)(void*),void *arg,uint32_t bytes,uint32_t core)
{ (void)fn;(void)arg;(void)bytes;(void)core;*p=malloc(1);if(*p)workers++;return *p?0:1; }
static int worker_join(void *p) { free(p);workers--;return 0; }
int solar_os_native_library_acquire(const char *name,uint32_t abi,uint32_t bytes,uint32_t *lease,const void **api)
{ assert(!strcmp(name,"robot") && abi==SOLAR_OS_ROBOT_ABI &&
    (bytes==SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE || bytes==offsetof(solar_os_robot_api_v3_t,model_device) ||
     bytes==SOLAR_OS_ROBOT_JOINT_API_SIZE));*api=provider;*lease=++leases;return 0; }
int solar_os_native_library_release(uint32_t lease)
{ assert(lease && leases);if(fail_release)return STATE;leases--;return 0; }
static esp_err_t hw_status(void *ctx,solar_os_motor_status_t *s)
{ (void)ctx;time_value+=motor_status_delay_us;*s=(solar_os_motor_status_t){.mode=motor_value?SOLAR_OS_MOTOR_MODE_FORWARD:SOLAR_OS_MOTOR_MODE_COAST,.drive_valid=true,.drive=motor_value};return ESP_OK; }
static unsigned drive_calls;
static esp_err_t hw_drive(void *ctx,float value) { (void)ctx;drive_calls++;motor_value=value;return ESP_OK; }
static unsigned coast_calls,fail_coast_at,read_calls,fail_read_from;
static esp_err_t hw_coast(void *ctx)
{ (void)ctx;coast_calls++;if(fail_coast || coast_calls==fail_coast_at)return ESP_FAIL;motor_value=0;return ESP_OK; }
static esp_err_t hw_read(void *ctx,int32_t *value)
{ (void)ctx;read_calls++;if(fail_read_from && read_calls>=fail_read_from)return ESP_FAIL;*value=encoder_count;return ESP_OK; }
static esp_err_t hw_reset(void *ctx) { (void)ctx;encoder_count=0;return ESP_OK; }

static bool servo_claimed, servo_pulsing, fail_servo_open, fail_servo_write;
static float servo_shaft;
static int hw_servo_open(const char *name, const char *owner, const solar_os_native_servo_config_v1_t *config)
{
    assert(!strcmp(name,owner) && !strcmp(config->provider,"servos0"));
    assert(config->output==3 && config->frequency_hz==50 && config->pulse_min_us==1000 && config->pulse_max_us==2000);
    if (fail_servo_open || servo_claimed) return STATE;
    servo_claimed=true;
    return OK;
}
static int hw_servo_set(const char *name, const char *owner, float angle)
{
    assert(!strcmp(name,owner) && servo_claimed);
    if (fail_servo_write) return STATE;
    servo_shaft=angle;
    servo_pulsing=true;
    return OK;
}
static int hw_servo_disable(const char *name, const char *owner)
{
    assert(!strcmp(name,owner) && servo_claimed);
    servo_pulsing=false;
    return OK;
}
static int hw_servo_close(const char *name, const char *owner)
{
    int err=hw_servo_disable(name,owner);
    servo_claimed=false;
    return err;
}

static void setup(void)
{
    const solar_os_motor_ops_t mo={.status=hw_status,.drive=hw_drive,.coast=hw_coast};
    const solar_os_motor_registration_t mr={.name="left",.driver="fake",.ops=&mo};
    const solar_os_encoder_ops_t eo={.read=hw_read,.reset=hw_reset};
    const solar_os_encoder_registration_t er={.name="left_enc",.driver="fake",.mode=SOLAR_OS_ENCODER_MODE_X1,.ops=&eo};
    assert(solar_os_motor_register(&mr)==ESP_OK && solar_os_encoder_register(&er)==ESP_OK);
    static const solar_os_native_memory_api_v1_t mem={.alloc=provider_alloc,.free=provider_free};
    static const solar_os_native_time_api_v1_t time={.now_us=esp_timer_get_time,.sleep_ms=time_sleep};
    static const solar_os_native_thread_api_v1_t th={.mutex_create=native_mutex_create,.mutex_lock=native_mutex_lock,
        .mutex_unlock=native_mutex_unlock,.mutex_destroy=native_mutex_destroy,.worker_start=worker_start,.worker_join=worker_join};
    const solar_os_native_motion_api_v1_t *hw=solar_os_native_motion_get_service("motion",1,sizeof(*hw));
    assert(hw && hw->capabilities==3 && !hw->servo_open);
    static solar_os_native_motion_api_v1_t motion_with_servo;
    motion_with_servo=*hw;
    motion_with_servo.capabilities|=SOLAR_OS_NATIVE_MOTION_SERVO;
    motion_with_servo.servo_open=hw_servo_open;
    motion_with_servo.servo_set=hw_servo_set;
    motion_with_servo.servo_disable=hw_servo_disable;
    motion_with_servo.servo_close=hw_servo_close;
    const solar_os_native_controllers_api_v1_t *control=solar_os_native_controllers_get_service("controllers",1,sizeof(*control));
    assert(control);
    provider=solar_os_robot_engine_init(&mem,&time,&th,&motion_with_servo,control);assert(provider);
}
static void teardown(void)
{
    assert(!leases && !workers && !provider_allocations && !servo_claimed && !servo_pulsing);
    assert(!solar_os_controller_count());
    assert(solar_os_robot_engine_shutdown()==0);
    assert(solar_os_motor_unregister("left")==ESP_OK && solar_os_encoder_unregister("left_enc")==ESP_OK);
    assert(!device_allocations);
}
static const char *model_velocity_fixture=
        "<robot name='bound'><link name='root'/><link name='wheel'/>"
        "<joint name='model_wheel' type='continuous'><parent link='root'/><child link='wheel'/></joint>"
        "<solar_os version='1'><joint name='model_wheel' command='velocity'>"
        "<motor device='left'/><encoder device='left_enc' ppr='70'/><transmission gear_ratio='30'/>"
        "<param name='velocity_limit' value='3'/></joint></solar_os></robot>";

static const char *model_servo_fixture=
    "<robot name='mixed'><link name='root'/><link name='wheel'/><link name='camera'/>"
    "<joint name='model_wheel' type='continuous'><parent link='root'/><child link='wheel'/></joint>"
    "<joint name='pan' type='revolute'><parent link='root'/><child link='camera'/>"
    "<axis xyz='0 0 1'/><limit lower='-.5' upper='.5' effort='1' velocity='1'/></joint>"
    "<solar_os version='1'><joint name='model_wheel' command='velocity'>"
    "<motor device='left'/><encoder device='left_enc' ppr='70'/><transmission gear_ratio='30'/></joint>"
    "<joint name='pan' command='position'>"
    "<servo provider='servos0' output='3' min_us='1000' max_us='2000' min_rad='-1.5' max_rad='1.5'/>"
    "<transmission gear_ratio='2'/><param name='position_zero' value='.125'/>"
    "<param name='motor_polarity' value='-1'/><param name='position_max' value='.375'/>"
    "<param name='command_timeout_ms' value='60'/></joint></solar_os></robot>";

static void model_tick(void)
{
    time_value+=20000;
    lock();
    for (unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i)
        if (joints[i] && !atomic_load(&joints[i]->stop)) cycle(joints[i]);
    unlock();
}

static esp_err_t joint_command_test_sample(void *user, const solar_os_stream_read_options_t *options,
    solar_os_stream_scalar_sample_t *sample)
{
    (void)user; (void)options;
    *sample = (solar_os_stream_scalar_sample_t){.uptime_ms=time_value/1000};
    return ESP_OK;
}

static void model_servo_test(void)
{
    assert(solar_os_robot_model_load_xml(model_servo_fixture,strlen(model_servo_fixture),NULL,0)==ESP_OK);
    assert(!servo_claimed && !workers && !solar_os_robot_joint_count() && leases==1);
    fail_servo_open=true;
    assert(solar_os_robot_start()==ESP_ERR_INVALID_STATE);
    assert(!servo_claimed && !workers && !solar_os_controller_count() && leases==1);
    fail_servo_open=false;
    assert(solar_os_robot_start()==ESP_OK && servo_claimed && workers==2 && solar_os_controller_count()==1);
    const char *pan_position = "robot.joint.pan.position";
    solar_os_stream_info_t position_info;
    solar_os_stream_scalar_sample_t position;
    assert(solar_os_stream_get_info(pan_position,&position_info)==ESP_OK &&
        position_info.direction==SOLAR_OS_STREAM_DIRECTION_SOURCE && !strcmp(position_info.unit,"rad"));
    assert(solar_os_stream_observe_scalar_sample(pan_position,NULL,&position)==ESP_ERR_TIMEOUT);
    solar_os_robot_joint_info_v3_t servo;
    assert(solar_os_robot_joint_status("pan",&servo)==ESP_OK && servo.state==SOLAR_OS_ROBOT_WAITING);
    assert(servo.config.position_min==-.5f && servo.config.position_max==.375f);
    model_tick();
    solar_os_robot_model_joint_info_t joint;
    const char *source;
    solar_os_robot_transform_t transform;
    assert(solar_os_robot_model_get_joint_state(1,&joint,&source)==ESP_OK);
    assert(!joint.position_known && !strcmp(source,"unknown") && !servo_pulsing);
    assert(solar_os_robot_model_transform("root","camera",&transform)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_command("pan",.4f)==ESP_ERR_INVALID_ARG);
    assert(solar_os_robot_joint_command("pan",-.6f)==ESP_ERR_INVALID_ARG);
    assert(solar_os_robot_joint_command("pan",.25f)==ESP_OK);
    assert(solar_os_robot_model_get_joint_state(1,&joint,&source)==ESP_OK && !joint.position_known);
    model_tick();
    assert(servo_pulsing && servo_shaft==-.25f);
    assert(solar_os_robot_model_get_joint_state(1,&joint,&source)==ESP_OK);
    assert(joint.position_known && joint.position==.25f && !strcmp(source,"commanded"));
    assert(solar_os_stream_observe_scalar_sample(pan_position,NULL,&position)==ESP_OK && position.value==.25f);
    assert(position.uptime_ms==time_value/1000);
    assert(solar_os_robot_model_transform("root","camera",&transform)==ESP_OK);
    assert(fabsf(transform.rotation[2]-sinf(.125f))<1e-6f);
    assert(solar_os_robot_joint_status("pan",&servo)==ESP_OK && !servo.position_valid);
    model_tick();
    model_tick();
    assert(servo_claimed && !servo_pulsing);
    assert(solar_os_stream_observe_scalar_sample(pan_position,NULL,&position)==ESP_ERR_TIMEOUT);
    assert(solar_os_robot_model_transform("root","camera",&transform)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_command("pan",.125f)==ESP_OK);
    model_tick();
    assert(servo_pulsing && servo_shaft==0);
    fail_servo_write=true;
    model_tick();
    assert(!servo_pulsing && servo_claimed);
    assert(solar_os_stream_observe_scalar_sample(pan_position,NULL,&position)==ESP_ERR_TIMEOUT);
    assert(solar_os_robot_model_transform("root","camera",&transform)==ESP_ERR_INVALID_STATE);
    fail_servo_write=false;
    assert(solar_os_robot_stop()==ESP_OK && !servo_claimed && !workers && !solar_os_controller_count());
    assert(solar_os_stream_get_info(pan_position,&position_info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_start()==ESP_OK);
    assert(solar_os_robot_joint_command("pan",0)==ESP_OK);
    model_tick();
    assert(servo_pulsing);
    assert(solar_os_robot_stop()==ESP_OK && !servo_claimed && !servo_pulsing);
    assert(solar_os_robot_model_transform("root","camera",&transform)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_unload()==ESP_OK && !leases);
}

static void joint_command_stream_test(void)
{
    const char *pan_stream = "robot.joint.pan.command";
    const char *wheel_stream = "robot.joint.model_wheel.command";
    const solar_os_stream_open_options_t sink = {.direction=SOLAR_OS_STREAM_DIRECTION_SINK};
    solar_os_stream_info_t info;
    solar_os_stream_handle_t pan=SOLAR_OS_STREAM_HANDLE_INIT, wheel=SOLAR_OS_STREAM_HANDLE_INIT;
    assert(solar_os_robot_model_load_xml(model_servo_fixture,strlen(model_servo_fixture),NULL,0)==ESP_OK);
    assert(solar_os_stream_get_info(pan_stream,&info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_start()==ESP_OK);
    assert(solar_os_stream_get_info(pan_stream,&info)==ESP_OK && !strcmp(info.unit,"rad"));
    assert(info.has_scalar_range && info.scalar_minimum==-.5f && info.scalar_maximum==.375f);
    assert(solar_os_stream_get_info(wheel_stream,&info)==ESP_OK && !strcmp(info.unit,"rad/s"));
    assert(solar_os_stream_open_ex(pan_stream,"test",&sink,&pan)==ESP_OK);
    assert(solar_os_stream_open_ex(pan_stream,"competing",&sink,&wheel)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_command("pan",.125f)==ESP_ERR_INVALID_STATE);
    float target=.4f;
    size_t written;
    assert(solar_os_stream_write(&pan,&target,sizeof(target),0,&written)==ESP_ERR_INVALID_ARG && !written);
    target=.125f;
    assert(solar_os_stream_write(&pan,&target,sizeof(target),0,&written)==ESP_OK && written==sizeof(target));
    time_value+=60000; /* A command delayed past its watchdog never moves the servo. */
    model_tick();
    assert(!servo_pulsing);
    assert(solar_os_stream_write(&pan,&target,sizeof(target),0,&written)==ESP_OK);
    target=.25f;
    assert(solar_os_stream_write(&pan,&target,sizeof(target),0,&written)==ESP_OK);
    assert(solar_os_stream_close_ex(&pan)==ESP_OK); /* A one-shot write still reaches the worker. */
    assert(solar_os_stream_open_ex(wheel_stream,"test",&sink,&wheel)==ESP_OK);
    target=.5f;
    assert(solar_os_stream_write(&wheel,&target,sizeof(target),0,&written)==ESP_OK);
    const uint64_t written_at=time_value;
    model_tick();
    solar_os_robot_joint_info_v3_t joint;
    assert(servo_pulsing && servo_shaft==-.25f);
    assert(solar_os_robot_joint_status("pan",&joint)==ESP_OK && joint.command_expires_us==written_at+60000);
    assert(solar_os_robot_joint_status("model_wheel",&joint)==ESP_OK && joint.target==target &&
        joint.command_expires_us==written_at+(uint64_t)joint.config.command_timeout_ms*1000);
    model_tick();
    model_tick();
    assert(!servo_pulsing);
    assert(solar_os_robot_joint_command("pan",.125f)==ESP_OK);
    model_tick();
    assert(servo_pulsing);
    assert(solar_os_stream_close_ex(&wheel)==ESP_OK);
    const solar_os_stream_driver_t sensor={
        .info={.id="position_input",.provider="test",.format="f32",.type=SOLAR_OS_STREAM_TYPE_SCALAR,
               .direction=SOLAR_OS_STREAM_DIRECTION_SOURCE,.sharing=SOLAR_OS_STREAM_SHARING_SHARED},
        .read_scalar_sample=joint_command_test_sample};
    assert(solar_os_stream_register(&sensor)==ESP_OK);
    assert(solar_os_controller_create("outer",SOLAR_OS_CONTROLLER_PID)==ESP_OK);
    assert(solar_os_controller_bind("outer","position_input","stream:robot.joint.model_wheel.command")==ESP_OK);
    assert(solar_os_controller_configure("outer","setpoint",.1f)==ESP_OK);
    assert(solar_os_controller_start("outer")==ESP_OK);
    time_value+=20000;
    solar_os_controllers_tick(time_value/1000); /* Writes while holding the controller mutex. */
    model_tick();
    assert(solar_os_robot_joint_status("model_wheel",&joint)==ESP_OK && joint.target>0);
    assert(solar_os_robot_stop()==ESP_ERR_INVALID_STATE);
    assert(!servo_pulsing && !servo_claimed && !workers && solar_os_controller_count()==1);
    assert(solar_os_controller_stop("outer")==ESP_OK && solar_os_controller_delete("outer")==ESP_OK);
    assert(solar_os_stream_unregister(sensor.info.id)==ESP_OK && solar_os_robot_stop()==ESP_OK);
    assert(solar_os_stream_get_info(pan_stream,&info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_stream_get_info(wheel_stream,&info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_model_unload()==ESP_OK);
}

static void manual_servo_command_stream_test(void)
{
    const solar_os_native_servo_config_v1_t servo={
        .provider="servos0",.output=3,.frequency_hz=50,.pulse_min_us=1000,.pulse_max_us=2000,
        .angle_min=-1.5f,.angle_max=1.5f};
    assert(solar_os_robot_joint_create("manual_pan",SOLAR_OS_ROBOT_SERVO_POSITION,"test")==ESP_OK);
    assert(solar_os_robot_joint_bind_servo("manual_pan",&servo)==ESP_OK);
    assert(solar_os_robot_joint_configure("manual_pan","position_max",.375f)==ESP_OK);
    solar_os_stream_handle_t stream=SOLAR_OS_STREAM_HANDLE_INIT;
    const solar_os_stream_open_options_t sink={.direction=SOLAR_OS_STREAM_DIRECTION_SINK};
    assert(solar_os_stream_open_ex("robot.joint.manual_pan.command","test",&sink,&stream)==ESP_OK);
    float target=.4f;
    size_t written;
    assert(solar_os_stream_write(&stream,&target,sizeof(target),0,&written)==ESP_ERR_INVALID_ARG);
    target=.25f;
    assert(solar_os_stream_write(&stream,&target,sizeof(target),0,&written)==ESP_OK);
    assert(solar_os_stream_close_ex(&stream)==ESP_OK && solar_os_robot_joint_enable("manual_pan")==ESP_OK);
    model_tick();
    assert(servo_pulsing && servo_shaft==target);
    assert(solar_os_robot_joint_close("manual_pan")==ESP_OK && !servo_pulsing);
}

/* No robot handles, provider calls or worker are involved in this loop. */
static void standalone_controllers_test(void)
{
    assert(!leases && !workers && !provider_allocations);
    assert(solar_os_encoder_configure("left_enc","ppr",70)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","gear_ratio",30)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","velocity_tau",0)==ESP_OK);
    assert(solar_os_motor_configure("left","max_drive",.2f)==ESP_OK);
    assert(solar_os_controller_create("standalone",SOLAR_OS_CONTROLLER_PID)==ESP_OK);
    for(unsigned i=0;i<2;++i) {
        assert(solar_os_controller_configure("standalone",i?"output_max":"output_min",i?.2f:-.2f)==ESP_OK);
    }
    assert(solar_os_controller_configure("standalone","command_timeout_ms",40)==ESP_OK);
    assert(solar_os_controller_configure("standalone","setpoint",1)==ESP_OK);
    assert(solar_os_controller_bind("standalone","enc.left_enc","stream:mot.left")==ESP_OK);
    encoder_count=0;
    assert(solar_os_controller_start("standalone")==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","ppr",20)==ESP_ERR_INVALID_STATE);
    assert(solar_os_parameter_set("enc.left_enc.gear_ratio",2)==ESP_ERR_INVALID_STATE);
    assert(solar_os_motor_configure("left","polarity",-1)==ESP_ERR_INVALID_STATE);
    assert(solar_os_motor_drive("left",0)==ESP_ERR_INVALID_STATE);
    assert(solar_os_encoder_reset("left_enc")==ESP_ERR_INVALID_STATE);
    time_value+=20000;encoder_count=7;solar_os_controllers_tick(time_value/1000);
    solar_os_controller_info_t s;
    assert(solar_os_controller_find("standalone",&s)==ESP_OK && s.enabled && !s.owner[0]);
    assert(fabsf(s.measurement-(float)(6.283185307*7/(2100*.02)))<.0001f && motor_value<0);
    time_value+=40000;solar_os_controllers_tick(time_value/1000);
    assert(solar_os_controller_find("standalone",&s)==ESP_OK && s.waiting && !s.faulted && !motor_value);
    assert(solar_os_controller_configure("standalone","setpoint",1)==ESP_OK);
    time_value+=20000;solar_os_controllers_tick(time_value/1000);
    assert(solar_os_controller_find("standalone",&s)==ESP_OK && !s.waiting && motor_value>0);
    assert(solar_os_controller_stop("standalone")==ESP_OK);
    /* Reuse the bound endpoints for automatic multi-speed identification.
     * At this low speed, filter quantized 2100-count/rev feedback as on device. */
    assert(solar_os_encoder_configure("left_enc","velocity_tau",.1f)==ESP_OK);
    assert(solar_os_controller_configure("standalone","setpoint",0)==ESP_OK);
    assert(solar_os_controller_configure("standalone","command_timeout_ms",0)==ESP_OK);
    assert(solar_os_controller_tune("standalone",.01f,3,120000)==ESP_OK);
    float delay[18]={0},velocity=0;double position=0;unsigned cursor=0;
    int32_t baseline=encoder_count;
    for(unsigned i=0;i<6000;++i) {
        velocity+=(delay[cursor]-velocity)*.02f/.1f;
        position+=velocity*.02;
        encoder_count=baseline+(int32_t)llround(position*2100/6.283185307);
        time_value+=20000;solar_os_controllers_tick(time_value/1000);
        assert(solar_os_controller_find("standalone",&s)==ESP_OK);
        if(s.tuning.state!=SOLAR_OS_CONTROLLER_TUNE_RUNNING) break;
        assert(fabsf(motor_value)<=.200001f);
        delay[cursor]=motor_value;cursor=(cursor+1)%18;
    }
    if(s.tuning.state!=SOLAR_OS_CONTROLLER_TUNE_COMPLETE) fprintf(stderr,
        "standalone autotune: reason=%s phase=%s elapsed=%g point=%u measured=%g breakaway=%g\n",
        solar_os_controller_tune_reason_name(s.tuning.reason),solar_os_controller_tune_phase_name(s.tuning.phase),
        s.tuning.elapsed,s.tuning.point,s.measurement,s.tuning.breakaway);
    assert(s.tuning.state==SOLAR_OS_CONTROLLER_TUNE_COMPLETE && !s.claimed && !s.enabled && !motor_value);
    assert(s.config.algorithm.kp==1 && s.config.algorithm.ki==.1f && s.tuning.kp>0);
    assert(solar_os_controller_start("standalone")==ESP_OK);
    fail_coast_at=coast_calls+2; /* Safe write succeeds, final output close fails. */
    assert(solar_os_controller_stop("standalone")==ESP_FAIL);
    assert(solar_os_encoder_reset("left_enc")==ESP_ERR_INVALID_STATE);
    assert(solar_os_encoder_configure("left_enc","ppr",10)==ESP_ERR_INVALID_STATE);
    assert(solar_os_controller_find("standalone",&s)==ESP_OK && s.claimed);
    fail_coast_at=0;
    assert(solar_os_controller_stop("standalone")==ESP_OK);
    assert(solar_os_controller_delete("standalone")==ESP_OK);
    const char *long_name="long_01234567890123456";
    assert(strlen(long_name)==22);
    assert(solar_os_controller_create(long_name,SOLAR_OS_CONTROLLER_PID)==ESP_OK);
    assert(solar_os_controller_configure(long_name,"output_min",-.2f)==ESP_OK);
    assert(solar_os_controller_configure(long_name,"output_max",.2f)==ESP_OK);
    assert(solar_os_controller_bind(long_name,"enc.left_enc","stream:mot.left")==ESP_OK);
    assert(solar_os_controller_start(long_name)==ESP_OK);
    solar_os_stream_info_t stream;
    assert(solar_os_stream_get_info("mot.left",&stream)==ESP_OK && !strcmp(stream.owner,long_name));
    assert(solar_os_controller_stop(long_name)==ESP_OK && solar_os_controller_delete(long_name)==ESP_OK);
    assert(!leases && !workers && !provider_allocations);
    assert(solar_os_encoder_configure("left_enc","ppr",0)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","gear_ratio",1)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","velocity_tau",.1f)==ESP_OK);
    assert(solar_os_motor_configure("left","max_drive",1)==ESP_OK);
    encoder_count=0;
}

static void model_parameter_transaction_test(void)
{
    char error[128];
    assert(solar_os_encoder_configure("left_enc","ppr",17)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","gear_ratio",5)==ESP_OK);
    assert(solar_os_motor_configure("left","max_drive",.7f)==ESP_OK);
    assert(solar_os_robot_model_load_xml(model_velocity_fixture,strlen(model_velocity_fixture),error,sizeof(error))==ESP_OK);
    assert(solar_os_parameter_claim("enc.left_enc.ppr","other")==ESP_OK);
    assert(solar_os_robot_start()==ESP_ERR_INVALID_STATE);
    assert(!solar_os_controller_count() && !workers);
    solar_os_encoder_config_t enc;solar_os_motor_config_t motor;
    assert(solar_os_encoder_config_get("left_enc",&enc)==ESP_OK && enc.ppr==17 && enc.gear_ratio==5);
    assert(solar_os_parameter_release("enc.left_enc.ppr","other")==ESP_OK);
    fail_read_from=read_calls+2; /* Fail calibration after stream acquisition. */
    assert(solar_os_robot_start()!=ESP_OK);
    assert(solar_os_robot_stop()!=ESP_OK && solar_os_controller_count()==1);
    assert(solar_os_motor_drive("left",0)==ESP_ERR_INVALID_STATE);
    assert(solar_os_encoder_configure("left_enc","ppr",99)==ESP_ERR_INVALID_STATE);
    fail_read_from=0;
    assert(solar_os_robot_stop()==ESP_OK && !solar_os_controller_count());
    assert(solar_os_encoder_config_get("left_enc",&enc)==ESP_OK && enc.ppr==17 && enc.gear_ratio==5);
    assert(solar_os_robot_start()==ESP_OK);
    assert(solar_os_encoder_config_get("left_enc",&enc)==ESP_OK && enc.ppr==70 && enc.gear_ratio==30);
    assert(solar_os_motor_config_get("left",&motor)==ESP_OK && motor.max_drive==.2f);
    assert(solar_os_parameter_set("enc.left_enc.ppr",12)==ESP_ERR_INVALID_STATE);
    fail_coast=true;
    assert(solar_os_robot_stop()!=ESP_OK);
    assert(solar_os_encoder_config_get("left_enc",&enc)==ESP_OK && enc.ppr==70 && enc.gear_ratio==30);
    assert(solar_os_motor_configure("left","max_drive",1)==ESP_ERR_INVALID_STATE);
    fail_coast=false;
    assert(solar_os_robot_stop()==ESP_OK);
    assert(solar_os_encoder_config_get("left_enc",&enc)==ESP_OK && enc.ppr==17 && enc.gear_ratio==5);
    assert(solar_os_motor_config_get("left",&motor)==ESP_OK && motor.max_drive==.7f);
    assert(solar_os_robot_model_unload()==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","ppr",0)==ESP_OK);
    assert(solar_os_encoder_configure("left_enc","gear_ratio",1)==ESP_OK);
    assert(solar_os_motor_configure("left","max_drive",1)==ESP_OK);
}

static void model_feedback_test(void)
{
    solar_os_robot_transform_t t;
    solar_os_robot_model_info_t model_info;
    solar_os_robot_model_joint_info_t joint;
    solar_os_robot_joint_info_v3_t state;
    const char *name = "model_wheel";
    const char *position_stream = "robot.joint.model_wheel.position";
    solar_os_stream_scalar_sample_t position;
    solar_os_stream_info_t position_info;
    float manual = .7f;
    assert(solar_os_robot_model_load_xml(model_velocity_fixture,strlen(model_velocity_fixture),NULL,0)==ESP_OK);
    assert(solar_os_robot_model_update(&name,&manual,1)==ESP_OK);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_OK);
    /* Enable seeds the existing encoder counter without resetting hardware.
     * The prior manual pose is superseded, but no zero measurement is invented. */
    encoder_count = 12345;
    assert(solar_os_robot_start()==ESP_OK && encoder_count==12345);
    assert(solar_os_stream_observe_scalar_sample(position_stream,NULL,&position)==ESP_ERR_TIMEOUT);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_transform("wheel","wheel",&t)==ESP_OK);
    assert(solar_os_robot_model_update(&name,&manual,1)==ESP_ERR_INVALID_STATE);
    assert(provider->model_close(models[0].id)==STATE); /* Runtime joints pin the model. */
    unsigned writes = drive_calls;
    encoder_count += 525; time_value += 20000;
    lock(); for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]); unlock();
    assert(solar_os_robot_joint_status(name,&state)==ESP_OK && state.velocity_valid && !state.referenced);
    assert(state.state==SOLAR_OS_ROBOT_WAITING && !state.command_valid && !motor_value);
    assert(fabsf(state.position-(float)(PI/2))<1e-5f);
    assert(solar_os_robot_model_get_info(&model_info)==ESP_OK && model_info.known_joints==1);
    assert(solar_os_robot_model_get_joint(0,&joint)==ESP_OK && joint.position_known);
    assert(fabsf(joint.position-state.position)<1e-5f);
    assert(solar_os_stream_observe_scalar_sample(position_stream,NULL,&position)==ESP_OK);
    assert(fabsf(position.value-state.position)<1e-5f && position.uptime_ms==state.sample_us/1000);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_OK);
    assert(fabsf(t.rotation[0]-sqrtf(.5f))<1e-5f && fabsf(t.rotation[3]-sqrtf(.5f))<1e-5f);
    assert(solar_os_robot_model_transform("wheel","root",&t)==ESP_OK && t.rotation[0]<0);
    float point[3]={0,1,0}, out[3];
    assert(solar_os_robot_model_apply("root","wheel",point,false,out)==ESP_OK);
    assert(fabsf(out[1])<1e-5f && fabsf(out[2]-1)<1e-5f);
    assert(drive_calls==writes); /* Feedback queries and idle sampling do not drive motors. */
    /* Aging alone invalidates the cached state even if the worker has stalled. */
    time_value += 100001;
    assert(solar_os_stream_observe_scalar_sample(position_stream,NULL,&position)==ESP_ERR_TIMEOUT);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_get_joint(0,&joint)==ESP_OK && !joint.position_known);
    time_value += 20000;
    lock(); for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]); unlock();
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_OK);
    fail_read_from=read_calls+1; time_value+=20000;
    lock(); for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]); unlock();
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_ERR_INVALID_STATE);
    fail_read_from=0;
    assert(solar_os_robot_stop()==ESP_OK);
    assert(solar_os_stream_get_info(position_stream,&position_info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_model_get_info(&model_info)==ESP_OK && !model_info.known_joints);
    assert(solar_os_robot_model_update(&name,&manual,1)==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_ERR_INVALID_STATE);
    time_value+=20000;
    lock(); for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]); unlock();
    assert(solar_os_robot_model_get_joint(0,&joint)==ESP_OK && joint.position_known && !joint.position);
    solar_os_stream_handle_t reader=SOLAR_OS_STREAM_HANDLE_INIT;
    assert(solar_os_stream_open(position_stream,"test",&reader)==ESP_OK);
    assert(solar_os_stream_read_scalar_sample(&reader,NULL,&position)==ESP_OK && position.value==0);
    assert(solar_os_robot_stop()==ESP_ERR_INVALID_STATE && !workers && !motor_value);
    assert(solar_os_stream_read_scalar_sample(&reader,NULL,&position)==ESP_ERR_TIMEOUT);
    assert(solar_os_stream_close_ex(&reader)==ESP_OK);
    assert(solar_os_robot_stop()==ESP_OK);
    assert(solar_os_stream_get_info(position_stream,&position_info)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_model_transform("root","wheel",&t)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_unload()==ESP_OK);
}

static void model_controllers_test(void)
{
    char error[128];
    const char *single=model_velocity_fixture;
    assert(solar_os_robot_start()==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_stop()==ESP_OK);
    assert(solar_os_robot_model_load_xml(single,strlen(single),error,sizeof(error))==ESP_OK);
    unsigned loaded=provider_allocations;
    assert(leases==1 && !workers && !solar_os_robot_joint_count());
    assert(solar_os_motor_drive("left",0)==ESP_OK && solar_os_encoder_reset("left_enc")==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK && leases==2 && workers==1);
    solar_os_robot_joint_info_v3_t s;
    assert(solar_os_robot_joint_status("model_wheel",&s)==ESP_OK);
    assert(s.state==SOLAR_OS_ROBOT_WAITING && !s.command_valid && !motor_value);
    solar_os_controller_info_t controller;
    assert(solar_os_controller_count()==1 && solar_os_controller_find("model_wheel",&controller)==ESP_OK);
    assert(!strcmp(controller.owner,"robot") && controller.enabled && controller.waiting);
    assert(s.config.ppr==70 && s.config.gear_ratio==30 && s.encoder_counts_per_rev==2100);
    assert(solar_os_robot_start()==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_unload()==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_load_xml(single,strlen(single),error,sizeof(error))==ESP_ERR_INVALID_STATE && *error);
    assert(solar_os_robot_joint_configure("model_wheel","kp",1)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_bind_motor("model_wheel","left","left_enc")==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_close("model_wheel")==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_enable("model_wheel")==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_release_owner("robot")==ESP_OK && workers==1);
    assert(solar_os_robot_joint_command("model_wheel",1)==ESP_OK);
    time_value+=20000;
    lock();
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]);
    unlock();
    assert(solar_os_robot_joint_status("model_wheel",&s)==ESP_OK && s.output>0);
    assert(solar_os_controller_find("model_wheel",&controller)==ESP_OK && controller.steps==1);
    assert(controller.state.p==s.p && controller.state.i==s.i && !controller.waiting);
    motor_status_delay_us=120000; time_value+=20000;
    unsigned writes_before=drive_calls;
    lock();
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]);
    unlock(); motor_status_delay_us=0;
    /* Feedback ages past 100ms, while command freshness and max_gap still pass. */
    assert(solar_os_robot_joint_status("model_wheel",&s)==ESP_OK && s.state==SOLAR_OS_ROBOT_FAULT && !motor_value);
    assert(s.last_error==TIMEOUT);
    assert(drive_calls==writes_before); /* Stale feedback never reaches actuation. */
    assert(solar_os_robot_stop()==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK && solar_os_robot_joint_command("model_wheel",1)==ESP_OK);
    assert(solar_os_controller_stop("model_wheel")==ESP_OK);
    time_value+=20000;
    lock();
    for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]);
    unlock();
    assert(solar_os_robot_joint_status("model_wheel",&s)==ESP_OK && s.state==SOLAR_OS_ROBOT_FAULT && !motor_value);
    assert(solar_os_robot_stop()==ESP_OK && !solar_os_controller_count());
    assert(solar_os_robot_start()==ESP_OK && solar_os_controller_count()==1);
    /* Failed stop and failed lease release both retain ownership for retry. */
    fail_coast=true;
    assert(solar_os_robot_stop()!=ESP_OK && !workers && leases==2);
    assert(solar_os_controller_find("model_wheel",&controller)==ESP_OK && controller.faulted && controller.last_error==ESP_FAIL);
    assert(solar_os_robot_joint_command("model_wheel",1)==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_model_unload()==ESP_ERR_INVALID_STATE);
    fail_coast=false; fail_release=true;
    assert(solar_os_robot_stop()==ESP_ERR_INVALID_STATE && leases==2 && provider_allocations==loaded);
    assert(solar_os_robot_model_unload()==ESP_ERR_INVALID_STATE);
    fail_release=false;
    assert(solar_os_robot_stop()==ESP_OK && leases==1 && !solar_os_robot_joint_count());
    assert(!solar_os_controller_count());
    assert(solar_os_robot_start()==ESP_OK && workers==1);
    assert(solar_os_robot_stop()==ESP_OK && !workers);
    /* The OS registry is shared: conflicts/exhaustion preserve its other owners. */
    assert(solar_os_controller_create("model_wheel",SOLAR_OS_CONTROLLER_PID)==ESP_OK);
    assert(solar_os_robot_start()==ESP_ERR_INVALID_STATE && !workers && solar_os_controller_count()==1);
    assert(solar_os_controller_find("model_wheel",&controller)==ESP_OK && !*controller.owner);
    assert(solar_os_controller_delete("model_wheel")==ESP_OK);
    for(unsigned i=0;i<SOLAR_OS_CONTROLLER_MAX;++i) {
        char name[20];snprintf(name,sizeof(name),"existing_%u",i);
        assert(solar_os_controller_create(name,SOLAR_OS_CONTROLLER_PID)==ESP_OK);
    }
    assert(solar_os_robot_start()==ESP_ERR_NO_MEM && !workers && solar_os_controller_count()==SOLAR_OS_CONTROLLER_MAX);
    assert(!solar_os_robot_joint_count());
    for(unsigned i=0;i<SOLAR_OS_CONTROLLER_MAX;++i) {
        char name[20];snprintf(name,sizeof(name),"existing_%u",i);
        assert(solar_os_controller_delete(name)==ESP_OK);
    }
    /* Name conflicts leave independent controllers untouched. */
    assert(solar_os_robot_joint_create("model_wheel",SOLAR_OS_ROBOT_MOTOR_VELOCITY,"python")==ESP_OK);
    assert(solar_os_robot_start()==ESP_ERR_INVALID_STATE && leases==2);
    assert(solar_os_robot_joint_status("model_wheel",&s)==ESP_OK);
    assert(solar_os_robot_stop()==ESP_OK && solar_os_robot_joint_count()==1);
    assert(solar_os_robot_release_owner("python")==ESP_OK);
    assert(solar_os_robot_model_unload()==ESP_OK && !leases);
    /* Left enables, right fails resolution: join and release left as well. */
    assert(solar_os_robot_model_load_file(ROBOT_MODEL_FIXTURE,error,sizeof(error))==ESP_OK);
    assert(solar_os_robot_start()==ESP_ERR_NOT_FOUND);
    assert(!workers && leases==1 && !solar_os_robot_joint_count());
    assert(!solar_os_controller_count());
    assert(solar_os_motor_drive("left",0)==ESP_OK && solar_os_encoder_reset("left_enc")==ESP_OK);
    const solar_os_motor_ops_t mo={.status=hw_status,.drive=hw_drive,.coast=hw_coast};
    const solar_os_motor_registration_t mr={.name="right",.driver="fake",.ops=&mo};
    const solar_os_encoder_ops_t eo={.read=hw_read,.reset=hw_reset};
    const solar_os_encoder_registration_t er={.name="right_enc",.driver="fake",.mode=SOLAR_OS_ENCODER_MODE_X1,.ops=&eo};
    assert(solar_os_motor_register(&mr)==ESP_OK && solar_os_encoder_register(&er)==ESP_OK);
    assert(solar_os_robot_joint_create("independent",SOLAR_OS_ROBOT_MOTOR_VELOCITY,"python")==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK && workers==2 && leases==4 && solar_os_robot_joint_count()==3);
    assert(solar_os_controller_count()==2);
    assert(solar_os_robot_joint_status("right_wheel_joint",&s)==ESP_OK && s.state==SOLAR_OS_ROBOT_WAITING);
    assert(s.config.velocity_limit==3 && s.config.command_timeout_ms==150 && s.config.kp==0.04f);
    assert(solar_os_robot_stop()==ESP_OK && !workers && leases==2 && solar_os_robot_joint_count()==1);
    assert(!solar_os_controller_count());
    assert(solar_os_robot_joint_status("independent",&s)==ESP_OK);
    assert(solar_os_robot_release_owner("python")==ESP_OK && leases==1);
    assert(solar_os_motor_unregister("right")==ESP_OK && solar_os_encoder_unregister("right_enc")==ESP_OK);
    assert(solar_os_robot_model_unload()==ESP_OK && !leases);
}

#include "diff_drive_integration_test.inc"

static esp_err_t model_sensor_read(void *ctx,const solar_os_stream_read_options_t *options,float *value)
{ (void)ctx;(void)options;*value=0;return ESP_OK; }

static void legacy_model_test(void)
{
    const solar_os_robot_api_v3_t *current=provider;
    solar_os_robot_api_v3_t legacy=*current;
    legacy.struct_size=offsetof(solar_os_robot_api_v3_t,model_device);
    legacy.model_device=NULL;legacy.model_device_frame=NULL;
    provider=&legacy;
    const char *xml="<robot name='legacy'><link name='base'/></robot>";
    assert(solar_os_robot_model_load_xml(xml,strlen(xml),NULL,0)==ESP_OK);
    solar_os_robot_model_info_t info;
    assert(solar_os_robot_model_get_info(&info)==ESP_OK && !strcmp(info.name,"legacy"));
    char frame[64];solar_os_robot_model_device_t device;
    assert(solar_os_robot_model_frame("imu0",frame,sizeof(frame))==ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_robot_model_get_device(0,&device)==ESP_ERR_NOT_SUPPORTED);
    assert(solar_os_robot_model_unload()==ESP_OK);
    legacy=*current;
    legacy.struct_size=SOLAR_OS_ROBOT_MODEL_DEVICE_API_SIZE;
    assert(solar_os_robot_model_load_xml(model_velocity_fixture,strlen(model_velocity_fixture),NULL,0)==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK);
    solar_os_stream_info_t stream;
    assert(solar_os_stream_get_info("robot.joint.model_wheel.command",&stream)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_joint_command("model_wheel",0)==ESP_OK);
    assert(solar_os_robot_stop()==ESP_OK && solar_os_robot_model_unload()==ESP_OK);
    legacy.struct_size=SOLAR_OS_ROBOT_JOINT_COMMAND_API_SIZE;
    assert(solar_os_robot_model_load_xml(model_velocity_fixture,strlen(model_velocity_fixture),NULL,0)==ESP_OK);
    assert(solar_os_robot_start()==ESP_OK);
    assert(solar_os_stream_get_info("robot.joint.model_wheel.command",&stream)==ESP_OK);
    assert(solar_os_stream_get_info("robot.joint.model_wheel.position",&stream)==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_stop()==ESP_OK && solar_os_robot_model_unload()==ESP_OK);
    provider=current;
}

int main(void)
{
    setup();
    const solar_os_native_robot_joints_api_v1_t *joint_api = solar_os_native_motion_get_service(
        SOLAR_OS_NATIVE_ROBOT_JOINTS_SERVICE, SOLAR_OS_NATIVE_ROBOT_JOINTS_ABI, sizeof(*joint_api));
    const solar_os_native_robot_model_api_v1_t *models = solar_os_native_motion_get_service(
        SOLAR_OS_NATIVE_ROBOT_MODEL_SERVICE, SOLAR_OS_NATIVE_ROBOT_MODEL_ABI, sizeof(*models));
    assert(joint_api && models);
    standalone_controllers_test();
    model_parameter_transaction_test();
    char error[128];
    uint32_t handles[SOLAR_OS_ROBOT_MODEL_MAX], extra = 0;
    const char *minimal="<robot name='minimal'><link name='root'/></robot>";
    for (unsigned i=0;i<SOLAR_OS_ROBOT_MODEL_MAX;++i)
        assert(provider->model_load(minimal,strlen(minimal),&handles[i],error,sizeof(error))==OK);
    unsigned held_allocations=provider_allocations;
    assert(provider->model_load(minimal,strlen(minimal),&extra,error,sizeof(error))==SOLAR_OS_NATIVE_ERROR_NO_MEMORY);
    assert(!extra && provider_allocations==held_allocations);
    for (unsigned i=0;i<SOLAR_OS_ROBOT_MODEL_MAX;++i) {
        assert(provider->model_close(handles[i])==OK);
        assert(provider->model_close(handles[i])==MISSING);
    }
    assert(!provider_allocations);
    fail_release=true;
    assert(models->load_xml("<bad/>", 6, error, sizeof(error)) != SOLAR_OS_NATIVE_OK && leases == 1 && !provider_allocations);
    fail_release=false;
    assert(models->unload() == SOLAR_OS_NATIVE_OK && !leases);
    assert(models->load_file(ROBOT_MODEL_FIXTURE, error, sizeof(error)) == SOLAR_OS_NATIVE_OK && leases == 1);
    assert(solar_os_robot_engine_shutdown()==STATE);
    solar_os_robot_model_info_t mi;
    assert(models->info(&mi) == SOLAR_OS_NATIVE_OK && mi.links == 6 && mi.joints == 5);
    char sensor_frame[64]; solar_os_robot_model_device_t sensor;
    assert(solar_os_robot_model_get_device(0,&sensor)==ESP_OK && !strcmp(sensor.name,"imu0"));
    assert(solar_os_robot_model_frame("imu0",sensor_frame,sizeof(sensor_frame))==ESP_OK && !strcmp(sensor_frame,"imu_link"));
    solar_os_stream_driver_t sensor_stream={.info={.id="test.sensor",.provider="test",.device="imu0",.format="f32",
        .type=SOLAR_OS_STREAM_TYPE_SCALAR,.direction=SOLAR_OS_STREAM_DIRECTION_SOURCE},.read_scalar=model_sensor_read};
    assert(solar_os_stream_register(&sensor_stream)==ESP_OK);
    assert(solar_os_robot_model_frame("test.sensor",sensor_frame,sizeof(sensor_frame))==ESP_OK && !strcmp(sensor_frame,"imu_link"));
    assert(solar_os_stream_unregister("test.sensor")==ESP_OK);
    assert(solar_os_robot_model_frame("test.sensor",sensor_frame,sizeof(sensor_frame))==ESP_ERR_NOT_FOUND);
    assert(solar_os_robot_model_load_xml("<bad/>",6,error,sizeof(error))!=ESP_OK && *error);
    assert(solar_os_robot_model_get_info(&mi)==ESP_OK && !strcmp(mi.name,"solbot") && leases==1);
    const char *positions[]={"left_wheel_joint","right_wheel_joint"};float values[]={0,0};
    assert(solar_os_robot_model_update(positions,values,2)==ESP_OK);
    solar_os_robot_transform_t transform;
    assert(solar_os_robot_model_transform("right_wheel_link","left_wheel_link",&transform)==ESP_OK);
    assert(fabsf(transform.translation[1]-.0701282f)<1e-6f);
    /* Reload leaves no old model allocations or extra leases. */
    unsigned model_allocations=provider_allocations;
    assert(solar_os_robot_model_load_file(ROBOT_MODEL_FIXTURE,error,sizeof(error))==ESP_OK);
    assert(provider_allocations==model_allocations && leases==1 && !workers);
    fail_release=true;
    assert(models->unload() == SOLAR_OS_NATIVE_ERROR_INVALID_STATE && leases == 1 && !provider_allocations);
    fail_release=false;
    assert(models->unload() == SOLAR_OS_NATIVE_OK && !leases);
    assert(models->transform("base_link", "base_link", &transform) == SOLAR_OS_NATIVE_ERROR_NOT_FOUND);
    assert(joint_api->create("wheel", SOLAR_OS_ROBOT_MOTOR_VELOCITY, "python") == SOLAR_OS_NATIVE_OK && leases == 1);
    assert(joint_api->count() == 1);
    assert(solar_os_robot_joint_configure("wheel","ppr",7)==ESP_OK);
    assert(solar_os_robot_joint_configure("wheel","gear_ratio",30)==ESP_OK);
    assert(solar_os_robot_joint_bind_motor("wheel","left","left_enc")==ESP_OK);
    assert(joint_api->set_enabled("wheel", true) == SOLAR_OS_NATIVE_OK && workers == 1);
    /* Loading a description never touches active joint claims/workers. */
    assert(solar_os_robot_model_load_file(ROBOT_MODEL_FIXTURE,error,sizeof(error))==ESP_OK && workers==1 && leases==2);
    assert(solar_os_robot_model_unload()==ESP_OK && workers==1 && leases==1);
    assert(solar_os_motor_drive("left",.3f)==ESP_ERR_INVALID_STATE);
    assert(solar_os_encoder_reset("left_enc")==ESP_ERR_INVALID_STATE);
    assert(solar_os_motor_unregister("left")==ESP_ERR_INVALID_STATE);
    assert(solar_os_encoder_unregister("left_enc")==ESP_ERR_INVALID_STATE);
    assert(solar_os_robot_joint_command("wheel",1)==ESP_OK);
    time_value+=20000;encoder_count=1;
    lock();for(unsigned i=0;i<SOLAR_OS_ROBOT_JOINT_MAX;++i) if(joints[i]) cycle(joints[i]);unlock();
    solar_os_robot_joint_info_v3_t s;
    assert(solar_os_robot_joint_status("wheel",&s)==ESP_OK && s.velocity_valid && s.sample_us==time_value);
    fail_coast=true;
    assert(solar_os_robot_release_owner("python")!=ESP_OK && leases==1 && !workers);
    assert(solar_os_motor_drive("left",.3f)==ESP_ERR_INVALID_STATE);
    fail_coast=false;fail_release=true;
    assert(solar_os_robot_joint_close("wheel")==ESP_ERR_INVALID_STATE && leases==1 && !provider_allocations);
    fail_release=false;
    assert(solar_os_robot_joint_close("wheel")==ESP_OK && !leases);
    assert(solar_os_motor_drive("left",0)==ESP_OK && solar_os_encoder_reset("left_enc")==ESP_OK);
    model_controllers_test();
    model_feedback_test();
    model_servo_test();
    joint_command_stream_test();
    manual_servo_command_stream_test();
    diff_drive_integration_test();
    legacy_model_test();
    teardown();
    puts("robot integration: native device ABI, claims, encoder scaling, frontend leases and cleanup retry passed");
    return 0;
}
