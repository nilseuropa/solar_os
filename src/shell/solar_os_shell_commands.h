#pragma once

#include "solar_os.h"
#include "solar_os_config.h"

#if SOLAR_OS_PACKAGE_SERVICE_RADIO
#include "solar_os_native_radio_abi.h"

typedef struct {
    int64_t deadline_us;
    uint32_t sleeps;
    char name[SOLAR_OS_RADIO_NAME_MAX];
    char code[5];
    bool next_command;
} solar_os_shell_antenna_prompt_t;
#endif

#if SOLAR_OS_PACKAGE_APP_CC
void solar_os_shell_cmd_cc(solar_os_context_t *ctx, int argc, char **argv);
#endif

#if SOLAR_OS_PACKAGE_APP_GIT
void solar_os_shell_cmd_git(solar_os_context_t *ctx, int argc, char **argv);
#endif

void solar_os_shell_cmd_apps(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_APP_AGENT
void solar_os_shell_cmd_agent(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_adc(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_dpad(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_audio(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_battery(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_CAN_TWAI
void solar_os_shell_cmd_can(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_CAMERA
void solar_os_shell_cmd_camera(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_USB_HOST
void solar_os_shell_cmd_usb(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_INFERENCE
void solar_os_shell_cmd_model(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_PIPELINE
void solar_os_shell_cmd_pipeline(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_ble(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_board(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_clear(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_cd(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_ls(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_tree(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_cat(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_daq(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_date(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_deepsleep(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_shutdown(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_df(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_display(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_screen_keyboard(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_dlp(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_help(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_APP_EMAIL
void solar_os_shell_cmd_email(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_APP_RTSP
void solar_os_shell_cmd_rtsp_auth(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_APP_CONTACTS
void solar_os_shell_cmd_contacts(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_CONTROLS
void solar_os_shell_cmd_control(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_CONTROLLERS
void solar_os_shell_cmd_controller(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ROBOT
void solar_os_shell_cmd_robot(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_OSC
void solar_os_shell_cmd_osc(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_JOB_PLUMB
void solar_os_shell_cmd_plumb(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_APP_CHAT
void solar_os_shell_cmd_messages(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_outbox(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ENGINES
void solar_os_shell_cmd_engine(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_EXPANSION
void solar_os_shell_cmd_expansion(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_GNSS
void solar_os_shell_cmd_gnss(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_HAPTIC
void solar_os_shell_cmd_haptic(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MOTOR
void solar_os_shell_cmd_motor(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_ENCODER
void solar_os_shell_cmd_encoder(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_CHARGER
void solar_os_shell_cmd_charger(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_IMU
void solar_os_shell_cmd_imu(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NFC
void solar_os_shell_cmd_nfc(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_gpio(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_SC2
void solar_os_shell_cmd_sc2(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_GATEWAY
void solar_os_shell_cmd_irc(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_gateway(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_humidity(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_i2c(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_identity(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_input(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_gesture(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_APP_INBOX
void solar_os_shell_cmd_inbox(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_led(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_job(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_jobs(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_log(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES
void solar_os_shell_cmd_load(solar_os_context_t *ctx, int argc, char **argv);
bool solar_os_shell_try_native_module(solar_os_context_t *ctx,
                                      int argc,
                                      char **argv,
                                      bool *matched);
#if SOLAR_OS_PACKAGE_SERVICE_PLAYGROUND
esp_err_t solar_os_shell_run_livescript(solar_os_context_t *ctx, char *script);
esp_err_t solar_os_shell_run_playground_elf(solar_os_context_t *ctx,
    const char *path, int argc, char **argv);
#endif
#endif
void solar_os_shell_cmd_man(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_mem(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_JOB_MIDI
void solar_os_shell_cmd_midi(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_MODEM
void solar_os_shell_cmd_modem(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_mkdir(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_rm(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_mv(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_cp(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_MQTT
void solar_os_shell_cmd_mqtt(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NETWORK
void solar_os_shell_cmd_network(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_EXPANSION_NEOPIXEL
void solar_os_shell_cmd_neopixel(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_NET
void solar_os_shell_cmd_netscan(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_ntp(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_nvs(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_onewire(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_ota(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_NET
void solar_os_shell_cmd_ping(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_pkg(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_port(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_power(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_pwm(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_servo(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_RADIO
solar_os_shell_antenna_prompt_t *solar_os_shell_antenna_prompt(solar_os_context_t *ctx);
void solar_os_shell_cmd_radio(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_JOB_SPEECHD
void solar_os_shell_cmd_say(solar_os_context_t *ctx, int argc, char **argv);
bool solar_os_shell_speech_file_event(solar_os_context_t *ctx,
                                      const solar_os_event_t *event);
bool solar_os_shell_speech_file_active(
    const solar_os_shell_session_t *session);
void solar_os_shell_speech_file_session_destroyed(
    const solar_os_shell_session_t *session);
#endif
void solar_os_shell_cmd_rtc(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_schedule(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_LINK
void solar_os_shell_cmd_link(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_JOB_POCSAG
void solar_os_shell_cmd_pocsag(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_ramfs(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_disk(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_ESPNOW
void solar_os_shell_cmd_espnow(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_setterm(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_sleep(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_suspend(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_RESOURCES && SOLAR_OS_PACKAGE_SERVICE_SPI
void solar_os_shell_cmd_spi(solar_os_context_t *ctx, int argc, char **argv);
#endif
#if SOLAR_OS_PACKAGE_SERVICE_SSH
void solar_os_shell_cmd_sshkey(solar_os_context_t *ctx, int argc, char **argv);
#endif
void solar_os_shell_cmd_status(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_stream(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_stream_echo(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_stream_write(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_temperature(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_time(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_top(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_xfer(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_uart(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_zip(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_unzip(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_uptime(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_version(solar_os_context_t *ctx, int argc, char **argv);
void solar_os_shell_cmd_wifi(solar_os_context_t *ctx, int argc, char **argv);
#if SOLAR_OS_PACKAGE_SERVICE_WIREGUARD
void solar_os_shell_cmd_wireguard(solar_os_context_t *ctx, int argc, char **argv);
#endif
