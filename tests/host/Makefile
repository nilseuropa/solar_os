CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror

ROOT := ../..
override CFLAGS += -idirafter $(ROOT)/include
WRITER_DIR := $(ROOT)/src/apps
GAMEBOY_DIR := $(ROOT)/modules/gameboy/main
TARGETS := writer_buffer_test writer_files_test file_shortcuts_test sketch_canvas_test launcher_layout_test display_layout_test gfx_icons_test text_search_test doc_layout_test shell_parse_test shell_launch_test shell_line_test shell_completion_test shell_diag_test shell_startup_policy_test scheduler_test schedule_test script_lifecycle_test app_file_types_test gameboy_support_test storage_mounts_test json_scan_test native_elf_test keys_test input_test unistroke_test graffiti_test board_caps_test hid_keyboard_report_test ble_keyboard_scan_policy_test ps2_keyboard_test ps2_mouse_test cardkb_codec_test inputronic_keyboard_test matrix_keyboard_test input_keymap_service_test cl32_keyboard_test battery_service_test battery_trend_test charger_service_test sensors_service_test midi_codec_test midi_service_test parameters_test controls_test osc_test dsp_test stream_test resources_test gpio_controller_test expansion_registry_test expansion_command_test audio_codec_test webradio_catalog_test gif_decode_stack_test nvs_backup_test agent_reference_test manual_external_metadata_test terminal_geometry_test app_exit_result_test terminal_preferences_test tui_widgets_test wireguard_crypto_test meshcore_channel_key_test meshcore_stream_codec_test meshcore_ble_protocol_test link_repeater_test time_timezone_test rtc_service_test rtc_pcf85063_test ubx_test gnss_service_test modem_service_test haptic_service_test imu_service_test bhi260ap_codec_test qmi8658_test drv2605_test bq25896_test axp2101_test max17048_test mgc3130_test sim7670_test xl9555_test m5ioe1_test m5pm1_test rtc_rx8130_test st25r3916_test nfc_service_test

MANUAL_GENERATED_DIR := generated/solar_os
MANUAL_GENERATED_HEADER := $(MANUAL_GENERATED_DIR)/solar_os_manual_data.h
KEYMAP_GENERATED_HEADERS := $(addprefix $(MANUAL_GENERATED_DIR)/,solar_os_tca8418_keymap_generated.h solar_os_inputronic_keymap_generated.h solar_os_pager_keymap_generated.h)
KEYMAP_INPUTS := $(wildcard $(ROOT)/keymaps/profiles/*.json) $(ROOT)/scripts/generate_keymaps.py $(ROOT)/scripts/solaros_keymap.py $(ROOT)/scripts/solaros_keymap_build.py
KEYBOARD_LAYOUTS_HEADER := $(MANUAL_GENERATED_DIR)/solar_os_keyboard_layouts_generated.h
KEYBOARD_LAYOUT_INPUTS := $(wildcard $(ROOT)/keymaps/layouts/*.json) $(ROOT)/scripts/compile_keyboard_layouts.py $(ROOT)/scripts/generate_keyboard_layouts.py $(ROOT)/src/services/solar_os_keyboard_layout.h

.PHONY: all test clean

TARGETS += file_search_test
TARGETS += lr11xx_test lr11xx_service_test
TARGETS += usb_hid_input_test usb_hid_keyboard_report_test usb_hid_mouse_report_test usb_hid_joystick_report_test usb_service_test usb_service_no_cdc_test cdc_lifecycle_test
TARGETS += usb_service_serial_test
TARGETS += usb_service_storage_test
TARGETS += usb_service_vbus_test
TARGETS += usb_service_boot_off_test
TARGETS += storage_usb_mounts_test
TARGETS += ps2_keyboard_job_test
TARGETS += syntax_test

USB_HID_CODEC_SOURCES := $(ROOT)/src/drivers/usb_hid_report.c $(ROOT)/src/drivers/usb_hid_keyboard_report.c $(ROOT)/src/drivers/usb_hid_mouse_report.c $(ROOT)/src/drivers/usb_hid_joystick_report.c
USB_HID_CODEC_HEADERS := $(wildcard $(ROOT)/src/drivers/usb_hid*report.h)

usb_hid_keyboard_report_test: usb_hid_keyboard_report_test.c $(USB_HID_CODEC_SOURCES) $(USB_HID_CODEC_HEADERS) usb_leonardo_fixture.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers $(filter %.c,$^) -o $@

usb_hid_mouse_report_test: usb_hid_mouse_report_test.c $(USB_HID_CODEC_SOURCES) $(USB_HID_CODEC_HEADERS) usb_receiver_fixture.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers $(filter %.c,$^) -o $@

usb_hid_joystick_report_test: usb_hid_joystick_report_test.c $(USB_HID_CODEC_SOURCES) $(USB_HID_CODEC_HEADERS) usb_joystick_fixture.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers $(filter %.c,$^) -o $@

cdc_lifecycle_test: cdc_lifecycle_test.c $(ROOT)/src/services/solar_os_cdc.c $(ROOT)/src/services/solar_os_port.c $(ROOT)/src/services/solar_os_resources.c $(ROOT)/src/services/solar_os_native_usb.c $(ROOT)/include/solar_os_native_usb_abi.h $(wildcard usb_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -DSOLAR_OS_BOARD_HAS_CDC=1 -DSOLAR_OS_BOARD_HAS_USB_HOST=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_CDC=1 -DSOLAR_OS_PACKAGE_SERVICE_RESOURCES=1 -include compat.h -Iusb_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services $(filter %.c,$^) -o $@

usb_hid_input_test: usb_hid_input_test.c input_test.c $(KEYBOARD_LAYOUTS_HEADER) $(ROOT)/src/services/solar_os_usb_hid_input.c $(ROOT)/src/services/solar_os_usb_hid_input.h $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c $(USB_HID_CODEC_SOURCES) $(USB_HID_CODEC_HEADERS) usb_receiver_fixture.h usb_joystick_fixture.h usb_leonardo_fixture.h
	$(CC) $(CFLAGS) -include compat.h -I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		usb_hid_input_test.c $(ROOT)/src/services/solar_os_usb_hid_input.c \
		$(ROOT)/src/services/solar_os_input.c $(USB_HID_CODEC_SOURCES) \
		$(ROOT)/src/services/solar_os_keys.c -o $@

USB_SERVICE_BOARD_SOURCES := $(ROOT)/src/board/solar_os_board_usb.c
USB_SERVICE_BOARD_HEADERS := $(ROOT)/src/board/solar_os_board_usb.h $(ROOT)/src/drivers/usb_phy_port.h
USB_SERVICE_TARGETS := usb_service_test usb_service_no_cdc_test usb_service_boot_off_test \
    usb_service_storage_test usb_service_serial_test usb_service_vbus_test
$(USB_SERVICE_TARGETS): CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_USB_HOST=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_CDC=SOLAR_OS_BOARD_HAS_CDC
$(USB_SERVICE_TARGETS): $(ROOT)/src/services/solar_os_native_usb.c $(ROOT)/include/solar_os_native_usb_abi.h $(ROOT)/include/solar_os_native_usb_serial_abi.h

usb_service_boot_off_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS) $(wildcard usb_stubs/driver/*.h)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=1 -DSOLAR_OS_BOARD_USB_DEFAULT_OFF=1 \
		-include compat.h -Iusb_stubs -I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		-I$(ROOT)/src/board $(filter %.c,$^) -o $@

usb_service_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(ROOT)/src/drivers/usb_host_port.h $(USB_HID_CODEC_HEADERS) $(wildcard usb_stubs/*.h usb_stubs/freertos/*.h) $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=1 -include compat.h -Iusb_stubs -I. \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services -I$(ROOT)/src/board $(filter %.c,$^) -o $@

usb_service_no_cdc_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(ROOT)/src/drivers/usb_host_port.h $(USB_HID_CODEC_HEADERS) $(wildcard usb_stubs/*.h usb_stubs/freertos/*.h) $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=0 -include compat.h -Iusb_stubs -I. \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services -I$(ROOT)/src/board $(filter %.c,$^) -o $@

usb_service_storage_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_STORAGE=1 -include compat.h -Iusb_stubs -I. \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services -I$(ROOT)/src/board $(filter %.c,$^) -o $@

usb_service_serial_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_STORAGE=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_SERIAL=1 -include compat.h -Iusb_stubs -I. \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services -I$(ROOT)/src/board $(filter %.c,$^) -o $@

usb_service_vbus_test: usb_service_test.c $(ROOT)/src/services/solar_os_usb.c $(ROOT)/src/services/solar_os_resources.c $(USB_SERVICE_BOARD_SOURCES) $(USB_SERVICE_BOARD_HEADERS) $(wildcard usb_stubs/driver/*.h)
	$(CC) $(CFLAGS) -DCONFIG_PM_ENABLE=1 -DSOLAR_OS_BOARD_HAS_CDC=0 -DSOLAR_OS_PACKAGE_SERVICE_USB_STORAGE=1 -DSOLAR_OS_PACKAGE_SERVICE_USB_SERIAL=1 \
		-DSOLAR_OS_BOARD_PIN_USB_VBUS_EN=18 -DSOLAR_OS_BOARD_USB_VBUS_ACTIVE_LEVEL=1 \
		-include compat.h -Iusb_stubs -I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		-I$(ROOT)/src/board $(filter %.c,$^) -o $@

TARGETS += can_twai_test
TARGETS += doc_memory_test doc_list_test
TARGETS += paged_array_test

paged_array_test: paged_array_test.c doc_test_support.c $(ROOT)/src/services/solar_os_paged_array.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services $^ -o $@

TARGETS += input_route_test screen_keyboard_layout_test display_layer_test screen_keyboard_job_test
TARGETS += gpio_matrix_test

gpio_matrix_test: gpio_matrix_test.c $(wildcard $(ROOT)/src/services/solar_os_gpio_matrix*) $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) gpio_matrix_stubs/keyboard_button.h
	$(CC) $(CFLAGS) -include compat.h -Igpio_matrix_stubs -Iinputronic_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) gpio_matrix_test.c \
		$(ROOT)/src/services/solar_os_input_keymap.c $(ROOT)/src/services/solar_os_input_keymap_mapper.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c $(CJSON_DIR)/cJSON.c -lm -o $@

screen_keyboard_job_test: screen_keyboard_job_test.c $(ROOT)/src/services/solar_os_screen_keyboard_layout.c $(ROOT)/src/jobs/solar_os_screen_keyboard_job.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -ffunction-sections -fdata-sections -I$(ROOT)/components/u8g2/src/clib -I. -I$(ROOT)/src -I$(ROOT)/src/jobs -I$(ROOT)/src/services -I$(ROOT)/src/shell screen_keyboard_job_test.c $(ROOT)/src/services/solar_os_screen_keyboard_layout.c -Wl,--gc-sections -o $@

screen_keyboard_layout_test: screen_keyboard_layout_test.c $(ROOT)/src/services/solar_os_screen_keyboard_layout.c
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services $^ -o $@

display_layer_test: display_layer_test.c $(ROOT)/src/services/solar_os_display_layer.c
	$(CC) $(CFLAGS) -include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/components/u8g2/src/clib $^ -o $@

TARGETS += gesture_command_test

can_twai_test: can_twai_test.c $(ROOT)/src/drivers/can_twai.c $(ROOT)/src/services/solar_os_can.c $(wildcard can_stubs/driver/*.h)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ican_stubs -Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services $(filter %.c,$^) -o $@

TARGETS += reticulum_hdlc_test lxmf_format_test lxmf_stamp_test reticulum_lora_frame_test
TARGETS += ble_service_test ble_multi_peer_test ble_nimble_test ble_hid_test ble_lua_bindings_test ble_server_test ble_coc_test
TARGETS += input_action_match_test gesture_completion_test touch_gesture_test keyboard_layout_test
TARGETS += input_keymap_layout_test
TARGETS += qemu_input_test
TARGETS += epd_ssd1685_test ssd1685_expansion_test
TARGETS += epd_ssd1680_test ssd1680_expansion_test
TARGETS += gc9a01_expansion_test
TARGETS += epd_ssd1677_test epd_uc8179_test uc8179_expansion_test epd_uc8279_test uc8279_expansion_test
TARGETS += ssd1677_expansion_test
TARGETS += epd_ssd2677_test ssd2677_expansion_test terminal_preferences_sticky_test
TARGETS += epd_sticky_identify_test sticky_display_test
TARGETS += epd_it8951_test
TARGETS += sy6974_test
TARGETS += sy6974_service_test

sy6974_service_test: sy6974_service_test.c $(ROOT)/src/drivers/sy6974.c $(ROOT)/src/services/solar_os_sy6974.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ie1003_stubs -Iepd_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services $^ -o $@

sy6974_test: sy6974_test.c $(ROOT)/src/drivers/sy6974.c $(ROOT)/src/drivers/sy6974.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers sy6974_test.c $(ROOT)/src/drivers/sy6974.c -o $@
TARGETS += cl32_display_identify_test cl32_display_test
TARGETS += frontlight_pwm_test epd_xteink_identify_test x4pro_expansion_test
TARGETS += pwm_servo_test pwm_provider_test
SERVO_STREAM_SOURCES := $(ROOT)/src/services/solar_os_stream.c motion_endpoint_clock.c
SERVO_STREAM_HEADERS := $(ROOT)/src/services/solar_os_stream.h $(ROOT)/src/services/solar_os_servo_stream.inc
pwm_servo_test pwm_provider_test pca9685_expansion_test: $(SERVO_STREAM_SOURCES) $(SERVO_STREAM_HEADERS)
TARGETS += pca9685_test pca9685_expansion_test
TARGETS += drv8830_test
TARGETS += motor_service_test
TARGETS += controller_math_test controller_tuning_test controllers_test
TARGETS += parameters_concurrency_test
TARGETS += robot_joint_test
TARGETS += robot_integration_test
TARGETS += robot_model_test
ROBOT_MODEL_SOURCES := $(ROOT)/modules/robot/main/model.c $(ROOT)/modules/robot/main/transform.c
ROBOT_DRIVE_HEADERS := $(ROOT)/include/solar_os_robot_diff_drive.h $(ROOT)/modules/robot/main/diff_drive.inc $(ROOT)/src/services/solar_os_robot_diff_drive.inc
robot_model_test robot_joint_test robot_integration_test: $(ROBOT_DRIVE_HEADERS)
MOTION_ENDPOINT_HEADERS := $(wildcard $(ROOT)/src/services/solar_os_encoder_endpoints.inc $(ROOT)/src/services/solar_os_motor_endpoints.inc $(ROOT)/src/services/solar_os_controllers_bound.inc $(ROOT)/src/services/solar_os_controller_stream.inc) $(ROOT)/include/solar_os_native_motion_abi.h $(ROOT)/include/solar_os_native_controllers_abi.h $(ROOT)/src/services/solar_os_stream.h
MOTION_ENDPOINT_SOURCES := $(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_parameters.c motion_endpoint_clock.c
ROBOT_CONTROLLER_SOURCES := $(ROOT)/src/services/solar_os_controllers.c $(ROOT)/src/services/solar_os_controller_tuning.c $(ROOT)/src/services/solar_os_native_controllers.c $(MOTION_ENDPOINT_SOURCES)
ROBOT_CONTROLLER_HEADERS := $(ROOT)/include/solar_os_native_controllers_abi.h $(ROOT)/src/services/solar_os_controllers.h $(ROOT)/src/services/solar_os_controller_tuning.h $(ROOT)/src/services/solar_os_native_controllers.h

robot_model_test: robot_model_test.c $(ROBOT_MODEL_SOURCES) $(ROOT)/include/solar_os_robot_model.h $(ROOT)/modules/robot/main/joint_config.h
	$(CC) $(CFLAGS) -I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/modules/robot/main $(filter %.c,$^) -lm -o $@

robot_integration_test: robot_integration_test.c $(ROOT)/modules/robot/main/robot.c $(ROOT)/src/services/solar_os_controller_math.c $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_encoder.c $(ROOT)/src/services/solar_os_native_motion.c $(ROOT)/src/services/solar_os_robot.c $(ROBOT_MODEL_SOURCES) $(ROBOT_CONTROLLER_SOURCES) $(ROOT)/modules/robot/main/joint_config.h $(ROOT)/include/solar_os_robot_abi.h robot_controller_stubs.inc
robot_integration_test: $(ROBOT_CONTROLLER_HEADERS)
robot_integration_test: diff_drive_integration_test.inc
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Irobot_stubs -Ipwm_stubs -I. -I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services robot_integration_test.c $(filter-out robot_integration_test.c $(ROOT)/modules/robot/main/robot.c,$(filter %.c,$^)) -pthread -lm -o $@

robot_joint_test: robot_joint_test.c $(ROOT)/modules/robot/main/robot.c $(ROOT)/include/solar_os_robot_abi.h $(ROOT)/modules/robot/main/joint_config.h $(ROOT)/src/services/solar_os_controller_math.c $(ROBOT_MODEL_SOURCES) $(ROBOT_CONTROLLER_SOURCES) $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_encoder.c robot_controller_stubs.inc
robot_joint_test: $(ROBOT_CONTROLLER_HEADERS)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipwm_stubs -I. -I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services robot_joint_test.c $(ROOT)/src/services/solar_os_controller_math.c $(ROBOT_MODEL_SOURCES) $(ROBOT_CONTROLLER_SOURCES) $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_encoder.c -pthread -lm -o $@

parameters_concurrency_test: parameters_concurrency_test.c $(ROOT)/src/services/solar_os_parameters.c $(ROOT)/src/services/solar_os_parameters.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipwm_stubs -I. -I$(ROOT)/src/services $(filter %.c,$^) -pthread -lm -o $@

controller_math_test: controller_math_test.c $(ROOT)/src/services/solar_os_controller_math.c $(ROOT)/src/services/solar_os_controller_math.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@

controllers_test: controllers_test.c $(ROOT)/src/services/solar_os_controllers.c $(ROOT)/src/services/solar_os_controller_math.c $(ROOT)/src/services/solar_os_controller_tuning.c $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_encoder.c $(MOTION_ENDPOINT_SOURCES) $(ROOT)/src/services/solar_os_controllers.h $(ROOT)/src/services/solar_os_controller_tuning.h $(ROOT)/src/services/solar_os_controller_math.h $(ROOT)/src/services/solar_os_parameters.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipwm_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@
controllers_test: $(ROOT)/src/services/solar_os_native_controllers.c
controller_tuning_test: controller_tuning_test.c $(ROOT)/src/services/solar_os_controller_tuning.c $(ROOT)/src/services/solar_os_controller_tuning.h $(ROOT)/src/services/solar_os_controller_math.c
	$(CC) $(CFLAGS) -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@
controller_tuning_test controllers_test robot_joint_test robot_integration_test: $(ROOT)/src/services/solar_os_controller_autotuning.inc
TARGETS += encoder_service_test pcnt_encoder_test
TARGETS += ssd1306_named_bus_test
TARGETS += expansion_tui_test
TARGETS += gt911_test
TARGETS += sdmmc_expansion_test sdspi_expansion_test
TARGETS += axp2101_service_test
TARGETS += camera_service_test camera_expansion_test camera_expansion_default_drive_test camera_expansion_non_s3_test media_test mjpeg_test
TARGETS += http_server_test
TARGETS += rtspd_job_test rtspd_audio_only_test
TARGETS += rtsp_receiver_test
TARGETS += rtsp_client_test
TARGETS += rtsp_auth_test rtsp_auth_store_test
TARGETS += gfx_mono_raster_test
TARGETS += rgb565_raster_test
TARGETS += indexed_raster_test
TARGETS += rtspd_completion_test
TARGETS += script_media_test script_media_rtsp_test
TARGETS += raster_image_test
TARGETS += vision_test
TARGETS += inference_test inference_lua_bindings_test inference_schema_test
TARGETS += espdl_workers_test espdl_workers_single_test
TARGETS += tensor_image_test
TARGETS += tensor_image_lua_test
TARGETS += vision_lua_bindings_test
TARGETS += media_lua_bindings_test
TARGETS += messaging_service_test irc_protocol_test gateway_config_test link_messaging_test chat_settings_test meshcore_instances_test
TARGETS += messages_app_test
TARGETS += inbox_saved_history_test

inbox_saved_history_test: inbox_saved_history_test.c $(ROOT)/src/services/solar_os_inbox.c $(ROOT)/src/services/solar_os_inbox.h \
        $(ROOT)/src/services/solar_os_native_inbox.c $(ROOT)/include/solar_os_native_inbox_abi.h \
        $(ROOT)/src/services/generated/native_inbox_dispatch.inc
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_INBOX=1 -include compat.h \
		-ffunction-sections -fdata-sections -Imessaging_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$< $(ROOT)/src/services/solar_os_native_inbox.c -Wl,--gc-sections -o $@
TARGETS += nmea_test nmea_gnss_test gnss_output_test
TARGETS += sx1262_test
TARGETS += cw2017_test
TARGETS += rtc_pcf8563_test
TARGETS += rtc_ds3231_test
TARGETS += tab5_keyboard_test
TARGETS += i2c_buses_test
TARGETS += inmp441_test
TARGETS += epd_pixel_budget_test
TARGETS += epd_service_test
TARGETS += epd_scan_worker_test
TARGETS += epd_ssd1683_test epd_ssd1683_waveform_test
TARGETS += shell_table_test
TARGETS += font_packs_test keyboard_layout_switch_test
TARGETS += io_layout_test
TARGETS += io_layout_can_test
TARGETS += batmon_job_test
TARGETS += power_key_test power_key_wired_test power_key_input_test power_key_custom_test

shell_table_test: shell_table_test.c $(ROOT)/src/shell/solar_os_shell_io.c $(ROOT)/src/shell/solar_os_shell_io.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -ffunction-sections -fdata-sections \
		-include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/shell -I$(ROOT)/components/u8g2/src/clib \
		shell_table_test.c $(ROOT)/src/shell/solar_os_shell_io.c -Wl,--gc-sections -o $@

keyboard_layout_switch_test: keyboard_layout_switch_test.c input_test.c $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_input.h $(ROOT)/src/services/solar_os_keys.c $(KEYBOARD_LAYOUTS_HEADER) $(ROOT)/src/services/solar_os_input_route.inc
	$(CC) $(CFLAGS) -include compat.h -I. -Igenerated/solar_os -I$(ROOT)/src -I$(ROOT)/src/services \
		keyboard_layout_switch_test.c $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c -o $@

font_packs_test: font_packs_test.c $(ROOT)/src/services/solar_os_font_packs.c $(ROOT)/src/services/solar_os_font_packs.h $(ROOT)/src/services/solar_os_fonts.c $(ROOT)/src/services/solar_os_fonts.h $(ROOT)/src/services/solar_os_native_font_packs.c $(ROOT)/src/services/generated/native_font_packs_dispatch.inc $(ROOT)/include/solar_os_native_font_packs_abi.h $(wildcard font_pack_stubs/*.h font_pack_stubs/freertos/*.h) $(ROOT)/fonts/packs/cyrillic.sfp $(ROOT)/fonts/packs/latin-ext.sfp
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_CORE_RUNTIME=1 -include compat.h -Ifont_pack_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/components/u8g2/src/clib \
		-DPACK_DIR='"$(ROOT)/fonts/packs"' \
		$(filter %.c,$^) -o $@

io_layout_can_test: override CFLAGS += -DSOLAR_OS_PACKAGE_CAN_TWAI=1
io_layout_test io_layout_can_test: io_layout_test.c $(ROOT)/src/apps/solar_os_io.c $(ROOT)/src/services/solar_os_tui_widgets.c $(ROOT)/src/shell/solar_os_shell_expansion_command.c
	$(CC) $(CFLAGS) -Wno-unused-variable -Wno-format-truncation \
		-D_GNU_SOURCE -DSPI2_HOST=1 -DSPI3_HOST=2 -DSOLAR_OS_PACKAGE_SERVICE_EXPANSION=1 \
		-ffunction-sections -fdata-sections -include compat.h -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/apps -I$(ROOT)/src/shell -I$(ROOT)/src/services \
		-I$(ROOT)/components/u8g2/src/clib io_layout_test.c \
		$(ROOT)/src/services/solar_os_tui_widgets.c \
		$(ROOT)/src/shell/solar_os_shell_expansion_command.c -Wl,--gc-sections -o $@

power_key_wired_test: override CFLAGS += -DSOLAR_OS_BOARD_HAS_WIRED_KEYBOARD=1 -DSOLAR_OS_BOARD_KEY_SHORT_INPUT_KEY=SOLAR_OS_KEY_ENTER
power_key_input_test: override CFLAGS += -DSOLAR_OS_BOARD_KEY_SHORT_INPUT_KEY=SOLAR_OS_KEY_APP_EXIT
power_key_custom_test: override CFLAGS += -DSOLAR_OS_BOARD_KEY_SHORT_INPUT_KEY=0x09
power_key_test power_key_wired_test power_key_input_test power_key_custom_test: power_key_test.c $(ROOT)/src/services/solar_os_power.c $(ROOT)/src/services/solar_os_power.h $(wildcard power_stubs/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -Ipower_stubs -I. \
		-I$(ROOT)/src/services power_key_test.c -Wl,--gc-sections -o $@

epd_ssd1683_waveform_test: epd_ssd1683_waveform_test.c $(ROOT)/src/drivers/epd_ssd1683_waveform.c $(ROOT)/src/drivers/epd_ssd1683_waveform.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/drivers epd_ssd1683_waveform_test.c $(ROOT)/src/drivers/epd_ssd1683_waveform.c -o $@

epd_ssd1683_test: epd_ssd1683_test.c $(ROOT)/src/drivers/epd_ssd1683.c $(ROOT)/src/drivers/epd_ssd1683.h $(ROOT)/src/drivers/epd_ssd1683_waveform.c $(ROOT)/src/drivers/epd_ssd1683_waveform.h $(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_pixel_budget.h $(wildcard epd_stubs/*.h epd_stubs/driver/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/drivers -I$(ROOT)/src/services epd_ssd1683_test.c $(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_ssd1683_waveform.c $(ROOT)/src/services/solar_os_epd.c -Wl,--gc-sections -o $@

epd_pixel_budget_test: epd_pixel_budget_test.c $(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_pixel_budget.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers epd_pixel_budget_test.c $(ROOT)/src/drivers/epd_pixel_budget.c -o $@

epd_service_test: epd_service_test.c $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/services/solar_os_epd.h $(ROOT)/src/drivers/epd_pixel_budget.c
	$(CC) $(CFLAGS) -Iepd_stubs -I. -I$(ROOT)/src epd_service_test.c $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/drivers/epd_pixel_budget.c -o $@

epd_scan_worker_test: epd_scan_worker_test.c $(ROOT)/src/drivers/epd_scan_worker.c $(ROOT)/src/drivers/epd_scan_worker.h $(wildcard epd_scan_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -Iepd_scan_stubs -I. -I$(ROOT)/src/drivers epd_scan_worker_test.c $(ROOT)/src/drivers/epd_scan_worker.c -o $@
TARGETS += lc709203f_test
TARGETS += battery_service_default_test

battery_service_default_test: override CFLAGS += -DSOLAR_OS_BOARD_DEFAULT_BATTERY_CAPACITY_MAH=3000U

lc709203f_test: lc709203f_test.c $(ROOT)/src/drivers/lc709203f.c $(ROOT)/src/drivers/lc709203f.h \
        $(ROOT)/src/services/solar_os_lc709203f.c $(ROOT)/src/services/solar_os_lc709203f.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iinmp441_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services lc709203f_test.c $(ROOT)/src/drivers/lc709203f.c \
		$(ROOT)/src/services/solar_os_lc709203f.c -o $@

inmp441_test: inmp441_test.c $(ROOT)/src/drivers/inmp441.c $(ROOT)/src/drivers/inmp441.h $(wildcard inmp441_stubs/*/*.h) \
        $(ROOT)/src/services/solar_os_inmp441.c $(ROOT)/src/services/solar_os_inmp441.h $(ROOT)/src/services/solar_os_stream.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iinmp441_stubs -I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		inmp441_test.c $(ROOT)/src/drivers/inmp441.c $(ROOT)/src/services/solar_os_inmp441.c $(ROOT)/src/services/solar_os_stream.c -o $@
TARGETS += apple2_app_test
TARGETS += apple2_app_entry_test

APPLE2_DIR := $(ROOT)/modules/apple2/main
APPLE2_ROMS := generated/apple2/roms_data.c
apple2_app_test: apple2_app_test.c $(APPLE2_DIR)/machine.c $(APPLE2_DIR)/video.c $(APPLE2_DIR)/vendor/puce6502.c $(APPLE2_DIR)/machine.h $(APPLE2_DIR)/font.h
	$(CC) $(CFLAGS) -I$(APPLE2_DIR) $(filter %.c,$^) -o $@

apple2_app_entry_test: apple2_app_entry_test.c $(APPLE2_DIR)/apple2.c $(APPLE2_DIR)/machine.c $(APPLE2_DIR)/video.c $(APPLE2_DIR)/vendor/puce6502.c $(APPLE2_DIR)/machine.h $(APPLE2_DIR)/roms.h $(APPLE2_ROMS)
	$(CC) $(CFLAGS) -I$(APPLE2_DIR) -Dmain=apple2_app_entry $(filter %.c,$^) -o $@

$(APPLE2_ROMS): $(APPLE2_DIR)/../scripts/embed_roms.py $(APPLE2_DIR)/../rom/appleII+.rom $(APPLE2_DIR)/../rom/diskII.rom $(APPLE2_DIR)/roms.h
	python3 -B $< $(APPLE2_DIR)/../rom $@

tab5_keyboard_test: tab5_keyboard_test.c $(wildcard $(ROOT)/src/services/solar_os_tab5_keyboard*) \
        $(ROOT)/src/drivers/tab5_keyboard.c $(ROOT)/src/drivers/tab5_keyboard.h \
        $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) \
        $(wildcard inputronic_stubs/*.h inputronic_stubs/freertos/*.h inputronic_stubs/driver/*.h)
	$(CC) $(CFLAGS) -include compat.h -Iinputronic_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(CJSON_DIR) \
		tab5_keyboard_test.c $(ROOT)/src/drivers/tab5_keyboard.c \
		$(ROOT)/src/services/solar_os_tab5_keyboard_profile.c \
		$(ROOT)/src/services/solar_os_input_keymap.c $(ROOT)/src/services/solar_os_input_keymap_mapper.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c $(CJSON_DIR)/cJSON.c -lm -o $@

rtc_ds3231_test: rtc_ds3231_test.c $(ROOT)/src/drivers/rtc_ds3231.c \
        $(ROOT)/src/drivers/rtc_ds3231.h $(ROOT)/src/services/solar_os_ds3231.c \
        $(ROOT)/src/services/solar_os_ds3231.h $(ROOT)/src/services/solar_os_ds3231_driver.c \
        $(ROOT)/src/services/solar_os_rtc.c $(ROOT)/src/services/solar_os_rtc.h \
        $(ROOT)/src/services/solar_os_time.h freertos/FreeRTOS.h compat.h esp_err.h \
        $(wildcard expansion_stubs/*.h expansion_stubs/driver/*.h expansion_stubs/soc/*.h)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		rtc_ds3231_test.c $(ROOT)/src/drivers/rtc_ds3231.c $(ROOT)/src/services/solar_os_ds3231.c \
		$(ROOT)/src/services/solar_os_ds3231_driver.c $(ROOT)/src/services/solar_os_rtc.c -o $@

rtc_pcf8563_test: rtc_pcf8563_test.c $(ROOT)/src/drivers/rtc_pcf8563.c \
        $(ROOT)/src/drivers/rtc_pcf8563.h $(ROOT)/src/services/solar_os_pcf8563.c \
        $(ROOT)/src/services/solar_os_pcf8563.h pcf8563_stubs/esp_log.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipcf8563_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		rtc_pcf8563_test.c $(ROOT)/src/drivers/rtc_pcf8563.c $(ROOT)/src/services/solar_os_pcf8563.c -o $@

i2c_buses_test: i2c_buses_test.c $(ROOT)/src/drivers/i2c_bus.c \
        $(ROOT)/src/drivers/i2c_bus.h $(ROOT)/src/services/solar_os_buses.c \
        $(ROOT)/src/services/solar_os_buses.h $(ROOT)/src/services/solar_os_resources.c \
        $(ROOT)/include/solar_os_bus_types.h $(wildcard i2c_stubs/*.h) \
        $(wildcard i2c_stubs/driver/*.h) $(wildcard i2c_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include i2c_stubs/compat.h \
		-Wno-unused-parameter -ffunction-sections -fdata-sections \
		-Ii2c_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		i2c_buses_test.c $(ROOT)/src/drivers/i2c_bus.c \
		$(ROOT)/src/services/solar_os_buses.c $(ROOT)/src/services/solar_os_resources.c \
		-Wl,--gc-sections -o $@

cw2017_test: cw2017_test.c $(ROOT)/src/drivers/cw2017.c $(ROOT)/src/drivers/cw2017.h \
        $(ROOT)/src/services/solar_os_cw2017.c $(ROOT)/src/services/solar_os_cw2017.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		cw2017_test.c $(ROOT)/src/drivers/cw2017.c $(ROOT)/src/services/solar_os_cw2017.c -o $@
TARGETS += pipeline_test pipeline_lua_test
TARGETS += jobs_admission_test
TARGETS += shutdown_test

shutdown_test: shutdown_test.c $(ROOT)/src/services/solar_os_shutdown.c
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services $< -o $@

jobs_admission_test: jobs_admission_test.c $(ROOT)/src/solar_os_jobs.c $(ROOT)/src/solar_os_scheduler.c $(ROOT)/src/services/solar_os_shutdown.c \
		$(ROOT)/src/services/solar_os_native_jobs.c $(ROOT)/src/solar_os_jobs.h \
		$(ROOT)/include/solar_os_native_jobs_abi.h $(ROOT)/src/services/generated/native_jobs_dispatch.inc
	$(CC) $(CFLAGS) -DSOLAR_OS_JOBS_MAX=0 -DSOLAR_OS_PACKAGE_CORE_RUNTIME=1 -include compat.h -ffunction-sections -fdata-sections \
		-Ijobs_admission_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter-out $(ROOT)/src/solar_os_jobs.c,$(filter %.c,$^)) -Wl,--gc-sections -o $@
LUA_DIR := $(ROOT)/components/lua/lua/src
LUA_TEST_SOURCES := $(filter-out $(LUA_DIR)/lua.c $(LUA_DIR)/luac.c \
	$(LUA_DIR)/linit.c $(LUA_DIR)/liolib.c $(LUA_DIR)/loadlib.c $(LUA_DIR)/loslib.c, \
	$(wildcard $(LUA_DIR)/*.c))

pipeline_test: pipeline_test.c $(ROOT)/src/services/solar_os_pipeline.c $(ROOT)/src/services/solar_os_processor.c $(ROOT)/src/services/solar_os_media_sample.c
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -Ipipeline_stubs -Irtsp_stubs \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) $^ $(CJSON_DIR)/cJSON.c -lm -o $@

pipeline_lua_test: pipeline_lua_test.c pipeline_test.c $(ROOT)/src/apps/solar_os_lua_pipeline.inc \
        $(ROOT)/src/services/solar_os_pipeline.c $(ROOT)/src/services/solar_os_processor.c $(ROOT)/src/services/solar_os_media_sample.c $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -Ipipeline_stubs -Irtsp_stubs \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/apps -I$(LUA_DIR) -I$(CJSON_DIR) \
		$(filter-out pipeline_test.c %.inc,$^) $(CJSON_DIR)/cJSON.c -lm -o $@

axp2101_service_test: axp2101_service_test.c $(ROOT)/src/services/solar_os_axp2101.c \
	$(ROOT)/src/services/solar_os_axp2101.h $(ROOT)/src/drivers/axp2101.c
	$(CC) $(CFLAGS) -include compat.h -Iaxp2101_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		axp2101_service_test.c $(ROOT)/src/services/solar_os_axp2101.c \
		$(ROOT)/src/drivers/axp2101.c -o $@

uc8279_expansion_test: uc8279_expansion_test.c $(ROOT)/src/services/solar_os_uc8279.c \
        $(ROOT)/src/services/solar_os_uc8279_driver.c $(ROOT)/src/drivers/epd_ultrachip.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib uc8279_expansion_test.c -o $@

sdmmc_expansion_test: sdmmc_expansion_test.c $(ROOT)/src/services/solar_os_sdmmc.c $(ROOT)/src/services/solar_os_sdmmc_driver.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers sdmmc_expansion_test.c -o $@

sdspi_expansion_test: sdspi_expansion_test.c $(ROOT)/src/services/solar_os_sdspi.c $(ROOT)/src/services/solar_os_sdspi_driver.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers sdspi_expansion_test.c -o $@

gt911_test: gt911_test.c $(ROOT)/src/drivers/gt911.c $(ROOT)/src/drivers/gt911.h usb_stubs/esp_pm.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iepd_stubs -Iusb_stubs -I. gt911_test.c -o $@

frontlight_pwm_test: frontlight_pwm_test.c $(ROOT)/src/drivers/frontlight_pwm.c $(ROOT)/src/drivers/frontlight_pwm.h
	$(CC) $(CFLAGS) -Ix4pro_stubs -Iepd_stubs -I. frontlight_pwm_test.c -o $@

pwm_servo_test: $(ROOT)/src/services/solar_os_pwm_native.c pwm_servo_test.c $(ROOT)/src/drivers/pwm_port.c $(ROOT)/src/drivers/pwm_port.h $(ROOT)/src/services/solar_os_pwm.c $(ROOT)/src/services/solar_os_pwm.h $(ROOT)/src/services/solar_os_servo.c $(ROOT)/src/services/solar_os_servo.h $(ROOT)/src/services/solar_os_resources.c
pwm_servo_test: $(wildcard pwm_stubs/*.h pwm_stubs/driver/*.h pwm_stubs/soc/*.h)
pwm_servo_test: pwm_stubs/freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DESP_ERR_NOT_ALLOWED=0x10b \
		-DSOLAR_OS_BOARD_HAS_PWM=1 -include compat.h \
		-Ipwm_stubs -I. -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		pwm_servo_test.c $(ROOT)/src/drivers/pwm_port.c $(ROOT)/src/services/solar_os_pwm.c \
		$(ROOT)/src/services/solar_os_pwm_native.c \
		$(ROOT)/src/services/solar_os_servo.c $(ROOT)/src/services/solar_os_resources.c $(SERVO_STREAM_SOURCES) -lm -o $@

pwm_provider_test: pwm_provider_test.c $(ROOT)/src/services/solar_os_pwm.c $(ROOT)/src/services/solar_os_pwm.h \
        $(ROOT)/src/services/solar_os_servo.c $(ROOT)/src/services/solar_os_servo.h \
        $(ROOT)/src/services/solar_os_native_motion.c $(ROOT)/include/solar_os_native_motion_abi.h pwm_stubs/freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DESP_ERR_NOT_ALLOWED=0x10b -DSOLAR_OS_PACKAGE_DRIVER_PWM_NATIVE=0 \
		-DSOLAR_OS_PACKAGE_SERVICE_SERVO=1 -DSOLAR_OS_PACKAGE_SERVICE_MOTOR=0 -DSOLAR_OS_PACKAGE_SERVICE_ENCODER=0 \
		-Ipwm_stubs -I. -I$(ROOT)/src/services pwm_provider_test.c \
		$(ROOT)/src/services/solar_os_pwm.c $(ROOT)/src/services/solar_os_servo.c \
		$(ROOT)/src/services/solar_os_native_motion.c $(SERVO_STREAM_SOURCES) -pthread -lm -o $@

epd_xteink_identify_test: epd_xteink_identify_test.c $(ROOT)/src/drivers/epd_xteink_identify.c $(ROOT)/src/drivers/epd_xteink_identify.h
	$(CC) $(CFLAGS) -Iepd_stubs -I. epd_xteink_identify_test.c -o $@

x4pro_expansion_test: x4pro_expansion_test.c $(ROOT)/src/services/solar_os_x4pro.c $(ROOT)/src/services/solar_os_x4pro_driver.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib x4pro_expansion_test.c -o $@

EPD_U8G2_TEST_SOURCES := $(addprefix $(ROOT)/components/u8g2/src/clib/, \
        u8g2_setup.c u8g2_buffer.c u8g2_font.c u8g2_ll_hvline.c u8g2_hvline.c \
        u8g2_intersection.c u8x8_setup.c u8x8_display.c)

OLED_U8G2_TEST_SOURCES := $(EPD_U8G2_TEST_SOURCES) $(addprefix $(ROOT)/components/u8g2/src/clib/, \
        u8x8_byte.c u8x8_cad.c u8x8_message.c u8x8_gpio.c u8g2_message.c \
        u8x8_d_ssd1306_128x64_noname.c \
        u8x8_d_ssd1306_128x32.c \
        u8x8_d_ssd1306_64x48.c \
        u8x8_d_ssd1306_64x32.c \
        u8x8_d_ssd1306_96x16.c \
        u8x8_d_ssd1306_96x40.c \
        u8x8_d_ssd1306_72x40.c \
        u8x8_d_ssd1306_48x64.c \
        u8x8_d_sh1106_64x32.c \
        u8x8_d_sh1106_72x40.c)
epd_it8951_test: epd_it8951_test.c $(ROOT)/src/drivers/epd_it8951.c $(ROOT)/src/drivers/epd_it8951.h $(EPD_U8G2_TEST_SOURCES)
	$(CC) $(CFLAGS) -Wno-unused-parameter -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/src -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_it8951_test.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/drivers/epd_pixel_budget.c -Wl,--gc-sections -o $@

ssd1306_named_bus_test: ssd1306_named_bus_test.c $(ROOT)/src/drivers/ssd1306.c $(ROOT)/src/drivers/ssd1306.h \
        $(ROOT)/src/services/solar_os_ssd1306.c $(ROOT)/src/services/solar_os_ssd1306.h $(OLED_U8G2_TEST_SOURCES)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -Wno-unused-parameter -ffunction-sections -fdata-sections \
		-include compat.h -Iepd_stubs -Iexpansion_stubs -Iinputronic_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services -I$(ROOT)/components/u8g2/src/clib \
		ssd1306_named_bus_test.c $(ROOT)/src/drivers/ssd1306.c $(ROOT)/src/services/solar_os_ssd1306.c \
		$(OLED_U8G2_TEST_SOURCES) -Wl,--gc-sections -o $@

epd_uc8279_test: epd_uc8279_test.c $(ROOT)/src/drivers/epd_ultrachip.c $(ROOT)/src/drivers/epd_ultrachip.h \
        $(ROOT)/src/drivers/epd_uc8279.c $(ROOT)/src/drivers/epd_uc8279.h \
        $(EPD_U8G2_TEST_SOURCES) \
        $(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -Wno-unused-parameter -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_uc8279_test.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/drivers/epd_pixel_budget.c -Wl,--gc-sections -o $@

ssd1677_expansion_test: ssd1677_expansion_test.c $(ROOT)/src/services/solar_os_ssd1677.c \
        $(ROOT)/src/services/solar_os_ssd1677_driver.c $(ROOT)/src/drivers/epd_ssd1677.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib ssd1677_expansion_test.c -o $@

ssd2677_expansion_test: ssd2677_expansion_test.c ssd2677_memory_stubs.h $(ROOT)/src/services/solar_os_ssd2677.c \
        $(ROOT)/src/services/solar_os_ssd2677_driver.c $(ROOT)/src/drivers/epd_ssd2677.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib ssd2677_expansion_test.c -o $@

epd_ssd2677_test: epd_ssd2677_test.c ssd2677_memory_stubs.h $(ROOT)/src/drivers/epd_ssd2677.c \
        $(ROOT)/src/drivers/epd_ssd2677.h $(ROOT)/src/drivers/epd_ssd2677_waveform.c $(ROOT)/src/drivers/epd_ssd2677_waveform.h \
        $(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_scan_worker.h \
        $(ROOT)/src/drivers/epd_relax.h $(EPD_U8G2_TEST_SOURCES) \
        $(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_ssd2677_test.c $(ROOT)/src/drivers/epd_ssd2677_waveform.c $(ROOT)/src/drivers/epd_pixel_budget.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c -Wl,--gc-sections -o $@
epd_ssd2677_test: override CFLAGS += -I$(ROOT)/src

epd_sticky_identify_test: epd_sticky_identify_test.c $(ROOT)/src/drivers/epd_sticky_identify.c $(ROOT)/src/drivers/epd_sticky_identify.h
	$(CC) $(CFLAGS) -Iepd_stubs -I. -I$(ROOT)/src/services $< -o $@

sticky_display_test: sticky_display_test.c $(ROOT)/src/services/solar_os_sticky_display.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers $< -o $@

cl32_display_identify_test: cl32_display_identify_test.c $(ROOT)/src/drivers/cl32_display_identify.c $(ROOT)/src/drivers/cl32_display_identify.h
	$(CC) $(CFLAGS) -Iepd_stubs -I. -I$(ROOT)/src/services $< -o $@

cl32_display_test: cl32_display_test.c $(ROOT)/src/services/solar_os_cl32_display.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers $< -o $@

gc9a01_expansion_test: gc9a01_expansion_test.c $(ROOT)/src/services/solar_os_tft_display.c \
        $(ROOT)/src/services/solar_os_tft_display.h $(ROOT)/src/drivers/tft_ili9341.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib gc9a01_expansion_test.c -o $@

ssd1680_expansion_test: ssd1680_expansion_test.c $(ROOT)/src/services/solar_os_ssd1680.c \
        $(ROOT)/src/services/solar_os_ssd1680_driver.c $(ROOT)/src/drivers/epd_ssd1680.h ssd1680_memory_stubs.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib ssd1680_expansion_test.c -o $@

epd_ssd1680_test: epd_ssd1680_test.c $(ROOT)/src/drivers/epd_ssd1680.c $(ROOT)/src/drivers/epd_ssd1680.h \
        $(ROOT)/src/drivers/epd_relax.h ssd1680_memory_stubs.h $(EPD_U8G2_TEST_SOURCES) \
        $(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -Wno-unused-parameter -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src -I$(ROOT)/src/services \
		epd_ssd1680_test.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/drivers/epd_pixel_budget.c -Wl,--gc-sections -o $@

ssd1685_expansion_test: ssd1685_expansion_test.c $(ROOT)/src/services/solar_os_ssd1685.c \
        $(ROOT)/src/services/solar_os_ssd1685_driver.c $(ROOT)/src/drivers/epd_ssd1685.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib ssd1685_expansion_test.c -o $@

epd_ssd1685_test epd_ssd1677_test epd_uc8179_test epd_uc8279_test ssd1685_expansion_test uc8179_expansion_test uc8279_expansion_test x4pro_expansion_test: $(ROOT)/src/drivers/epd_relax.h $(ROOT)/src/services/solar_os_display_maintenance.h
epd_ssd1685_test epd_ssd1677_test epd_uc8179_test epd_uc8279_test: epd_relax_contract.h

epd_ssd1685_test: epd_ssd1685_test.c $(ROOT)/src/drivers/epd_ssd1685.c $(ROOT)/src/drivers/epd_ssd1685.h \
        $(ROOT)/src/drivers/epd_ssd1685_waveform.c $(ROOT)/src/drivers/epd_ssd1685_waveform.h \
        $(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_pixel_budget.h $(ROOT)/src/drivers/epd_scan_worker.h \
        $(EPD_U8G2_TEST_SOURCES) \
        $(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -Wno-unused-parameter -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_ssd1685_test.c $(ROOT)/src/drivers/epd_ssd1685_waveform.c $(ROOT)/src/drivers/epd_pixel_budget.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c -Wl,--gc-sections -o $@

uc8179_expansion_test: uc8179_expansion_test.c $(ROOT)/src/services/solar_os_uc8179.c \
        $(ROOT)/src/services/solar_os_uc8179_driver.c $(ROOT)/src/drivers/epd_ultrachip.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iepd_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers -I$(ROOT)/src/board \
		-I$(ROOT)/components/u8g2/src/clib uc8179_expansion_test.c -o $@

epd_uc8179_test: epd_uc8179_test.c $(ROOT)/src/drivers/epd_ultrachip.c $(ROOT)/src/drivers/epd_ultrachip.h \
        $(ROOT)/src/drivers/epd_uc8179.c $(ROOT)/src/drivers/epd_uc8179.h \
        $(EPD_U8G2_TEST_SOURCES) \
        $(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_uc8179_test.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/drivers/epd_pixel_budget.c -Wl,--gc-sections -o $@

epd_ssd1677_test: epd_ssd1677_test.c $(ROOT)/src/drivers/epd_ssd1677.c $(ROOT)/src/drivers/epd_ssd1677.h \
	$(ROOT)/src/drivers/epd_ssd1677_papermono_lut.h \
	$(ROOT)/src/drivers/epd_ssd1677_waveform.c $(ROOT)/src/drivers/epd_ssd1677_waveform.h \
	$(ROOT)/src/drivers/epd_pixel_budget.c $(ROOT)/src/drivers/epd_pixel_budget.h $(ROOT)/src/drivers/epd_scan_worker.h \
	$(EPD_U8G2_TEST_SOURCES) \
	$(wildcard epd_stubs/*.h epd_stubs/driver/*.h epd_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections \
		-Iepd_stubs -I. -I$(ROOT)/components/u8g2/src/clib -I$(ROOT)/src/services \
		epd_ssd1677_test.c $(ROOT)/src/drivers/epd_ssd1677_waveform.c $(ROOT)/src/drivers/epd_pixel_budget.c $(EPD_U8G2_TEST_SOURCES) $(ROOT)/src/services/solar_os_epd.c -Wl,--gc-sections -o $@

irc_protocol_test: irc_protocol_test.c $(ROOT)/src/services/solar_os_irc_protocol.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I$(ROOT)/src/services $^ -o $@

messages_app_test: $(ROOT)/src/apps/solar_os_messages.c $(ROOT)/src/services/solar_os_tui_widgets.c
messages_app_test: $(ROOT)/src/shell/solar_os_shell_parse.c
messages_app_test: override CFLAGS += -I$(ROOT)/src/apps -I$(ROOT)/src/shell
messages_app_test: private MESSAGES_WIDGETS = $(ROOT)/src/services/solar_os_tui_widgets.c
messages_app_test: private MESSAGES_WORKER_PARSE = $(ROOT)/src/shell/solar_os_shell_parse.c

messaging_service_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_MESSAGING=1 -DSOLAR_OS_PACKAGE_SERVICE_CONTACTS=1 -DSOLAR_OS_TEST_NATIVE_MESSAGE_PROVIDER=1
messaging_service_test: private MESSAGES_NATIVE = $(ROOT)/src/services/solar_os_native_messages.c \
        $(ROOT)/src/services/solar_os_native_contacts.c $(ROOT)/src/services/solar_os_native_message_provider.c \
        $(ROOT)/src/services/solar_os_native_handles.c
link_messaging_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_LINK=1 -DSOLAR_OS_PACKAGE_SERVICE_MESSAGING=1
link_messaging_test: private MESSAGES_NATIVE = $(ROOT)/src/services/solar_os_native_link_messaging.c

chat_settings_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_CREDENTIALS=1
chat_settings_test: private MESSAGES_NATIVE = $(ROOT)/src/services/solar_os_native_messages.c

gateway_config_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_GATEWAY=1
gateway_config_test: private MESSAGES_NATIVE = $(ROOT)/src/services/solar_os_native_messages.c
gateway_config_test: $(ROOT)/src/services/solar_os_native_messages.c $(ROOT)/include/solar_os_native_gateway_abi.h

meshcore_instances_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_MESHCORE=1 -DSOLAR_OS_PACKAGE_SERVICE_MESHCORE_BLE=1
meshcore_instances_test: private MESSAGES_NATIVE = $(ROOT)/src/services/solar_os_native_meshcore.c
meshcore_instances_test: $(ROOT)/src/services/solar_os_native_meshcore.c $(ROOT)/include/solar_os_native_meshcore_abi.h

messaging_service_test gateway_config_test link_messaging_test chat_settings_test meshcore_instances_test messages_app_test: %: %.c $(ROOT)/src/services/solar_os_contacts.c \
        $(ROOT)/modules/meshcore/engine/solar_os_meshcore_instances.c $(ROOT)/modules/meshcore/engine/meshcore_instances.h $(ROOT)/src/services/solar_os_meshcore_instances.h \
        $(ROOT)/src/services/solar_os_saved_config.h $(ROOT)/src/services/solar_os_credentials.c \
        $(ROOT)/src/services/solar_os_link_messaging.c $(ROOT)/src/services/solar_os_link_messaging.h \
        $(ROOT)/src/services/solar_os_chat.c messaging_service_test.c \
        $(ROOT)/src/services/solar_os_messaging.c $(ROOT)/src/services/solar_os_messaging_history.inc $(ROOT)/src/services/solar_os_messaging_registry.inc $(ROOT)/src/services/solar_os_messaging_rooms.inc $(ROOT)/src/services/solar_os_messaging_types.c \
        $(ROOT)/src/services/solar_os_contacts.h $(ROOT)/src/services/solar_os_messaging.h \
        $(ROOT)/src/services/solar_os_messaging_types.h messaging_stubs/freertos/semphr.h \
        $(ROOT)/include/solar_os_messaging_types_v1.h $(ROOT)/include/solar_os_native_messages_abi.h \
        $(ROOT)/include/solar_os_native_contacts_abi.h \
        $(ROOT)/src/services/solar_os_storage.c $(ROOT)/src/services/solar_os_storage.h
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -DpdTICKS_TO_MS\(ticks\)=\(ticks\) -include compat.h \
		-ffunction-sections -fdata-sections \
		-Imessaging_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/board -I$(ROOT)/src/drivers \
		$< $(MESSAGES_WIDGETS) $(MESSAGES_WORKER_PARSE) $(MESSAGES_NATIVE) $(ROOT)/src/services/solar_os_messaging_types.c \
		$(ROOT)/src/services/solar_os_storage.c -Wl,--gc-sections \
		-Wl,--wrap=solar_os_storage_is_mounted,--wrap=solar_os_storage_sd_is_mounted \
		-Wl,--wrap=solar_os_storage_flash_is_mounted,--wrap=solar_os_storage_flash_mount_point \
		-Wl,--wrap=solar_os_storage_sd_mount_point \
		-Wl,--wrap=solar_os_storage_default_path,--wrap=solar_os_storage_mkdir \
		-Wl,--wrap=solar_os_storage_remove,--wrap=solar_os_storage_get_usage,--wrap=rename -o $@

messaging_service_test: $(ROOT)/src/services/solar_os_native_messages.c \
        $(ROOT)/src/services/solar_os_native_message_provider.c $(ROOT)/src/services/solar_os_native_handles.c \
        $(ROOT)/src/services/generated/native_message_provider_dispatch.inc \
        $(ROOT)/src/services/generated/native_messages_dispatch.inc \
        $(ROOT)/src/services/solar_os_native_contacts.c \
        $(ROOT)/src/services/generated/native_contacts_dispatch.inc
link_messaging_test: $(ROOT)/src/services/solar_os_native_link_messaging.c \
        $(ROOT)/src/services/generated/native_link_messaging_dispatch.inc \
        $(ROOT)/include/solar_os_native_link_messaging_abi.h
chat_settings_test: $(ROOT)/src/services/solar_os_native_messages.c \
        $(ROOT)/src/services/generated/native_messages_dispatch.inc \
        $(ROOT)/include/solar_os_native_credentials_abi.h

raster_image_test: raster_image_test.c $(ROOT)/src/services/solar_os_raster_image.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/components/stb_image/include -I$(ROOT)/components/webp_decoder/include $^ -o $@

tensor_image_test: tensor_image_test.c $(ROOT)/src/services/solar_os_tensor_image.c
	$(CC) $(CFLAGS) -Iinference_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services $^ -lm -o $@

# Uses the same cJSON source as ESP-IDF and OpenSSL only as a host SHA-256 adapter.
# Override CJSON_DIR when the SDK is installed elsewhere.
CJSON_DIR ?= $(firstword $(wildcard $(HOME)/.platformio/packages/framework-espidf*/components/json/cJSON))
IDF_HOST_DIR := $(patsubst %/components/json/cJSON,%,$(CJSON_DIR))
himax_model_test: himax_model_test.c zoo_test.c $(ROOT)/modules/himax/manager.c $(ROOT)/src/services/solar_os_native_data.c $(ROOT)/src/services/solar_os_native_json.c $(ROOT)/src/services/solar_os_json.c $(ROOT)/src/services/solar_os_json_scan.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -fsanitize=address,undefined -no-pie \
		-include compat.h -ffunction-sections -fdata-sections -Imodel_bundle_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/apps -I$(ROOT)/include -I$(CJSON_DIR) \
		-isystem $(IDF_HOST_DIR)/components/esp_rom/include -isystem $(IDF_HOST_DIR)/components/esp_rom/esp32s3 \
		$(filter-out zoo_test.c,$^) $(CJSON_DIR)/cJSON.c -Wl,--gc-sections,--wrap=rename,--wrap=fwrite -lcrypto -lz -lm -o $@
zoo_test: zoo_test.c $(ROOT)/src/apps/solar_os_zoo.c $(ROOT)/src/services/solar_os_zip.c $(ROOT)/src/services/solar_os_download.c $(ROOT)/src/services/solar_os_json.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_IMAGE=1 -DSOLAR_OS_PACKAGE_SERVICE_INFERENCE=1 -DSOLAR_OS_PACKAGE_DRIVER_HIMAX_HX6538=1 -DSOLAR_OS_PACKAGE_SERVICE_PIPELINE=1 -DSOLAR_OS_VERSION=\"99.0.0\" \
		-include compat.h -ffunction-sections -fdata-sections -Imodel_bundle_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/apps -I$(CJSON_DIR) \
		-isystem $(IDF_HOST_DIR)/components/esp_rom/include -isystem $(IDF_HOST_DIR)/components/esp_rom/esp32s3 \
		$^ $(CJSON_DIR)/cJSON.c -Wl,--gc-sections,--wrap=rename,--wrap=fwrite -lcrypto -lz -lm -o $@
playground_install_test: playground_install_test.c zoo_test.c $(ROOT)/src/services/solar_os_playground.c \
        $(ROOT)/src/services/solar_os_native_components.c $(ROOT)/src/services/generated/native_components_dispatch.inc \
        $(ROOT)/include/solar_os_native_playground_abi.h $(ROOT)/src/services/solar_os_zip.c \
        $(ROOT)/src/services/solar_os_native_zip.c $(ROOT)/src/services/generated/native_zip_dispatch.inc \
        $(ROOT)/src/services/solar_os_download.c $(ROOT)/src/services/solar_os_json.c
	$(CC) $(CFLAGS) -O1 -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_APP_PYTHON=1 \
		-DSOLAR_OS_PACKAGE_CORE_RUNTIME=1 -DSOLAR_OS_PACKAGE_SERVICE_PLAYGROUND=1 \
		-DSOLAR_OS_PACKAGE_SERVICE_ZIP=1 \
		-fsanitize=address,undefined -no-pie \
		-include compat.h -ffunction-sections -fdata-sections -Imodel_bundle_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/apps -I$(CJSON_DIR) \
		-isystem $(IDF_HOST_DIR)/components/esp_rom/include -isystem $(IDF_HOST_DIR)/components/esp_rom/esp32s3 \
		$(filter-out zoo_test.c,$(filter %.c,$^)) $(CJSON_DIR)/cJSON.c -Wl,--gc-sections,--wrap=rename,--wrap=fwrite -lcrypto -lz -lm -o $@
model_bundle_test: model_bundle_test.c inference_test.c $(ROOT)/src/services/solar_os_inference.c \
        $(ROOT)/src/services/solar_os_model_bundle.c $(ROOT)/src/services/solar_os_tensor_image.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread -Imodel_bundle_stubs -Iinference_stubs -Irtsp_stubs \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) \
		$(filter-out inference_test.c,$^) $(CJSON_DIR)/cJSON.c -lcrypto -lm -o $@

QUIRC_DIR := $(ROOT)/components/quirc/lib
QUIRC_HOST_OBJECTS := $(addprefix generated/vision/,$(notdir $(patsubst %.c,%.o,$(wildcard $(QUIRC_DIR)/*.c))))
IMLIB_DIR := $(ROOT)/components/solaros_imlib
IMLIB_LAB := generated/vision/lab_table_packed.c
IMLIB_SOURCES := $(filter-out $(IMLIB_DIR)/upstream/lab_table.c,$(wildcard $(IMLIB_DIR)/upstream/*.c)) $(IMLIB_LAB)
IMLIB_FLAGS := -DCMSIS_MCU_H=\"cmsis_compiler.h\" -DIMLIB_SOLAROS_PACKED_LAB_LUT=1 \
    -I$(IMLIB_DIR)/include -I$(IMLIB_DIR)/upstream \
    -ffunction-sections -fdata-sections -fno-strict-aliasing -Wno-error -Wno-sign-compare -Wno-unused-parameter
$(IMLIB_LAB): $(IMLIB_DIR)/pack_lab_table.py $(IMLIB_DIR)/upstream/lab_table.c
	@mkdir -p $(@D)
	python3 $^ $@
TARGETS += native_image_api_test native_inference_api_test native_video_api_test native_video_rtsp_api_test
native_image_api_test native_inference_api_test native_video_api_test native_video_rtsp_api_test: native_memory_test_support.c
native_image_api_test: native_image_api_test.c imlib_test.c vision_test.c \
        $(ROOT)/src/services/solar_os_native_media.c $(ROOT)/src/services/solar_os_imlib.c \
        $(ROOT)/src/services/solar_os_raster_image.c $(ROOT)/src/services/solar_os_vision.c $(IMLIB_SOURCES) $(QUIRC_HOST_OBJECTS) \
        $(ROOT)/src/services/solar_os_native_mjpeg.c $(ROOT)/src/services/solar_os_mjpeg.c \
        $(ROOT)/src/services/solar_os_native_handles.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread -DRTSP_STUBS_PTHREAD_CRITICAL $(IMLIB_FLAGS) -DSOLAR_OS_PACKAGE_SERVICE_IMAGE=1 \
		-DSOLAR_OS_PACKAGE_SERVICE_IMLIB=1 -DSOLAR_OS_PACKAGE_SERVICE_VISION=1 \
		-I$(ROOT)/src -Irtsp_stubs -I. -I$(ROOT)/src/services \
		-I$(ROOT)/components/stb_image/include -I$(ROOT)/components/webp_decoder/include -I$(QUIRC_DIR) \
		$(filter-out imlib_test.c vision_test.c,$^) -Wl,--gc-sections -lm -o $@

native_inference_api_test: native_inference_api_test.c inference_test.c \
        $(ROOT)/src/services/solar_os_native_media.c $(ROOT)/src/services/solar_os_inference.c \
        $(ROOT)/src/services/solar_os_tensor_image.c
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -DSOLAR_OS_PACKAGE_SERVICE_INFERENCE=1 \
		-I$(ROOT)/src -Irtsp_stubs -I. -I$(ROOT)/src/services $(filter-out inference_test.c,$^) -lm -o $@

native_video_rtsp_api_test: $(ROOT)/src/services/solar_os_rtsp_receiver.c $(ROOT)/src/services/solar_os_rtsp.c \
        $(ROOT)/src/services/solar_os_rtp.c $(ROOT)/src/services/solar_os_media.c
native_video_api_test native_video_rtsp_api_test: native_video_api_test.c script_media_test.c \
        $(ROOT)/src/services/solar_os_native_media.c $(ROOT)/src/services/solar_os_script_media.c \
        $(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_camera.c $(ROOT)/src/services/solar_os_camera_stream.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -pthread -DSOLAR_OS_PACKAGE_SERVICE_SCRIPT_MEDIA=1 \
		$(if $(filter native_video_rtsp_api_test,$@),-DSOLAR_OS_PACKAGE_SERVICE_RTSP_CLIENT=1,) \
		-Iscript_media_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter-out script_media_test.c,$^) -o $@

TARGETS += imlib_test
TARGETS += imlib_lua_test
imlib_test: imlib_test.c vision_test.c $(ROOT)/src/services/solar_os_imlib.c \
        $(ROOT)/src/services/solar_os_raster_image.c $(ROOT)/src/services/solar_os_vision.c $(IMLIB_SOURCES) $(QUIRC_HOST_OBJECTS)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(IMLIB_FLAGS) -I$(ROOT)/src -Irtsp_stubs -I. -I$(ROOT)/src/services \
		-I$(ROOT)/components/stb_image/include -I$(ROOT)/components/webp_decoder/include -I$(QUIRC_DIR) \
		$(filter-out vision_test.c,$^) -Wl,--gc-sections -lm -o $@

imlib_lua_test: imlib_lua_test.c imlib_test.c vision_test.c $(ROOT)/src/apps/solar_os_lua_imlib.inc \
        $(ROOT)/src/services/solar_os_imlib.c $(ROOT)/src/services/solar_os_raster_image.c \
        $(ROOT)/src/services/solar_os_vision.c $(IMLIB_SOURCES) $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread $(IMLIB_FLAGS) -I$(ROOT)/src -Irtsp_stubs -I. -I$(ROOT)/src/services \
		-I$(ROOT)/src/apps -I$(LUA_DIR) -I$(ROOT)/components/stb_image/include \
		-I$(ROOT)/components/webp_decoder/include -I$(QUIRC_DIR) \
		$(filter-out imlib_test.c vision_test.c %.inc,$^) -Wl,--gc-sections -lm -ldl -o $@
generated/vision/%.o: $(QUIRC_DIR)/%.c $(QUIRC_DIR)/quirc.h $(QUIRC_DIR)/quirc_internal.h
	@mkdir -p generated/vision
	$(CC) $(CFLAGS) -Wno-sign-compare -Wno-unused-parameter \
		-DQUIRC_FLOAT_TYPE=float -DQUIRC_USE_TGMATH=1 \
		-Dmalloc=solar_os_quirc_malloc -Dcalloc=solar_os_quirc_calloc -Dfree=solar_os_quirc_free -c $< -o $@

vision_test: vision_test.c $(ROOT)/src/services/solar_os_vision.c \
		$(ROOT)/src/services/solar_os_raster_image.c $(QUIRC_HOST_OBJECTS)
	$(CC) $(CFLAGS) -Wno-unused-function -D_POSIX_C_SOURCE=200809L -pthread \
		-I$(ROOT)/src -Irtsp_stubs -I. -I$(ROOT)/src/services -I$(QUIRC_DIR) \
		-I$(ROOT)/components/stb_image/include -I$(ROOT)/components/webp_decoder/include $^ -lm -o $@

SCRIPT_MEDIA_TEST_SOURCES := script_media_test.c $(ROOT)/src/services/solar_os_script_media.c \
	$(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_camera.c \
	$(ROOT)/src/services/solar_os_camera_stream.c
script_media_test script_media_rtsp_test: $(SCRIPT_MEDIA_TEST_SOURCES)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -pthread \
		$(if $(filter script_media_rtsp_test,$@),-DSOLAR_OS_PACKAGE_SERVICE_RTSP_CLIENT=1,) \
		-Iscript_media_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(SCRIPT_MEDIA_TEST_SOURCES) -o $@

rtspd_completion_test: rtspd_completion_test.c $(ROOT)/src/shell/solar_os_shell_rtspd_completion.c $(ROOT)/src/shell/solar_os_shell_rtspd_completion.h $(ROOT)/src/services/solar_os_stream.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services -I$(ROOT)/src/shell rtspd_completion_test.c $(ROOT)/src/shell/solar_os_shell_rtspd_completion.c -o $@

indexed_raster_test: indexed_raster_test.c $(ROOT)/src/services/solar_os_indexed_raster.h $(ROOT)/src/services/solar_os_display_surface.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services indexed_raster_test.c -o $@

rgb565_raster_test: rgb565_raster_test.c $(ROOT)/src/services/solar_os_rgb565.h $(ROOT)/src/services/solar_os_display_surface.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services $< -o $@

gfx_mono_raster_test: gfx_mono_raster_test.c $(ROOT)/src/services/solar_os_gfx_mono_raster.h $(ROOT)/src/services/solar_os_display_surface.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services $< -o $@

RTSP_CLIENT_TEST_SOURCES := rtsp_client_test.c $(ROOT)/src/services/solar_os_rtsp_receiver.c $(ROOT)/src/services/solar_os_rtsp.c $(ROOT)/src/services/solar_os_rtp.c $(ROOT)/src/services/solar_os_rtp_jpeg.c $(ROOT)/src/services/solar_os_media.c $(ROOT)/src/services/solar_os_audio_pcm.c $(ROOT)/src/services/solar_os_rtsp_auth.c \
	$(ROOT)/src/services/solar_os_native_rtsp_client.c $(ROOT)/src/services/solar_os_native_handles.c
rtsp_client_test: $(RTSP_CLIENT_TEST_SOURCES) $(ROOT)/src/services/solar_os_rtsp_client.c $(wildcard rtsp_stubs/*.h) $(wildcard rtsp_stubs/freertos/*.h rtsp_stubs/mbedtls/*.h)
	$(CC) $(CFLAGS) -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -pthread -DRTSP_STUBS_PTHREAD_CRITICAL -DSOLAR_OS_PACKAGE_SERVICE_RTSP_CLIENT=1 -Irtsp_stubs -Irtspd_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services $(RTSP_CLIENT_TEST_SOURCES) -lcrypto -o $@

RTSP_AUTH_TEST_SOURCES := $(ROOT)/src/services/solar_os_rtsp_auth.c $(ROOT)/src/services/solar_os_rtsp_receiver.c $(ROOT)/src/services/solar_os_rtsp.c $(ROOT)/src/services/solar_os_rtp.c $(ROOT)/src/services/solar_os_media.c
RTSP_AUTH_TEST_HEADERS := $(wildcard rtsp_stubs/mbedtls/*.h) $(ROOT)/include/solar_os_native_rtsp_auth_abi.h
rtsp_auth_test: rtsp_auth_test.c $(RTSP_AUTH_TEST_SOURCES) $(RTSP_AUTH_TEST_HEADERS)
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Irtsp_stubs -I. -I$(ROOT)/src/services $(filter %.c,$^) -lcrypto -o $@

rtsp_auth_store_test: rtsp_auth_store_test.c rtsp_auth_test.c $(RTSP_AUTH_TEST_SOURCES) $(RTSP_AUTH_TEST_HEADERS) \
        $(ROOT)/src/services/solar_os_native_rtsp_auth.c $(ROOT)/src/services/generated/native_rtsp_auth_dispatch.inc
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -DESP_PLATFORM -DSOLAR_OS_PACKAGE_SERVICE_RTSP_CLIENT=1 -pthread \
		-Inative_abi_stubs -Irtsp_stubs -I. -I$(ROOT)/src/services $(filter-out rtsp_auth_test.c,$(filter %.c,$^)) -lcrypto -o $@

rtsp_receiver_test: rtsp_receiver_test.c $(ROOT)/src/services/solar_os_rtsp_receiver.c $(ROOT)/src/services/solar_os_rtsp.c $(ROOT)/src/services/solar_os_rtp.c $(ROOT)/src/services/solar_os_media.c
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -I. -I$(ROOT)/src/services $^ -o $@

RTSPD_TEST_SOURCES := rtspd_job_test.c $(ROOT)/src/jobs/solar_os_rtspd_options.c \
	$(ROOT)/src/services/solar_os_media.c $(ROOT)/src/services/solar_os_rtp.c \
	$(ROOT)/src/services/solar_os_rtp_jpeg.c $(ROOT)/src/services/solar_os_rtsp.c
rtspd_job_test rtspd_audio_only_test: $(RTSPD_TEST_SOURCES) $(ROOT)/src/jobs/solar_os_rtspd_job.c \
	$(wildcard rtspd_stubs/*.h) $(wildcard rtspd_stubs/*/*.h)
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread \
		$(if $(filter rtspd_audio_only_test,$@),-DSOLAR_OS_PACKAGE_SERVICE_CAMERA=0,) \
		-Irtspd_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/jobs $(RTSPD_TEST_SOURCES) -o $@

all: $(TARGETS)

ble_multi_peer_test: ble_multi_peer_test.c ble_test_support.c $(ROOT)/src/services/solar_os_ble.c $(ROOT)/src/services/solar_os_ble.h
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -include compat.h -Ible_stubs -I. -I$(ROOT)/src/services \
		ble_multi_peer_test.c ble_test_support.c -o $@

ble_nimble_test ble_hid_test ble_server_test ble_coc_test: %: %.c nimble_test_support.c ble_test_support.c \
		$(ROOT)/src/services/solar_os_ble_nimble.c $(ROOT)/src/services/solar_os_ble_hid.c \
		$(ROOT)/src/services/solar_os_hid_report_descriptor.c \
		$(ROOT)/src/services/solar_os_ble_nimble_server.inc $(ROOT)/src/services/solar_os_ble_hid_hosts.inc \
		$(ROOT)/src/services/solar_os_ble_nimble_coc.inc \
		$(ROOT)/src/services/solar_os_ble_hid_name.inc \
		$(wildcard $(ROOT)/src/services/solar_os_ble*.h) \
		$(wildcard ble_stubs/freertos/*.h) \
		$(wildcard nimble_stubs/*/*/*.h) $(wildcard nimble_stubs/*/*.h) \
		$(wildcard nimble_stubs/*.h)
	$(CC) $(CFLAGS) -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -include compat.h \
		-Inimble_stubs -Ible_stubs -I. -I$(ROOT)/src/services \
		$< nimble_test_support.c ble_test_support.c $(ROOT)/src/services/solar_os_hid_report_descriptor.c -o $@


espdl_workers_test espdl_workers_single_test: espdl_workers_test.cpp $(ROOT)/scripts/espdl/worker_runtime.inc
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -pthread \
		$(if $(filter espdl_workers_single_test,$@),-DCONFIG_FREERTOS_NUMBER_OF_CORES=1,) $< -o $@

tensor_image_lua_test: tensor_image_lua_test.c tensor_image_test.c \
        $(ROOT)/src/apps/solar_os_lua_tensor_image.inc $(ROOT)/src/services/solar_os_tensor_image.c $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -Iinference_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/apps -I$(LUA_DIR) $(filter-out tensor_image_test.c %.inc,$^) -lm -o $@

inference_lua_json_test: inference_lua_bindings_test.c inference_test.c \
        $(ROOT)/src/apps/solar_os_lua_inference.inc $(ROOT)/src/services/solar_os_inference.c $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -Wno-unused-function -D_POSIX_C_SOURCE=200809L -pthread -DSOLAR_OS_PACKAGE_SERVICE_JSON=1 \
		-Iinference_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/apps -I$(LUA_DIR) -I$(CJSON_DIR) \
		$(filter-out inference_test.c %.inc,$^) $(CJSON_DIR)/cJSON.c -lm -o $@

inference_test: inference_test.c $(ROOT)/src/services/solar_os_inference.c $(ROOT)/src/services/solar_os_inference.h
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread \
		-Iinference_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

inference_lua_bindings_test: inference_lua_bindings_test.c inference_test.c \
		$(ROOT)/src/apps/solar_os_lua_inference.inc $(ROOT)/src/services/solar_os_inference.c $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -Wno-unused-function -D_POSIX_C_SOURCE=200809L -pthread \
		-Iinference_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/apps -I$(LUA_DIR) $(filter-out inference_test.c %.inc,$^) -lm -o $@

inference_schema_test: inference_schema_test.cpp $(ROOT)/components/espdl_schema/solar_os_espdl_validate.cpp
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -idirafter $(ROOT)/include -I. -I$(ROOT)/src/services \
		-I$(ROOT)/components/espdl_schema/include $^ -o $@

generated/vision/solar_os_lua_vision.inc: $(WRITER_DIR)/solar_os_lua_media.inc
	@mkdir -p generated/vision
	python3 -c 'from pathlib import Path; s = Path("$<").read_text(); Path("$@").write_text(s[s.index("#if SOLAR_OS_PACKAGE_SERVICE_VISION"):])'

vision_lua_bindings_test: vision_lua_bindings_test.c vision_test.c \
		$(ROOT)/src/apps/solar_os_lua_image_rgb.inc \
		$(ROOT)/src/services/solar_os_vision.c $(ROOT)/src/services/solar_os_raster_image.c \
		generated/vision/solar_os_lua_vision.inc $(QUIRC_HOST_OBJECTS) $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -Wno-unused-function -D_POSIX_C_SOURCE=200809L -pthread \
		-Igenerated/vision -I$(ROOT)/src -I$(ROOT)/src/apps -Irtsp_stubs -I. -I$(ROOT)/src/services -I$(QUIRC_DIR) -I$(LUA_DIR) \
		-I$(ROOT)/components/stb_image/include -I$(ROOT)/components/webp_decoder/include \
		$(filter-out vision_test.c %.inc,$^) -lm -o $@

media_lua_bindings_test: media_lua_bindings_test.c $(SCRIPT_MEDIA_TEST_SOURCES) \
		$(WRITER_DIR)/solar_os_lua_media.inc $(LUA_TEST_SOURCES)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -pthread \
		-DSOLAR_OS_PACKAGE_SERVICE_RTSP_CLIENT=1 -DSOLAR_OS_PACKAGE_SERVICE_CAMERA=1 \
		-Iscript_media_stubs -Irtsp_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(WRITER_DIR) -I$(LUA_DIR) media_lua_bindings_test.c $(filter-out script_media_test.c,$(SCRIPT_MEDIA_TEST_SOURCES)) \
		$(LUA_TEST_SOURCES) -lm -o $@

ble_lua_bindings_test: ble_lua_bindings_test.c ble_service_test.c ble_test_support.c \
		$(WRITER_DIR)/solar_os_lua_ble.inc $(ROOT)/src/services/solar_os_ble.c \
		$(ROOT)/src/services/solar_os_native_ble.c $(ROOT)/src/services/solar_os_native_ble_keyboard.c \
		$(ROOT)/src/services/solar_os_native_ble_stream.c $(ROOT)/src/services/solar_os_ble_stream.c \
		$(ROOT)/src/services/solar_os_native_tcp_stream.c $(ROOT)/src/services/solar_os_tcp_stream.c \
		$(ROOT)/src/services/solar_os_port.c $(ROOT)/src/services/solar_os_stream.c \
		$(WRITER_DIR)/solar_os_lua_ble_stream.inc \
		$(WRITER_DIR)/solar_os_lua_tcp_stream.inc ../test_tcp_stream.py \
		script_ble_abi_fixture.h ble_keyboard_abi_backend.h \
		$(ROOT)/src/services/solar_os_ble.h $(ROOT)/src/services/solar_os_ble_backend.h \
		ble_stubs/freertos/semphr.h ble_stubs/freertos/task.h $(LUA_TEST_SOURCES)
	PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=.. python3 -c 'from pathlib import Path; from test_tcp_stream import tcp_headers; tcp_headers(Path("generated/tcp_abi"), with_semaphores=False)'
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -DSOLAR_OS_PACKAGE_SERVICE_BLE=1 -DSOLAR_OS_PACKAGE_SERVICE_BLE_STREAM=1 -DSOLAR_OS_PACKAGE_SERVICE_TCP_STREAM=1 -pthread -include compat.h \
		-Igenerated/tcp_abi -Ible_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(WRITER_DIR) -I$(LUA_DIR) \
		ble_lua_bindings_test.c ble_test_support.c $(ROOT)/src/services/solar_os_ble.c $(ROOT)/src/services/solar_os_native_ble.c \
		$(ROOT)/src/services/solar_os_native_ble_keyboard.c \
		$(ROOT)/src/services/solar_os_native_ble_stream.c $(ROOT)/src/services/solar_os_ble_stream.c \
		$(ROOT)/src/services/solar_os_native_tcp_stream.c $(ROOT)/src/services/solar_os_tcp_stream.c \
		$(ROOT)/src/services/solar_os_port.c $(ROOT)/src/services/solar_os_stream.c \
		$(LUA_TEST_SOURCES) -lm -o $@

ble_service_test: ble_service_test.c ble_test_support.c $(ROOT)/src/services/solar_os_ble.c \
		$(ROOT)/src/services/solar_os_ble.h $(ROOT)/src/services/solar_os_ble_backend.h \
		ble_stubs/freertos/semphr.h ble_stubs/freertos/task.h
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -pthread -include compat.h -Ible_stubs -I. -I$(ROOT)/src/services \
		ble_service_test.c ble_test_support.c $(ROOT)/src/services/solar_os_ble.c -o $@

writer_buffer_test: writer_buffer_test.c $(WRITER_DIR)/solar_os_writer_buffer.c $(WRITER_DIR)/solar_os_writer_buffer.h esp_err.h
	$(CC) $(CFLAGS) -DSOLAR_OS_WRITER_HOST_TEST -I. -I$(WRITER_DIR) \
		writer_buffer_test.c $(WRITER_DIR)/solar_os_writer_buffer.c -o $@

doc_list_test: CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_DOCUMENT=1
doc_list_test: $(ROOT)/src/services/solar_os_native_document.c $(ROOT)/src/services/solar_os_native_document_layout.c \
        $(ROOT)/src/services/solar_os_html.c $(ROOT)/src/services/solar_os_xml.c \
        $(ROOT)/src/services/solar_os_native_handles.c $(ROOT)/include/solar_os_native_document_layout_abi.h
doc_layout_test doc_memory_test doc_list_test: %: %.c doc_test_support.c doc_test_support.h $(ROOT)/src/services/solar_os_doc.c $(ROOT)/src/services/solar_os_doc.h $(ROOT)/src/services/solar_os_paged_array.c
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-variable \
		-D_GNU_SOURCE -ffunction-sections -fdata-sections -include compat.h \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services $(filter %.c,$^) -Wl,--gc-sections -o $@

native_document_api_test: native_document_api_test.c doc_test_support.c \
        $(ROOT)/src/services/solar_os_native_document.c $(ROOT)/src/services/solar_os_doc.c \
        $(ROOT)/src/services/solar_os_paged_array.c $(ROOT)/src/services/solar_os_html.c \
        $(ROOT)/src/services/solar_os_xml.c $(ROOT)/src/services/solar_os_native_handles.c \
        $(ROOT)/include/solar_os_native_document_abi.h
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-variable -DSOLAR_OS_PACKAGE_SERVICE_DOCUMENT=1 \
		-DSOLAR_OS_PACKAGE_SERVICE_IMAGE=1 \
		-D_GNU_SOURCE -ffunction-sections -fdata-sections -include compat.h \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/components/stb_image/include \
		-I$(ROOT)/components/webp_decoder/include $(filter %.c,$^) -Wl,--gc-sections -o $@

native_storage_browser_test: native_storage_browser_test.c doc_test_support.c \
        $(ROOT)/src/services/solar_os_native_ui.c $(ROOT)/src/services/solar_os_storage_browser.c \
        $(ROOT)/src/services/solar_os_native_handles.c $(ROOT)/include/solar_os_native_storage_browser_abi.h
	$(CC) $(CFLAGS) -DSOLAR_OS_PACKAGE_SERVICE_STORAGE_BROWSER=1 -D_GNU_SOURCE \
		-include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services $(filter %.c,$^) -o $@

writer_files_test: writer_files_test.c $(WRITER_DIR)/solar_os_writer_files.c $(WRITER_DIR)/solar_os_writer_files.h esp_err.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I. -I$(ROOT)/src/services -I$(WRITER_DIR) \
		writer_files_test.c $(WRITER_DIR)/solar_os_writer_files.c -o $@

file_search_test: file_search_test.c $(WRITER_DIR)/solar_os_file_search.h $(ROOT)/src/services/solar_os_text_search.c
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services -I$(WRITER_DIR) \
		file_search_test.c $(ROOT)/src/services/solar_os_text_search.c -o $@

file_shortcuts_test: file_shortcuts_test.c $(WRITER_DIR)/solar_os_file_shortcuts.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services -I$(WRITER_DIR) \
		file_shortcuts_test.c -o $@

sketch_canvas_test: sketch_canvas_test.c $(WRITER_DIR)/solar_os_sketch_canvas.c $(WRITER_DIR)/solar_os_sketch_canvas.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(WRITER_DIR) \
		sketch_canvas_test.c $(WRITER_DIR)/solar_os_sketch_canvas.c -o $@

launcher_layout_test: launcher_layout_test.c $(WRITER_DIR)/solar_os_launcher_layout.c $(WRITER_DIR)/solar_os_launcher_layout.h
	$(CC) $(CFLAGS) -I$(WRITER_DIR) \
		launcher_layout_test.c $(WRITER_DIR)/solar_os_launcher_layout.c -o $@

display_layout_test: display_layout_test.c $(ROOT)/src/services/solar_os_display_layout_core.c $(ROOT)/src/services/solar_os_display_layout_core.h $(ROOT)/include/solar_os_display_layout_types_v1.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		display_layout_test.c $(ROOT)/src/services/solar_os_display_layout_core.c -o $@

gfx_icons_test: gfx_icons_test.c $(ROOT)/src/services/solar_os_gfx_icons.c \
		$(ROOT)/src/services/solar_os_gfx.h \
		$(ROOT)/src/services/solar_os_gfx_icons.h \
		$(ROOT)/src/services/solar_os_gfx_icon_table.inc esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		gfx_icons_test.c $(ROOT)/src/services/solar_os_gfx_icons.c -o $@

text_search_test: text_search_test.c $(ROOT)/src/services/solar_os_text_search.c \
        $(ROOT)/src/services/solar_os_text_search.h $(ROOT)/src/services/solar_os_native_ui.c \
        $(ROOT)/include/solar_os_native_text_search_abi.h
	$(CC) $(CFLAGS) -DSOLAR_OS_PACKAGE_SERVICE_TEXT_SEARCH=1 -I. -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

syntax_test: syntax_test.c $(ROOT)/src/services/solar_os_syntax.c $(ROOT)/src/services/solar_os_syntax.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		syntax_test.c $(ROOT)/src/services/solar_os_syntax.c -o $@

shell_parse_test: shell_parse_test.c $(ROOT)/src/shell/solar_os_shell_parse.c $(ROOT)/src/shell/solar_os_shell_parse.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/shell \
		shell_parse_test.c $(ROOT)/src/shell/solar_os_shell_parse.c -o $@

shell_launch_test: shell_launch_test.c $(ROOT)/src/shell/solar_os_shell_launch.c $(ROOT)/src/shell/solar_os_shell_launch.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/shell \
		shell_launch_test.c $(ROOT)/src/shell/solar_os_shell_launch.c -o $@

shell_line_test: shell_line_test.c $(ROOT)/src/shell/solar_os_shell_line.c $(ROOT)/src/shell/solar_os_shell_line.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/shell \
		shell_line_test.c $(ROOT)/src/shell/solar_os_shell_line.c -o $@

shell_completion_test: shell_completion_test.c $(ROOT)/src/shell/solar_os_shell_completion.c $(ROOT)/src/shell/solar_os_shell_completion.h $(ROOT)/src/shell/solar_os_shell_parse.c $(ROOT)/src/shell/solar_os_shell_parse.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/shell \
		shell_completion_test.c $(ROOT)/src/shell/solar_os_shell_completion.c \
		$(ROOT)/src/shell/solar_os_shell_parse.c -o $@

gesture_completion_test: gesture_completion_test.c $(ROOT)/src/shell/solar_os_shell_gesture_completion.c $(ROOT)/src/shell/solar_os_shell_gesture_completion.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services -I$(ROOT)/src/shell \
		gesture_completion_test.c $(ROOT)/src/shell/solar_os_shell_gesture_completion.c -o $@

shell_diag_test: shell_diag_test.c $(ROOT)/src/shell/solar_os_shell_common.c $(ROOT)/src/shell/solar_os_shell_common.h $(ROOT)/src/shell/solar_os_shell_io.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -ffunction-sections -fdata-sections \
		-include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/shell -I$(ROOT)/components/u8g2/src/clib \
		shell_diag_test.c $(ROOT)/src/shell/solar_os_shell_common.c \
		-Wl,--gc-sections -o $@

shell_startup_policy_test: shell_startup_policy_test.c $(ROOT)/src/apps/solar_os_shell_startup_policy.c $(ROOT)/src/apps/solar_os_shell_startup_policy.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/apps \
		shell_startup_policy_test.c $(ROOT)/src/apps/solar_os_shell_startup_policy.c -o $@

scheduler_test: scheduler_test.c $(ROOT)/src/solar_os_scheduler.c $(ROOT)/src/solar_os_scheduler.h esp_timer.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src \
		scheduler_test.c $(ROOT)/src/solar_os_scheduler.c -o $@

SCRIPT_LIFECYCLE_TEST_SOURCES := script_lifecycle_test.c $(ROOT)/src/services/solar_os_script_lifecycle.c \
        $(ROOT)/src/services/solar_os_script_runner.c $(ROOT)/src/services/solar_os_native_script_runner.c
script_lifecycle_test: $(SCRIPT_LIFECYCLE_TEST_SOURCES) $(ROOT)/src/services/solar_os_script_lifecycle.h \
        $(ROOT)/src/services/solar_os_script_runner.h \
        $(ROOT)/include/solar_os_native_script_runner_abi.h $(ROOT)/src/services/generated/native_script_runner_dispatch.inc \
        freertos/FreeRTOS.h freertos/task.h
	$(CC) $(CFLAGS) -DconfigTICK_RATE_HZ=1000 -DSOLAR_OS_PACKAGE_SERVICE_SCRIPT_RUNNER=1 \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services -include compat.h $(SCRIPT_LIFECYCLE_TEST_SOURCES) -o $@

TARGETS += native_logic_test
NATIVE_LOGIC_TEST_SOURCES := native_logic_test.c $(ROOT)/src/services/solar_os_logic.c \
        $(ROOT)/src/services/solar_os_native_logic.c
native_logic_test: $(NATIVE_LOGIC_TEST_SOURCES) $(wildcard logic_stubs/*.h logic_stubs/*/*.h) \
        $(ROOT)/include/solar_os_native_logic_abi.h $(ROOT)/src/services/generated/native_logic_dispatch.inc
	$(CC) $(CFLAGS) -DSOLAR_OS_PACKAGE_SERVICE_LOGIC=1 -DESP_ERR_NOT_ALLOWED=0x10f \
		-Ilogic_stubs -Igpio_controller_stubs -I. -I$(ROOT)/src/services -I$(ROOT)/src \
		$(NATIVE_LOGIC_TEST_SOURCES) -o $@

app_file_types_test: app_file_types_test.c $(ROOT)/src/apps/solar_os_app_file_types.c $(ROOT)/src/apps/solar_os_app_file_types.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/apps \
		app_file_types_test.c $(ROOT)/src/apps/solar_os_app_file_types.c -o $@

gameboy_support_test: gameboy_support_test.c $(GAMEBOY_DIR)/solar_os_gameboy_rom.c $(GAMEBOY_DIR)/solar_os_gameboy_rom.h $(GAMEBOY_DIR)/solar_os_gameboy_video.c $(GAMEBOY_DIR)/solar_os_gameboy_video.h $(GAMEBOY_DIR)/apu.c $(GAMEBOY_DIR)/vendor/peanut_gb/peanut_gb.h $(GAMEBOY_DIR)/vendor/peanut_gb/minigb_apu.c $(GAMEBOY_DIR)/vendor/peanut_gb/minigb_apu.h
	$(CC) $(CFLAGS) -Wno-unused-function -Wno-unused-variable \
		-I$(GAMEBOY_DIR) \
		gameboy_support_test.c $(GAMEBOY_DIR)/solar_os_gameboy_rom.c \
		$(GAMEBOY_DIR)/solar_os_gameboy_video.c \
		$(GAMEBOY_DIR)/apu.c -o $@

storage_mounts_test storage_usb_mounts_test: storage_mounts_test.c $(ROOT)/src/services/solar_os_storage.c $(ROOT)/src/services/solar_os_storage.h esp_log.h ff.h solar_os_board.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -ffunction-sections -fdata-sections -include compat.h \
		$(if $(filter storage_usb_mounts_test,$@),-DSOLAR_OS_PACKAGE_SERVICE_USB_STORAGE=1,) \
		-I. -I$(ROOT)/src/services -I$(ROOT)/src/board -I$(ROOT)/src/drivers \
		storage_mounts_test.c $(ROOT)/src/services/solar_os_storage.c \
		-Wl,--gc-sections,--wrap=fwrite,--wrap=fsync,--wrap=fclose,--wrap=rename -o $@

json_scan_test: json_scan_test.c $(ROOT)/src/services/solar_os_json_scan.c $(ROOT)/src/services/solar_os_json_scan.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		json_scan_test.c $(ROOT)/src/services/solar_os_json_scan.c -o $@

native_elf_test: native_elf_test.c $(ROOT)/src/services/solar_os_native_elf.c $(ROOT)/src/services/solar_os_native_elf.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		native_elf_test.c $(ROOT)/src/services/solar_os_native_elf.c -o $@

keys_test: keys_test.c $(ROOT)/src/services/solar_os_keys.c $(ROOT)/src/services/solar_os_keys.h $(ROOT)/include/solar_os_key_codes.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		keys_test.c $(ROOT)/src/services/solar_os_keys.c -o $@

input_test touch_gesture_test input_route_test keyboard_layout_test: %: %.c input_test.c $(KEYBOARD_LAYOUTS_HEADER) $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_input.h $(ROOT)/src/services/solar_os_input_route.h $(ROOT)/src/services/solar_os_input_route.inc $(ROOT)/src/services/solar_os_keys.c $(ROOT)/src/services/solar_os_keys.h $(ROOT)/include/solar_os_key_codes.h $(ROOT)/src/services/solar_os_memory.h esp_timer.h nvs.h freertos/FreeRTOS.h
	$(CC) $(CFLAGS) -include compat.h -I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/services \
		$< $(ROOT)/src/services/solar_os_input.c \
		$(ROOT)/src/services/solar_os_keys.c -o $@

input_action_match_test: input_action_match_test.c $(ROOT)/src/services/solar_os_input_action_match.c $(ROOT)/src/services/solar_os_input_action_match.h $(ROOT)/src/services/solar_os_input_actions.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		input_action_match_test.c $(ROOT)/src/services/solar_os_input_action_match.c -o $@

gesture_command_test: gesture_command_test.c $(ROOT)/src/shell/solar_os_shell_input.c $(ROOT)/src/shell/solar_os_shell_parse.c
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -include compat.h \
		-I. -I$(ROOT)/src -I$(ROOT)/src/shell -I$(ROOT)/src/services \
		$< $(ROOT)/src/shell/solar_os_shell_parse.c -Wl,--gc-sections -o $@

unistroke_test graffiti_test: CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_UNISTROKE=1
graffiti_test: CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_GRAFFITI=1
graffiti_test: $(ROOT)/src/services/solar_os_graffiti.c $(ROOT)/src/services/solar_os_graffiti.h
unistroke_test graffiti_test: %: %.c $(ROOT)/src/services/solar_os_unistroke.c \
        $(ROOT)/src/services/solar_os_unistroke.h $(ROOT)/src/services/solar_os_native_ui.c \
        $(ROOT)/include/solar_os_native_gesture_abi.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@

board_caps_test: board_caps_test.c $(ROOT)/src/services/solar_os_board_caps.c $(ROOT)/src/services/solar_os_board_caps.h solar_os_board.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		-DSOLAR_OS_BOARD_ID='"host"' -DSOLAR_OS_BOARD_NAME='"Host test board"' \
		-DSOLAR_OS_BOARD_PSRAM_BYTES=8388608U \
		-DSOLAR_OS_BOARD_HAS_PSRAM=1 -DSOLAR_OS_BOARD_HAS_DISPLAY=1 \
		-DSOLAR_OS_BOARD_HAS_GFX=1 -DSOLAR_OS_BOARD_HAS_CDC=1 \
		-DSOLAR_OS_BOARD_HAS_UART=1 -DSOLAR_OS_BOARD_HAS_I2C=1 \
		-DSOLAR_OS_BOARD_HAS_SPI=1 -DSOLAR_OS_BOARD_HAS_RTC=1 \
		-DSOLAR_OS_BOARD_HAS_BATTERY=1 -DSOLAR_OS_BOARD_HAS_AUDIO=1 \
		-DSOLAR_OS_BOARD_HAS_AUDIO_INPUT=1 -DSOLAR_OS_BOARD_HAS_WIFI=1 \
		-DSOLAR_OS_BOARD_HAS_BLE=1 -DSOLAR_OS_BOARD_HAS_GPIO=1 \
		-DSOLAR_OS_BOARD_HAS_POINTER=1 \
		-DSOLAR_OS_BOARD_HAS_STREAMING_DISPLAY=1 \
		-DSOLAR_OS_BOARD_HAS_ADC=1 -DSOLAR_OS_BOARD_HAS_PWM=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_GPIO=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_I2C=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_SPI=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_UART=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_ADC=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_PWM=1 \
		-DSOLAR_OS_BOARD_HAS_EXPANSION_I2S=1 -DSOLAR_OS_BOARD_HAS_KEY=1 \
		-DSOLAR_OS_BOARD_HAS_TEMPERATURE=1 \
		-DSOLAR_OS_BOARD_HAS_HUMIDITY=1 -DSOLAR_OS_BOARD_HAS_SIMD=1 \
		board_caps_test.c $(ROOT)/src/services/solar_os_board_caps.c -o $@

hid_keyboard_report_test: hid_keyboard_report_test.c $(ROOT)/src/services/solar_os_hid_keyboard_report.c $(ROOT)/src/services/solar_os_hid_keyboard_report.h $(ROOT)/src/services/solar_os_hid_report_descriptor.c $(ROOT)/src/services/solar_os_hid_report_descriptor.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		hid_keyboard_report_test.c $(ROOT)/src/services/solar_os_hid_keyboard_report.c $(ROOT)/src/services/solar_os_hid_report_descriptor.c -o $@

ble_keyboard_scan_policy_test: ble_keyboard_scan_policy_test.c $(ROOT)/src/services/solar_os_ble_keyboard_scan_policy.c $(ROOT)/src/services/solar_os_ble_keyboard_scan_policy.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		ble_keyboard_scan_policy_test.c $(ROOT)/src/services/solar_os_ble_keyboard_scan_policy.c -o $@

ps2_keyboard_job_test: ps2_keyboard_job_test.c input_test.c $(KEYBOARD_LAYOUTS_HEADER) $(ROOT)/src/jobs/solar_os_ps2_keyboard_job.c $(ROOT)/src/jobs/solar_os_ps2_keyboard_job.h $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_input.h $(ROOT)/src/services/solar_os_input_route.inc $(ROOT)/src/services/solar_os_keys.c
	$(CC) $(CFLAGS) -include compat.h -I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/jobs -I$(ROOT)/src/services \
		ps2_keyboard_job_test.c $(ROOT)/src/jobs/solar_os_ps2_keyboard_job.c \
		$(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c -o $@

TARGETS += ps2_bus_test
ps2_bus_test: ps2_bus_test.c $(ROOT)/src/drivers/ps2_bus.c $(ROOT)/src/drivers/ps2_bus.h \
        $(ROOT)/include/solar_os_native_bus_abi.h $(wildcard logic_stubs/*/*.h)
	$(CC) $(CFLAGS) -DGPIO_MODE_INPUT_OUTPUT_OD=3 -DGPIO_INTR_NEGEDGE=2 -DconfigTICK_RATE_HZ=1000 \
		-Igpio_controller_stubs -Ilr11xx_stubs -Ilogic_stubs -I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

ps2_keyboard_test: ps2_keyboard_test.c $(ROOT)/src/services/solar_os_ps2_keyboard.c $(ROOT)/src/services/solar_os_ps2_keyboard.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		ps2_keyboard_test.c $(ROOT)/src/services/solar_os_ps2_keyboard.c -o $@

ps2_mouse_test: ps2_mouse_test.c $(ROOT)/src/services/solar_os_ps2_mouse.c $(ROOT)/src/services/solar_os_ps2_mouse.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		ps2_mouse_test.c $(ROOT)/src/services/solar_os_ps2_mouse.c -o $@

cardkb_codec_test: cardkb_codec_test.c $(ROOT)/src/services/solar_os_cardkb_codec.c $(ROOT)/src/services/solar_os_cardkb_codec.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		cardkb_codec_test.c $(ROOT)/src/services/solar_os_cardkb_codec.c -o $@

$(KEYMAP_GENERATED_HEADERS) &: $(KEYMAP_INPUTS)
	python3 $(ROOT)/scripts/generate_keymaps.py --output-dir $(MANUAL_GENERATED_DIR)

$(KEYBOARD_LAYOUTS_HEADER): $(KEYBOARD_LAYOUT_INPUTS)
	python3 $(ROOT)/scripts/compile_keyboard_layouts.py --output $@

inputronic_keyboard_test matrix_keyboard_test: $(KEYMAP_GENERATED_HEADERS)

inputronic_keyboard_test: inputronic_keyboard_test.c $(wildcard $(ROOT)/src/services/solar_os_inputronic_keyboard*) $(wildcard $(ROOT)/src/services/solar_os_lilygo_pager_keyboard*) $(wildcard $(ROOT)/src/services/solar_os_tca8418*) $(wildcard $(ROOT)/src/services/solar_os_matrix_keyboard*) $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) $(wildcard $(ROOT)/src/services/solar_os_backlight*) nvs.h $(wildcard inputronic_stubs/*.h inputronic_stubs/freertos/*.h inputronic_stubs/driver/*.h)
	$(CC) $(CFLAGS) -include compat.h -I$(MANUAL_GENERATED_DIR) -Iinputronic_stubs -Iexpansion_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) \
		inputronic_keyboard_test.c $(ROOT)/src/services/solar_os_input_keymap.c \
		$(ROOT)/src/services/solar_os_input_keymap_mapper.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c $(CJSON_DIR)/cJSON.c -lm \
		$(ROOT)/src/services/solar_os_matrix_keyboard.c \
		$(ROOT)/src/services/solar_os_backlight.c \
		$(ROOT)/src/services/solar_os_inputronic_keyboard_profile.c -o $@

matrix_keyboard_test: matrix_keyboard_test.c keymap_memory_stub.c $(wildcard $(ROOT)/src/services/solar_os_matrix_keyboard*) $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) $(wildcard $(ROOT)/src/services/solar_os_inputronic_keyboard_profile*) $(wildcard $(ROOT)/src/services/solar_os_lilygo_pager_keyboard*) $(wildcard inputronic_stubs/*.h inputronic_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -include compat.h \
		-I$(MANUAL_GENERATED_DIR) -Iinputronic_stubs -Iexpansion_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) \
		matrix_keyboard_test.c keymap_memory_stub.c $(ROOT)/src/services/solar_os_input_keymap_mapper.c $(ROOT)/src/services/solar_os_matrix_keyboard.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c \
		$(ROOT)/src/services/solar_os_inputronic_keyboard_profile.c \
		$(ROOT)/src/services/solar_os_lilygo_pager_keyboard.c $(CJSON_DIR)/cJSON.c \
		-Wl,--gc-sections -lm -o $@

input_keymap_service_test: input_keymap_service_test.c $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) $(wildcard inputronic_stubs/freertos/*.h)
	$(CC) $(CFLAGS) -include compat.h -Iinputronic_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) input_keymap_service_test.c \
		$(ROOT)/src/services/solar_os_input_keymap.c $(ROOT)/src/services/solar_os_input_keymap_mapper.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c $(CJSON_DIR)/cJSON.c -lm -o $@

qemu_input_test: qemu_input_test.c input_test.c $(KEYBOARD_LAYOUTS_HEADER) $(ROOT)/src/services/solar_os_qemu_input_codec.c $(ROOT)/src/services/solar_os_qemu_input_codec.h $(ROOT)/include/solar_os_qemu_input_protocol.h $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c
	$(CC) $(CFLAGS) -include compat.h -I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/services \
		qemu_input_test.c $(ROOT)/src/services/solar_os_qemu_input_codec.c \
		$(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c -o $@

input_keymap_layout_test: input_keymap_layout_test.c input_test.c $(KEYBOARD_LAYOUTS_HEADER) $(wildcard $(ROOT)/src/services/solar_os_input_keymap*) $(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_input.h $(ROOT)/src/services/solar_os_input_route.inc $(ROOT)/src/services/solar_os_keys.c $(ROOT)/src/services/solar_os_input_composition.c
	$(CC) $(CFLAGS) -include compat.h -I. -I$(MANUAL_GENERATED_DIR) \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(CJSON_DIR) input_keymap_layout_test.c \
		$(ROOT)/src/services/solar_os_input.c $(ROOT)/src/services/solar_os_keys.c \
		$(ROOT)/src/services/solar_os_input_keymap.c $(ROOT)/src/services/solar_os_input_keymap_mapper.c \
		$(ROOT)/src/services/solar_os_input_keymap_json.c $(ROOT)/src/services/solar_os_input_composition.c $(CJSON_DIR)/cJSON.c -lm -o $@

ubx_test: ubx_test.c $(ROOT)/src/drivers/ubx.c $(ROOT)/src/drivers/ubx.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/drivers \
		ubx_test.c $(ROOT)/src/drivers/ubx.c -o $@

gnss_output_test: gnss_output_test.c gnss_output_fixture.h $(ROOT)/src/drivers/gnss_output.c $(ROOT)/src/drivers/gnss_output.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		gnss_output_test.c $(ROOT)/src/drivers/gnss_output.c -o $@

nmea_test: nmea_test.c $(ROOT)/src/drivers/nmea.c $(ROOT)/src/drivers/nmea.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/drivers \
		nmea_test.c $(ROOT)/src/drivers/nmea.c -o $@

nmea_gnss_test: nmea_gnss_test.c gnss_output_fixture.h $(ROOT)/src/drivers/nmea.c $(ROOT)/src/drivers/nmea.h \
        $(ROOT)/src/drivers/gnss_output.c $(ROOT)/src/drivers/gnss_output.h \
        $(ROOT)/src/services/solar_os_nmea_gnss.c $(ROOT)/src/services/solar_os_nmea_gnss.h \
        $(ROOT)/src/services/solar_os_gnss.c $(ROOT)/src/services/solar_os_gnss.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h \
		-Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		nmea_gnss_test.c $(ROOT)/src/drivers/nmea.c $(ROOT)/src/drivers/gnss_output.c \
		$(ROOT)/src/services/solar_os_gnss.c -o $@

sx1262_test: sx1262_test.c $(ROOT)/src/drivers/sx1262.c $(ROOT)/src/drivers/sx1262.h
	$(CC) $(CFLAGS) -include compat.h \
		-Igpio_controller_stubs -Iinputronic_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers sx1262_test.c -o $@

gnss_service_test: gnss_service_test.c $(ROOT)/src/services/solar_os_gnss.c $(ROOT)/src/services/solar_os_gnss.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		gnss_service_test.c $(ROOT)/src/services/solar_os_gnss.c -o $@

haptic_service_test: haptic_service_test.c $(ROOT)/src/services/solar_os_haptic.c $(ROOT)/src/services/solar_os_haptic.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		haptic_service_test.c $(ROOT)/src/services/solar_os_haptic.c -o $@

charger_service_test: charger_service_test.c $(ROOT)/src/services/solar_os_charger.c $(ROOT)/src/services/solar_os_charger.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		charger_service_test.c $(ROOT)/src/services/solar_os_charger.c -o $@

TARGETS += bq27220_test

bq27220_test: bq27220_test.c $(ROOT)/src/services/solar_os_bq27220.c \
		$(ROOT)/src/services/solar_os_bq27220.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services bq27220_test.c \
		$(ROOT)/src/services/solar_os_bq27220.c -o $@
all: bq27220_test

TARGETS += bq25616_service_test

bq25616_service_test: bq25616_service_test.c $(ROOT)/src/services/solar_os_bq25616.c \
		$(ROOT)/src/services/solar_os_bq25616.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ie1003_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services bq25616_service_test.c \
		$(ROOT)/src/services/solar_os_bq25616.c -o $@
all: bq25616_service_test

# Runtime descriptor validation and attachment for the Sticky power wiring.
TARGETS += sticky_power_wiring_test

STICKY_WIRING_SOURCES := sticky_power_wiring_test.c \
	$(ROOT)/src/services/solar_os_bq25616.c \
	$(ROOT)/src/services/solar_os_bq25616_driver.c \
	$(ROOT)/src/services/solar_os_bq27220.c \
	$(ROOT)/src/services/solar_os_bq27220_driver.c \
	$(ROOT)/src/services/solar_os_charger.c \
	$(ROOT)/src/services/solar_os_expansion.c

sticky_power_wiring_test: $(STICKY_WIRING_SOURCES) \
		$(wildcard wiring_stubs/*.h)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_EXPANSION=1 \
		-ffunction-sections -fdata-sections -include compat.h \
		-Iwiring_stubs -Iexpansion_stubs -Ie1003_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services \
		$(STICKY_WIRING_SOURCES) -Wl,--gc-sections -o $@
all: sticky_power_wiring_test

CAMERA_EXPANSION_SOURCES := camera_expansion_test.c $(ROOT)/src/drivers/solar_os_camera_esp32.c \
	$(ROOT)/src/services/solar_os_camera.c $(ROOT)/src/services/solar_os_camera_stream.c \
	$(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_resources.c
camera_expansion_test: $(CAMERA_EXPANSION_SOURCES) $(wildcard camera_stubs/*.h camera_stubs/*/*.h) \
	$(ROOT)/src/services/solar_os_camera.h $(ROOT)/src/services/solar_os_stream.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Icamera_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		$(CAMERA_EXPANSION_SOURCES) -o $@

camera_expansion_non_s3_test: $(CAMERA_EXPANSION_SOURCES) $(wildcard camera_stubs/*.h camera_stubs/*/*.h) \
	$(ROOT)/src/services/solar_os_camera.h $(ROOT)/src/services/solar_os_stream.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DCONFIG_IDF_TARGET_ESP32S3=0 -include compat.h \
		-Icamera_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers $(CAMERA_EXPANSION_SOURCES) -o $@

camera_expansion_default_drive_test: $(CAMERA_EXPANSION_SOURCES) $(wildcard camera_stubs/*.h camera_stubs/*/*.h) \
	$(ROOT)/src/services/solar_os_camera.h $(ROOT)/src/services/solar_os_stream.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DCAMERA_TEST_GENERIC_BOARD=1 -include compat.h \
		-Icamera_stubs -Iexpansion_stubs -I. -I$(ROOT)/include -I$(ROOT)/src \
		-I$(ROOT)/src/services -I$(ROOT)/src/drivers $(CAMERA_EXPANSION_SOURCES) -o $@

camera_service_test: camera_service_test.c $(ROOT)/src/services/solar_os_camera.c $(ROOT)/src/services/solar_os_camera.h \
		$(ROOT)/src/services/solar_os_native_camera.c $(ROOT)/src/services/solar_os_native_handles.c \
		$(ROOT)/src/services/solar_os_native_device_providers.c $(ROOT)/src/services/solar_os_camera_stream.c \
		$(ROOT)/src/services/solar_os_stream.c \
		$(ROOT)/include/solar_os_native_camera_abi.h $(ROOT)/src/services/generated/native_camera_dispatch.inc
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_CAMERA=1 -include compat.h \
		-ffunction-sections -fdata-sections -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter %.c,$^) -Wl,--gc-sections -o $@

mjpeg_test: mjpeg_test.c $(ROOT)/src/services/solar_os_mjpeg.c $(ROOT)/src/services/solar_os_mjpeg.h \
        $(ROOT)/src/services/solar_os_native_mjpeg.c $(ROOT)/src/services/solar_os_native_handles.c \
        $(ROOT)/include/solar_os_native_mjpeg_abi.h $(ROOT)/src/services/generated/native_mjpeg_dispatch.inc
	$(CC) $(CFLAGS) -DSOLAR_OS_PACKAGE_SERVICE_IMAGE=1 -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

media_test: media_test.c $(ROOT)/src/services/solar_os_media.c \
		$(ROOT)/src/services/solar_os_rtp.c \
		$(ROOT)/src/services/solar_os_rtp_jpeg.c \
		$(ROOT)/src/services/solar_os_rtsp.c \
		$(ROOT)/src/services/solar_os_media.h $(ROOT)/src/services/solar_os_rtp.h \
		$(ROOT)/src/services/solar_os_rtp_jpeg.h \
		$(ROOT)/src/services/solar_os_rtsp.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		media_test.c $(ROOT)/src/services/solar_os_media.c \
		$(ROOT)/src/services/solar_os_rtp.c \
		$(ROOT)/src/services/solar_os_rtp_jpeg.c \
		$(ROOT)/src/services/solar_os_rtsp.c -o $@

http_server_test: http_server_test.c $(ROOT)/src/services/solar_os_http_server.c $(ROOT)/src/services/solar_os_http_server.h \
        $(ROOT)/src/services/solar_os_native_http_server.c $(ROOT)/src/services/solar_os_native_handles.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -pthread -include compat.h \
		-DSOLAR_OS_PACKAGE_SERVICE_HTTP_SERVER=1 \
		-Ihttp_server_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services $(filter %.c,$^) -o $@

pca9685_test: pca9685_test.c $(ROOT)/src/drivers/pca9685.c $(ROOT)/src/drivers/pca9685.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		pca9685_test.c $(ROOT)/src/drivers/pca9685.c -o $@

pca9685_expansion_test: pca9685_expansion_test.c $(ROOT)/src/drivers/pca9685.c $(ROOT)/src/drivers/pca9685.h \
		$(ROOT)/src/services/solar_os_pca9685.c $(ROOT)/src/services/solar_os_pca9685.h \
		$(ROOT)/src/services/solar_os_pca9685_driver.c $(ROOT)/src/services/solar_os_pwm.c \
		$(ROOT)/src/services/solar_os_pwm.h $(ROOT)/src/services/solar_os_servo.c $(ROOT)/src/services/solar_os_servo.h \
		pwm_stubs/freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DESP_ERR_NOT_ALLOWED=0x10b -DSOLAR_OS_PACKAGE_DRIVER_PWM_NATIVE=0 \
		-include compat.h -Ipwm_stubs -Iexpansion_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		pca9685_expansion_test.c $(ROOT)/src/drivers/pca9685.c $(ROOT)/src/services/solar_os_pca9685.c \
		$(ROOT)/src/services/solar_os_pca9685_driver.c $(ROOT)/src/services/solar_os_pwm.c \
		$(ROOT)/src/services/solar_os_servo.c $(SERVO_STREAM_SOURCES) -pthread -lm -o $@

drv8830_test: drv8830_test.c $(ROOT)/src/drivers/drv8830.c $(ROOT)/src/drivers/drv8830.h \
		$(ROOT)/src/services/solar_os_drv8830.c $(ROOT)/src/services/solar_os_drv8830.h \
		$(ROOT)/src/services/solar_os_drv8830_driver.c $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_motor.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Igpio_controller_stubs -Ipwm_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		drv8830_test.c $(ROOT)/src/drivers/drv8830.c $(ROOT)/src/services/solar_os_drv8830.c \
		$(ROOT)/src/services/solar_os_drv8830_driver.c $(ROOT)/src/services/solar_os_motor.c $(MOTION_ENDPOINT_SOURCES) -pthread -lm -o $@

encoder_service_test: encoder_service_test.c $(ROOT)/src/services/solar_os_encoder.c $(ROOT)/src/services/solar_os_encoder.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipwm_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services encoder_service_test.c $(ROOT)/src/services/solar_os_encoder.c $(MOTION_ENDPOINT_SOURCES) -pthread -lm -o $@

pcnt_encoder_test: pcnt_encoder_test.c encoder_service_test.c $(wildcard encoder_stubs/driver/*.h) \
		$(wildcard $(ROOT)/src/drivers/pcnt_encoder.*) $(wildcard $(ROOT)/src/services/solar_os_pcnt_encoder*) \
		$(ROOT)/src/services/solar_os_encoder.c $(ROOT)/src/services/solar_os_encoder.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Iencoder_stubs -Ipwm_stubs -Iexpansion_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/drivers -I$(ROOT)/src/services pcnt_encoder_test.c \
		$(ROOT)/src/drivers/pcnt_encoder.c $(ROOT)/src/services/solar_os_pcnt_encoder.c \
		$(ROOT)/src/services/solar_os_pcnt_encoder_driver.c $(ROOT)/src/services/solar_os_encoder.c $(MOTION_ENDPOINT_SOURCES) -pthread -lm -o $@

motor_service_test: motor_service_test.c $(ROOT)/src/services/solar_os_motor.c $(ROOT)/src/services/solar_os_motor.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ipwm_stubs -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services motor_service_test.c $(ROOT)/src/services/solar_os_motor.c $(MOTION_ENDPOINT_SOURCES) -pthread -lm -o $@

drv2605_test: drv2605_test.c $(ROOT)/src/drivers/drv2605.c $(ROOT)/src/drivers/drv2605.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		drv2605_test.c $(ROOT)/src/drivers/drv2605.c -o $@

bq25896_test: bq25896_test.c $(ROOT)/src/drivers/bq25896.c $(ROOT)/src/drivers/bq25896.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		bq25896_test.c $(ROOT)/src/drivers/bq25896.c -o $@

axp2101_test: axp2101_test.c $(ROOT)/src/drivers/axp2101.c $(ROOT)/src/drivers/axp2101.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		axp2101_test.c $(ROOT)/src/drivers/axp2101.c -o $@

qmi8658_test: qmi8658_test.c $(ROOT)/src/drivers/qmi8658.c $(ROOT)/src/drivers/qmi8658.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		qmi8658_test.c $(ROOT)/src/drivers/qmi8658.c -lm -o $@

max17048_test: max17048_test.c $(ROOT)/src/drivers/max17048.c $(ROOT)/src/drivers/max17048.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		max17048_test.c $(ROOT)/src/drivers/max17048.c -o $@

mgc3130_test: mgc3130_test.c $(ROOT)/src/drivers/mgc3130.c $(ROOT)/src/drivers/mgc3130.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		mgc3130_test.c $(ROOT)/src/drivers/mgc3130.c -o $@

sim7670_test: sim7670_test.c $(ROOT)/src/drivers/sim7670.c $(ROOT)/src/drivers/sim7670.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I. -I$(ROOT)/src/drivers \
		sim7670_test.c $(ROOT)/src/drivers/sim7670.c -o $@

modem_service_test: modem_service_test.c $(ROOT)/src/services/solar_os_modem.c $(ROOT)/src/services/solar_os_modem.h $(ROOT)/src/services/solar_os_native_device.c \
		$(ROOT)/src/services/solar_os_native_modem_provider.c $(ROOT)/src/services/solar_os_native_handles.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_MODEM=1 -include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

imu_service_test: imu_service_test.c $(ROOT)/src/services/solar_os_imu.c $(ROOT)/src/services/solar_os_imu.h $(ROOT)/src/services/solar_os_stream.c motion_endpoint_clock.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		$(filter %.c,$^) -lm -o $@

bhi260ap_codec_test: bhi260ap_codec_test.c $(ROOT)/src/drivers/bhi260ap_codec.c \
		$(ROOT)/src/drivers/bhi260ap_codec.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/drivers \
		bhi260ap_codec_test.c $(ROOT)/src/drivers/bhi260ap_codec.c -lm -o $@

xl9555_test: xl9555_test.c $(ROOT)/src/drivers/xl9555.c \
		$(ROOT)/src/drivers/xl9555.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		xl9555_test.c $(ROOT)/src/drivers/xl9555.c -o $@

m5ioe1_test: m5ioe1_test.c $(ROOT)/src/drivers/m5ioe1.c \
		$(ROOT)/src/drivers/m5ioe1.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		m5ioe1_test.c $(ROOT)/src/drivers/m5ioe1.c -o $@

m5pm1_test: m5pm1_test.c $(ROOT)/src/drivers/m5pm1.c \
		$(ROOT)/src/drivers/m5pm1.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		m5pm1_test.c $(ROOT)/src/drivers/m5pm1.c -o $@

rtc_rx8130_test: rtc_rx8130_test.c $(ROOT)/src/drivers/rtc_rx8130.c \
		$(ROOT)/src/drivers/rtc_rx8130.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		rtc_rx8130_test.c $(ROOT)/src/drivers/rtc_rx8130.c -o $@

lr11xx_test: lr11xx_test.c $(ROOT)/src/drivers/lr11xx.c \
		$(ROOT)/src/drivers/lr11xx.h \
		lr11xx_stubs/solar_os_buses.h lr11xx_stubs/esp_rom_sys.h \
		lr11xx_stubs/driver/gpio.h esp_err.h esp_timer.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -Ilr11xx_stubs -I. -I$(ROOT)/include \
		-I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		lr11xx_test.c $(ROOT)/src/drivers/lr11xx.c -o $@

lr11xx_service_test: lr11xx_service_test.c $(ROOT)/src/services/solar_os_lr11xx.c \
		$(ROOT)/src/services/solar_os_lr11xx.h $(ROOT)/src/drivers/lr11xx.h \
		lr11xx_stubs/driver/gpio.h esp_err.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Ilr11xx_stubs -Iexpansion_stubs \
		-I. -I$(ROOT)/include -I$(ROOT)/src/services -I$(ROOT)/src/drivers \
		lr11xx_service_test.c -o $@

st25r3916_test: st25r3916_test.c $(ROOT)/src/drivers/st25r3916.c \
		$(ROOT)/src/drivers/st25r3916.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/drivers \
		st25r3916_test.c $(ROOT)/src/drivers/st25r3916.c -o $@

nfc_service_test: nfc_service_test.c $(ROOT)/src/services/solar_os_nfc.c $(ROOT)/src/services/solar_os_nfc.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		nfc_service_test.c $(ROOT)/src/services/solar_os_nfc.c -o $@

cl32_keyboard_test: cl32_keyboard_test.c $(ROOT)/src/services/solar_os_cl32_keyboard.c $(ROOT)/src/services/solar_os_cl32_keyboard.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		cl32_keyboard_test.c $(ROOT)/src/services/solar_os_cl32_keyboard.c -o $@

battery_service_test battery_service_default_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_BATTERY=1
battery_service_test battery_service_default_test: battery_service_test.c $(ROOT)/src/services/solar_os_battery.c $(ROOT)/src/services/solar_os_battery.h $(ROOT)/src/services/solar_os_battery_trend.c $(ROOT)/src/services/solar_os_battery_trend.h nvs.h freertos/FreeRTOS.h
battery_service_test battery_service_default_test: $(ROOT)/src/services/solar_os_native_device_providers.c $(ROOT)/src/services/solar_os_native_handles.c $(ROOT)/src/services/solar_os_charger.c $(ROOT)/src/services/solar_os_charger.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		battery_service_test.c $(filter-out battery_service_test.c,$(filter %.c,$^)) -o $@

batmon_job_test: batmon_job_test.c $(ROOT)/src/jobs/solar_os_batmon_job.c $(ROOT)/src/services/solar_os_shutdown.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src \
		-I$(ROOT)/src/services $< -o $@

battery_trend_test: battery_trend_test.c $(ROOT)/src/services/solar_os_battery_trend.c $(ROOT)/src/services/solar_os_battery_trend.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		battery_trend_test.c $(ROOT)/src/services/solar_os_battery_trend.c -o $@

sensors_service_test: sensors_service_test.c $(ROOT)/src/services/solar_os_sensors.c $(ROOT)/src/services/solar_os_sensors.h $(ROOT)/src/services/solar_os_stream.c motion_endpoint_clock.c
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@

midi_codec_test: midi_codec_test.c $(ROOT)/src/services/solar_os_midi_codec.c $(ROOT)/src/services/solar_os_midi_codec.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services \
		midi_codec_test.c $(ROOT)/src/services/solar_os_midi_codec.c -o $@

midi_service_test: midi_service_test.c $(ROOT)/src/services/solar_os_midi.c $(ROOT)/src/services/solar_os_midi.h $(ROOT)/src/services/solar_os_midi_codec.c $(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_stream.h $(ROOT)/src/services/solar_os_native_midi.c $(ROOT)/src/services/solar_os_native_handles.c $(ROOT)/include/solar_os_native_midi_abi.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h freertos/portmacro.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_MIDI=1 -include compat.h -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services \
		midi_service_test.c $(ROOT)/src/services/solar_os_midi.c \
		$(ROOT)/src/services/solar_os_midi_codec.c $(ROOT)/src/services/solar_os_stream.c \
		$(ROOT)/src/services/solar_os_native_midi.c $(ROOT)/src/services/solar_os_native_handles.c -o $@

parameters_test: parameters_test.c $(ROOT)/src/services/solar_os_parameters.c $(ROOT)/src/services/solar_os_parameters.h esp_attr.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		parameters_test.c $(ROOT)/src/services/solar_os_parameters.c -lm -o $@

controls_test: controls_test.c $(ROOT)/src/services/solar_os_controls.c $(ROOT)/src/services/solar_os_controls.h esp_attr.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		controls_test.c $(ROOT)/src/services/solar_os_controls.c -lm -o $@

osc_test: osc_test.c $(ROOT)/src/services/solar_os_osc.c $(ROOT)/src/services/solar_os_osc.h $(ROOT)/src/services/solar_os_parameters.c $(ROOT)/src/services/solar_os_parameters.h esp_attr.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h
osc_test: $(ROOT)/src/services/solar_os_native_network.c $(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_stream.h $(ROOT)/src/services/solar_os_osc_receive.inc osc_receive_test.inc
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_OSC=1 -include compat.h \
		-I. -I$(ROOT)/src -I$(ROOT)/src/services $(filter %.c,$^) -lm -o $@

dsp_test: dsp_test.c $(ROOT)/src/services/solar_os_dsp.c $(ROOT)/src/services/solar_os_dsp.h esp_err.h
	$(CC) $(CFLAGS) -DSOLAR_OS_DSP_HOST_TEST -I. -I$(ROOT)/src/services \
		dsp_test.c $(ROOT)/src/services/solar_os_dsp.c -lm -o $@

stream_test: stream_test.c $(ROOT)/src/services/solar_os_stream.c $(ROOT)/src/services/solar_os_stream.h $(ROOT)/src/services/solar_os_audio_output.h $(ROOT)/src/services/solar_os_audio_pcm.c $(ROOT)/src/services/solar_os_audio_pcm.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h freertos/portmacro.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		$(filter %.c,$^) -o $@

resources_test: resources_test.c $(ROOT)/src/services/solar_os_resources.c $(ROOT)/src/services/solar_os_resources.h esp_attr.h esp_err.h freertos/FreeRTOS.h freertos/semphr.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		resources_test.c $(ROOT)/src/services/solar_os_resources.c -o $@

gpio_controller_test: gpio_controller_test.c \
		$(ROOT)/src/drivers/gpio_port.c $(ROOT)/src/drivers/gpio_port.h \
		$(ROOT)/src/services/solar_os_gpio_controller.c \
		$(ROOT)/src/services/solar_os_gpio_controller.h \
		$(ROOT)/src/services/solar_os_resources.c $(ROOT)/src/services/solar_os_resources.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -Igpio_controller_stubs \
		-I. -I$(ROOT)/src/drivers -I$(ROOT)/src/services \
		gpio_controller_test.c $(ROOT)/src/services/solar_os_gpio_controller.c \
		$(ROOT)/src/drivers/gpio_port.c \
		$(ROOT)/src/services/solar_os_resources.c -o $@

expansion_registry_test: expansion_registry_test.c bound_driver_test.inc \
        $(ROOT)/modules/examples/sht40-driver/main/sht40_driver.c \
        $(ROOT)/modules/examples/sht40-driver/main/sht40_protocol.h \
        $(ROOT)/src/services/solar_os_native_runtime.c \
        $(ROOT)/src/services/solar_os_native_device_providers.c \
        $(ROOT)/src/services/solar_os_native_handles.c \
        $(ROOT)/src/services/solar_os_components.c \
        $(ROOT)/src/services/solar_os_sensors.c \
		$(ROOT)/src/services/solar_os_ssd1677_driver.c \
		$(ROOT)/src/services/solar_os_expansion.c \
		$(ROOT)/src/services/solar_os_native_expansion.c \
		$(ROOT)/src/services/solar_os_expansion.h \
		$(ROOT)/include/solar_os_native_expansion_abi.h \
		$(ROOT)/include/solar_os_expansion_types_v1.h \
		$(ROOT)/src/services/solar_os_memory.h \
		expansion_stubs/solar_os_board.h expansion_stubs/solar_os_config.h expansion_stubs/solar_os_task.h \
		expansion_stubs/driver/i2c_master.h \
		expansion_stubs/driver/spi_master.h expansion_stubs/soc/soc_caps.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_EXPANSION=1 -DSOLAR_OS_PACKAGE_SERVICE_SENSORS=1 \
		-DSOLAR_OS_PACKAGE_SERVICE_NATIVE_MODULES=1 -DSOLAR_OS_TEST_BOUND_DRIVER -ffunction-sections -fdata-sections \
		-include compat.h -Iexpansion_stubs -I. -I$(ROOT)/include \
		-I$(ROOT)/src -I$(ROOT)/src/services \
		$(filter-out %/sht40_driver.c,$(filter %.c,$^)) -Wl,--gc-sections -o $@

expansion_command_test: expansion_command_test.c \
		$(ROOT)/src/services/solar_os_gpio_matrix_driver.c \
		$(ROOT)/src/shell/solar_os_shell_parse.c \
		$(ROOT)/src/shell/solar_os_shell_expansion_command.c \
		$(ROOT)/src/shell/solar_os_shell_expansion_internal.h \
		$(ROOT)/src/services/solar_os_expansion.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_EXPANSION=1 -include compat.h -I. \
		-I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/shell expansion_command_test.c \
		$(ROOT)/src/shell/solar_os_shell_expansion_command.c $(ROOT)/src/shell/solar_os_shell_parse.c -o $@

audio_codec_test: audio_codec_test.c $(ROOT)/src/services/solar_os_audio_codec.c $(ROOT)/src/services/solar_os_audio_codec.h $(ROOT)/src/services/solar_os_audio_pcm.c $(ROOT)/src/services/solar_os_audio_pcm.h esp_err.h
	$(CC) $(CFLAGS) -DSOLAR_OS_AUDIO_CODEC_HOST_TEST -I. -I$(ROOT)/src/services -I$(ROOT)/components/minimp3/include \
		audio_codec_test.c $(ROOT)/src/services/solar_os_audio_codec.c \
		$(ROOT)/src/services/solar_os_audio_pcm.c \
		$(ROOT)/components/minimp3/minimp3_impl.c -o $@

webradio_catalog_test: webradio_catalog_test.c $(ROOT)/src/apps/solar_os_webradio_catalog.c $(ROOT)/src/apps/solar_os_webradio_catalog.h $(ROOT)/src/services/solar_os_m3u.c $(ROOT)/src/services/solar_os_m3u.h esp_attr.h esp_check.h esp_err.h nvs.h freertos/FreeRTOS.h freertos/portmacro.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/apps \
		webradio_catalog_test.c $(ROOT)/src/apps/solar_os_webradio_catalog.c $(ROOT)/src/services/solar_os_m3u.c -o $@

gif_decode_stack_test: gif_decode_stack_test.c deep_animation.gif.b64 esp_heap_caps.h esp_err.h $(ROOT)/components/stb_image/stb_image_port.c $(ROOT)/components/stb_image/jpeg_fast.c $(ROOT)/components/stb_image/jpeg_simd.c $(ROOT)/components/stb_image/include/solar_os_stb_image.h $(ROOT)/components/stb_image/include/stb_image.h
	$(CC) $(CFLAGS) -pthread -I. -I$(ROOT)/components/stb_image/include \
		gif_decode_stack_test.c $(ROOT)/components/stb_image/stb_image_port.c $(ROOT)/components/stb_image/jpeg_fast.c $(ROOT)/components/stb_image/jpeg_simd.c -o $@

nvs_backup_test: nvs_backup_test.c $(ROOT)/src/services/solar_os_nvs_backup.c $(ROOT)/src/services/solar_os_nvs_backup.h esp_partition.h nvs_flash.h esp_err.h freertos/FreeRTOS.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -I. -I$(ROOT)/src/services \
		nvs_backup_test.c $(ROOT)/src/services/solar_os_nvs_backup.c -o $@

$(MANUAL_GENERATED_HEADER): $(ROOT)/scripts/generate_manual.py $(ROOT)/packages/solar_os_packages.toml $(wildcard $(ROOT)/doc/manual/*.md)
	mkdir -p $(MANUAL_GENERATED_DIR)
	python3 $(ROOT)/scripts/generate_manual.py --input $(ROOT)/doc/manual \
		--packages $(ROOT)/packages/solar_os_packages.toml --output $@

agent_reference_test: agent_reference_test.c $(MANUAL_GENERATED_HEADER) $(ROOT)/src/services/solar_os_agent_reference.c $(ROOT)/src/services/solar_os_agent_reference.h $(ROOT)/src/services/solar_os_manual.c $(ROOT)/src/services/solar_os_manual.h
	$(CC) $(CFLAGS) -Wno-comment -D_GNU_SOURCE -ffunction-sections -fdata-sections \
		-I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/services \
		agent_reference_test.c $(ROOT)/src/services/solar_os_agent_reference.c \
		$(ROOT)/src/services/solar_os_manual.c -Wl,--gc-sections -o $@

manual_external_metadata_test: manual_external_metadata_test.c $(MANUAL_GENERATED_HEADER) $(ROOT)/src/services/solar_os_manual.c $(ROOT)/src/services/solar_os_manual.h $(ROOT)/src/services/solar_os_docs.h $(ROOT)/src/services/solar_os_native_manual.c $(ROOT)/include/solar_os_native_manual_abi.h $(ROOT)/include/solar_os_native_docs_abi.h
	$(CC) $(CFLAGS) -Wno-comment -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_DOCS=1 -DSOLAR_OS_PACKAGE_CORE_RUNTIME=1 \
		-ffunction-sections -fdata-sections -I. -I$(MANUAL_GENERATED_DIR) \
		-I$(ROOT)/src -I$(ROOT)/src/services manual_external_metadata_test.c \
		$(ROOT)/src/services/solar_os_manual.c $(ROOT)/src/services/solar_os_native_manual.c -Wl,--gc-sections -o $@

terminal_geometry_test: terminal_geometry_test.c $(ROOT)/src/services/solar_os_terminal_geometry.c $(ROOT)/src/services/solar_os_terminal_geometry.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src -I$(ROOT)/src/services terminal_geometry_test.c \
		$(ROOT)/src/services/solar_os_terminal_geometry.c -o $@

app_exit_result_test: app_exit_result_test.c $(ROOT)/src/solar_os.c $(ROOT)/src/solar_os.h $(ROOT)/src/shell/solar_os_shell_io.c $(ROOT)/src/shell/solar_os_shell_io.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -ffunction-sections -fdata-sections \
		-include compat.h -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/src/shell \
		-I$(ROOT)/components/u8g2/src/clib app_exit_result_test.c \
		$(ROOT)/src/solar_os.c $(ROOT)/src/shell/solar_os_shell_io.c \
		-Wl,--gc-sections -o $@

terminal_preferences_sticky_test: override CFLAGS += -DSOLAR_OS_BOARD_DISPLAY_DEFAULT_SCALE=2
terminal_preferences_test terminal_preferences_sticky_test: terminal_preferences_test.c $(ROOT)/src/services/solar_os_terminal_preferences.c $(ROOT)/src/services/solar_os_terminal_preferences.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src -I$(ROOT)/src/services \
		-I$(ROOT)/components/u8g2/src/clib \
		terminal_preferences_test.c $(ROOT)/src/services/solar_os_terminal_preferences.c -o $@

EXPANSION_PROFILES_HEADER := $(MANUAL_GENERATED_DIR)/solar_os_expansion_profiles_generated.h
$(EXPANSION_PROFILES_HEADER): $(ROOT)/boards/expansion_drivers.toml $(ROOT)/scripts/generate_expansion_profiles.py $(ROOT)/scripts/solaros_board_manifest.py
	python3 $(ROOT)/scripts/generate_expansion_profiles.py --catalog $(ROOT)/boards/expansion_drivers.toml \
		--packages "expansion_ssd1306 expansion_ssd1683 driver_display_st7305 expansion_ssd1685 expansion_uc8179 expansion_uc8279" --output $@

expansion_tui_test: override CFLAGS += -DSOLAR_OS_PACKAGE_SERVICE_EXPANSION=1
expansion_tui_test: expansion_tui_test.c $(ROOT)/src/shell/solar_os_shell_expansion_tui.c $(ROOT)/src/services/solar_os_tui_widgets.c $(EXPANSION_PROFILES_HEADER)
	$(CC) $(CFLAGS) -D_GNU_SOURCE -include compat.h -ffunction-sections -fdata-sections \
		-Iexpansion_stubs -I. -I$(MANUAL_GENERATED_DIR) -I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/shell -I$(ROOT)/src/apps \
		-I$(ROOT)/components/u8g2/src/clib \
		expansion_tui_test.c $(ROOT)/src/services/solar_os_tui_widgets.c -Wl,--gc-sections -o $@

tui_widgets_test: tui_widgets_test.c $(ROOT)/src/services/solar_os_tui_widgets.c $(ROOT)/src/services/solar_os_tui_widgets.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -ffunction-sections -fdata-sections -I. \
		-I$(ROOT)/src -I$(ROOT)/src/services -I$(ROOT)/src/shell \
		tui_widgets_test.c $(ROOT)/src/services/solar_os_tui_widgets.c \
		-Wl,--gc-sections -o $@

wireguard_crypto_test: wireguard_crypto_test.c $(ROOT)/components/wireguard_lwip/src/crypto.c $(ROOT)/components/wireguard_lwip/src/crypto/refc/x25519.c
	$(CC) $(CFLAGS) -I$(ROOT)/components/wireguard_lwip/src \
		wireguard_crypto_test.c $(ROOT)/components/wireguard_lwip/src/crypto.c \
		$(ROOT)/components/wireguard_lwip/src/crypto/refc/x25519.c -o $@

meshcore_channel_key_test: meshcore_channel_key_test.cpp \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_channel_key.cpp \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_channel_key.h \
		$(ROOT)/src/vendor/meshcore/crypto/SHA256.cpp \
		$(ROOT)/src/vendor/meshcore/crypto/SHA256.h \
		$(ROOT)/src/vendor/meshcore/crypto/Hash.cpp \
		$(ROOT)/src/vendor/meshcore/crypto/Hash.h \
		$(ROOT)/src/vendor/meshcore/crypto/Crypto.cpp
	$(CXX) $(CXXFLAGS) -std=c++17 -Wall -Wextra -Werror \
		-I$(ROOT)/modules/meshcore/engine -I$(ROOT)/src/services -I$(ROOT)/src/vendor/meshcore/crypto \
		meshcore_channel_key_test.cpp \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_channel_key.cpp \
		$(ROOT)/src/vendor/meshcore/crypto/SHA256.cpp \
		$(ROOT)/src/vendor/meshcore/crypto/Hash.cpp \
		$(ROOT)/src/vendor/meshcore/crypto/Crypto.cpp -o $@

meshcore_stream_codec_test: meshcore_stream_codec_test.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_stream_codec.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_stream_codec.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/modules/meshcore/engine -I$(ROOT)/src/services \
		meshcore_stream_codec_test.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_stream_codec.c -o $@

meshcore_ble_protocol_test: meshcore_ble_protocol_test.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_ble_protocol.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_ble_protocol.h
	$(CC) $(CFLAGS) -I$(ROOT)/modules/meshcore/engine -I$(ROOT)/src/services \
		meshcore_ble_protocol_test.c \
		$(ROOT)/modules/meshcore/engine/solar_os_meshcore_ble_protocol.c -o $@

lxmf_format_test: lxmf_format_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_lxmf_format.c \
		$(ROOT)/src/services/solar_os_lxmf_format.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		lxmf_format_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_lxmf_format.c -o $@

lxmf_stamp_test: lxmf_stamp_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_lxmf_stamp.c \
		$(ROOT)/modules/reticulum/engine/solar_os_lxmf_stamp.h
	$(CC) $(CFLAGS) -Imodel_bundle_stubs -I. -I$(ROOT)/src/services \
		-I$(ROOT)/modules/reticulum/engine lxmf_stamp_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_lxmf_stamp.c -lcrypto -o $@

reticulum_hdlc_test: reticulum_hdlc_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_hdlc.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_hdlc.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		-I$(ROOT)/modules/reticulum/engine reticulum_hdlc_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_hdlc.c -o $@

reticulum_lora_frame_test: reticulum_lora_frame_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_lora_frame.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_lora_frame.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		-I$(ROOT)/modules/reticulum/engine reticulum_lora_frame_test.c \
		$(ROOT)/modules/reticulum/engine/solar_os_reticulum_lora_frame.c -o $@

link_repeater_test: link_repeater_test.c \
		$(ROOT)/src/services/solar_os_link_repeater.c \
		$(ROOT)/src/services/solar_os_link_repeater.h \
		$(ROOT)/src/services/solar_os_link.h esp_err.h
	$(CC) $(CFLAGS) -I. -I$(ROOT)/src/services \
		link_repeater_test.c \
		$(ROOT)/src/services/solar_os_link_repeater.c -o $@

time_timezone_test: time_timezone_test.c \
		$(ROOT)/src/services/solar_os_timezone.c \
		$(ROOT)/src/services/solar_os_timezone.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I$(ROOT)/src/services \
		time_timezone_test.c $(ROOT)/src/services/solar_os_timezone.c -o $@

rtc_service_test: rtc_service_test.c \
		$(ROOT)/src/services/solar_os_rtc.c \
		$(ROOT)/src/services/solar_os_rtc.h \
		$(ROOT)/include/solar_os_rtc_types_v1.h \
		$(ROOT)/src/services/solar_os_time.h esp_err.h freertos/FreeRTOS.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -I. -I$(ROOT)/src/services \
		rtc_service_test.c $(ROOT)/src/services/solar_os_rtc.c -o $@

schedule_test: schedule_test.c \
		$(ROOT)/src/services/solar_os_schedule.c \
		$(ROOT)/src/services/solar_os_schedule.h \
		$(ROOT)/src/services/solar_os_native_schedule.c \
		$(ROOT)/src/services/generated/native_schedule_dispatch.inc \
		$(ROOT)/include/solar_os_native_schedule_abi.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_SCHEDULE=1 -include compat.h \
		-Ischedule_stubs -I. -I$(ROOT)/include -I$(ROOT)/src -I$(ROOT)/src/services \
		schedule_test.c $(ROOT)/src/services/solar_os_schedule.c \
		$(ROOT)/src/services/solar_os_native_schedule.c -o $@

rtc_pcf85063_test: rtc_pcf85063_test.c \
		$(ROOT)/src/drivers/rtc_pcf85063.c \
		$(ROOT)/src/drivers/rtc_pcf85063.h \
		rtc_stubs/solar_os_buses.h esp_err.h
	$(CC) $(CFLAGS) -D_GNU_SOURCE -Irtc_stubs -I. -I$(ROOT)/src/drivers \
		rtc_pcf85063_test.c $(ROOT)/src/drivers/rtc_pcf85063.c -o $@

test: $(TARGETS)
	./input_route_test
	./screen_keyboard_layout_test
	./screen_keyboard_job_test
	./display_layer_test
	./can_twai_test
	./i2c_buses_test
	./inmp441_test
	./epd_pixel_budget_test
	./epd_service_test
	./epd_scan_worker_test
	./epd_ssd1683_test
	./epd_ssd1683_waveform_test
	./lc709203f_test
	./battery_service_default_test
	./apple2_app_test
	./apple2_app_entry_test
	./cw2017_test
	./rtc_pcf8563_test
	./rtc_ds3231_test
	./axp2101_service_test
	./messaging_service_test
	./inbox_saved_history_test
	./gateway_config_test
	./link_messaging_test
	./chat_settings_test
	./meshcore_instances_test
	./irc_protocol_test
	./ble_service_test
	./ble_multi_peer_test
	./ble_nimble_test
	./ble_coc_test
	./ble_hid_test
	./ble_lua_bindings_test
	./writer_buffer_test
	./writer_files_test
	./file_shortcuts_test
	./file_search_test
	./sketch_canvas_test
	./launcher_layout_test
	./display_layout_test
	./gfx_icons_test
	./text_search_test
	./syntax_test
	./doc_layout_test
	./doc_memory_test
	./doc_list_test
	./gesture_command_test
	./shell_parse_test
	./shell_launch_test
	./shell_line_test
	./shell_completion_test
	./shell_diag_test
	./scheduler_test
	./schedule_test
	./script_lifecycle_test
	./native_logic_test
	./app_file_types_test
	./gameboy_support_test
	./storage_mounts_test
	./storage_usb_mounts_test
	./json_scan_test
	./keys_test
	./input_test
	./usb_hid_input_test
	./usb_hid_keyboard_report_test
	./usb_service_test
	./usb_service_boot_off_test
	./usb_service_no_cdc_test
	./usb_service_storage_test
	./usb_service_vbus_test
	./cdc_lifecycle_test
	./touch_gesture_test
	./keyboard_layout_test
	./unistroke_test
	./graffiti_test
	./board_caps_test
	./hid_keyboard_report_test
	./ble_keyboard_scan_policy_test
	./ps2_bus_test
	./ps2_keyboard_test
	./ps2_keyboard_job_test
	./ps2_mouse_test
	./cardkb_codec_test
	./inputronic_keyboard_test
	./tab5_keyboard_test
	./matrix_keyboard_test
	./input_keymap_service_test
	./input_keymap_layout_test
	./qemu_input_test
	./cl32_keyboard_test
	./battery_service_test
	./batmon_job_test
	./camera_service_test
	./script_media_test
	./script_media_rtsp_test
	./raster_image_test
	./vision_test
	./imlib_test
	./imlib_lua_test
	./inference_test
	./espdl_workers_test
	./espdl_workers_single_test
	./tensor_image_test
	./tensor_image_lua_test
	./inference_lua_bindings_test
	./inference_schema_test
	./vision_lua_bindings_test
	./media_lua_bindings_test
	./camera_expansion_test
	./camera_expansion_default_drive_test
	./camera_expansion_non_s3_test
	./media_test
	./rtspd_job_test
	./rtspd_audio_only_test
	./rtsp_receiver_test
	./rtsp_auth_test
	./rtsp_auth_store_test
	./rtsp_client_test
	./gfx_mono_raster_test
	./rgb565_raster_test
	./indexed_raster_test
	./rtspd_completion_test
	./mjpeg_test
	./http_server_test
	./sensors_service_test
	./midi_codec_test
	./midi_service_test
	./parameters_test
	./parameters_concurrency_test
	./controls_test
	./controller_math_test
	./controller_tuning_test
	./controllers_test
	./robot_joint_test
	./robot_integration_test
	./robot_model_test
	./osc_test
	./dsp_test
	./stream_test
	./resources_test
	./expansion_registry_test
	./audio_codec_test
	./webradio_catalog_test
	./gif_decode_stack_test
	./nvs_backup_test
	./agent_reference_test
	./manual_external_metadata_test
	./terminal_geometry_test
	./app_exit_result_test
	./shell_table_test
	./font_packs_test
	./keyboard_layout_switch_test
	./io_layout_test
	./io_layout_can_test
	./power_key_test
	./power_key_wired_test
	./power_key_input_test
	./power_key_custom_test
	./terminal_preferences_test
	./tui_widgets_test
	./wireguard_crypto_test
	./meshcore_channel_key_test
	./meshcore_stream_codec_test
	./meshcore_ble_protocol_test
	./lxmf_format_test
	./lxmf_stamp_test
	./reticulum_hdlc_test
	./reticulum_lora_frame_test
	./link_repeater_test
	./time_timezone_test
	./rtc_service_test
	./rtc_pcf85063_test
	./ubx_test
	./nmea_test
	./gnss_output_test
	./nmea_gnss_test
	./sx1262_test
	./gnss_service_test
	./modem_service_test
	./haptic_service_test
	./charger_service_test
	./bq27220_test
	./bq25616_service_test
	./sticky_power_wiring_test
	./qmi8658_test
	./drv2605_test
	./bq25896_test
	./axp2101_test
	./epd_ssd1677_test
	./epd_ssd2677_test
	./terminal_preferences_sticky_test
	./ssd2677_expansion_test
	./epd_sticky_identify_test
	./sticky_display_test
	./cl32_display_identify_test
	./cl32_display_test
	./frontlight_pwm_test
	./pwm_servo_test
	./pwm_provider_test
	./pca9685_test
	./pca9685_expansion_test
	./drv8830_test
	./motor_service_test
	./encoder_service_test
	./pcnt_encoder_test
	./ssd1306_named_bus_test
	./expansion_tui_test
	./epd_xteink_identify_test
	./x4pro_expansion_test
	./gt911_test
	./sdmmc_expansion_test
	./sdspi_expansion_test
	./epd_ssd1685_test
	./ssd1685_expansion_test
	./epd_ssd1680_test
	./ssd1680_expansion_test
	./epd_uc8179_test
	./uc8179_expansion_test
	./epd_uc8279_test
	./uc8279_expansion_test
	./max17048_test
	./mgc3130_test
	./sim7670_test
	./m5ioe1_test
	./m5pm1_test
	./rtc_rx8130_test
	./st25r3916_test
	./nfc_service_test
	./lr11xx_test
	./lr11xx_service_test

clean:
	$(RM) $(TARGETS) model_bundle_test inference_lua_json_test zoo_test himax_model_test playground_install_test
	$(RM) -r reticulum_obj reticulum_service_test lxmf_sync_test
	$(RM) -r generated

# ---------------------------------------------------------------------------
# SC2 portable crypto/session core (protocol/sc2), see protocol/sc2/README.md.
# Appended block. Vendor crypto (orlp Ed25519, WireGuard refc) is compiled as
# separate objects without -Werror; the SC2 sources and tests use $(CFLAGS).
SC2_DIR := $(ROOT)/protocol/sc2
SC2_ED_DIR := $(ROOT)/src/vendor/meshcore/ed25519
SC2_WG_DIR := $(ROOT)/components/wireguard_lwip/src
SC2_INC := -I$(SC2_DIR)/include -I$(SC2_DIR)/vectors -I$(SC2_ED_DIR) -I$(SC2_WG_DIR)/crypto/refc -I$(SC2_WG_DIR)
SC2_SRCS := $(sort $(wildcard $(SC2_DIR)/src/*.c))
SC2_HDRS := $(wildcard $(SC2_DIR)/include/*.h) $(SC2_DIR)/vectors/sc2_vectors.inc sc2_test_util.h
SC2_VENDOR_SRCS := $(addprefix $(SC2_ED_DIR)/,fe.c ge.c sc.c sha512.c) \
	$(addprefix $(SC2_WG_DIR)/crypto/refc/,x25519.c chacha20.c chacha20poly1305.c poly1305-donna.c) \
	$(SC2_WG_DIR)/crypto.c
SC2_VENDOR_OBJS := $(addprefix sc2_vendor_,$(notdir $(SC2_VENDOR_SRCS:.c=.o)))
SC2_TARGETS := sc2_crypto_test sc2_session_test sc2_frame_test sc2_relaykey_test sc2_minirelay_test
# Optional: the same crypto/session tests on the mbedTLS hash backend
# (SC2_USE_MBEDTLS=1), built against an mbedTLS 3.x source tree. Defaults to
# the ESP-IDF copy that PlatformIO installs; set SC2_MBEDTLS_DIR= to skip.
SC2_MBEDTLS_DIR ?= $(firstword $(wildcard $(HOME)/.platformio/packages/framework-espidf/components/mbedtls/mbedtls))
SC2_MBEDTLS_SRCS = $(addprefix $(SC2_MBEDTLS_DIR)/library/,md.c sha256.c platform_util.c)
SC2_MBEDTLS_TARGETS := sc2_crypto_mbedtls_test sc2_session_mbedtls_test

define SC2_VENDOR_RULE
sc2_vendor_$(notdir $(1:.c=.o)): $(1)
	$$(CC) $$(filter-out -Werror,$$(CFLAGS)) -Wno-sign-compare $$(SC2_INC) -c $(1) -o $$@
endef
$(foreach s,$(SC2_VENDOR_SRCS),$(eval $(call SC2_VENDOR_RULE,$(s))))

$(SC2_TARGETS): %: %.c $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) $(SC2_INC) $< $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

$(SC2_MBEDTLS_TARGETS): sc2_%_mbedtls_test: sc2_%_test.c sc2_mbedtls_config.h $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	@test -n "$(SC2_MBEDTLS_DIR)" || { echo "set SC2_MBEDTLS_DIR to an mbedTLS 3.x source tree"; exit 1; }
	$(CC) $(CFLAGS) -DSC2_USE_MBEDTLS=1 '-DMBEDTLS_CONFIG_FILE="sc2_mbedtls_config.h"' -I. \
		-I$(SC2_MBEDTLS_DIR)/include $(SC2_INC) $< $(SC2_SRCS) $(SC2_VENDOR_OBJS) $(SC2_MBEDTLS_SRCS) -o $@

.PHONY: sc2-test sc2-mbedtls-test
sc2-test: $(SC2_TARGETS)
	./sc2_crypto_test
	./sc2_session_test
	./sc2_frame_test
	./sc2_relaykey_test
	./sc2_minirelay_test

sc2-mbedtls-test: $(SC2_MBEDTLS_TARGETS)
	./sc2_crypto_mbedtls_test
	./sc2_session_mbedtls_test

all: $(SC2_TARGETS)
test: sc2-test
ifneq ($(SC2_MBEDTLS_DIR),)
test: sc2-mbedtls-test
endif
TARGETS += $(SC2_TARGETS) $(SC2_MBEDTLS_TARGETS) $(SC2_VENDOR_OBJS)

# SC2 portable device engine (src/services/solar_os_sc2_engine.c) and the
# selftest/bench shared with the firmware `sc2 selftest` command.
SC2E_DIR := $(ROOT)/src/services
SC2E_SRCS := $(SC2E_DIR)/solar_os_sc2_engine.c $(SC2E_DIR)/solar_os_sc2_selftest.c
SC2E_HDRS := $(SC2E_DIR)/solar_os_sc2_engine.h $(SC2E_DIR)/solar_os_sc2_selftest.h

sc2_engine_test: sc2_engine_test.c $(SC2E_SRCS) $(SC2E_HDRS) $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) $(SC2_INC) -I$(SC2E_DIR) $< $(SC2E_SRCS) $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

sc2_engine_mbedtls_test: sc2_engine_test.c sc2_mbedtls_config.h $(SC2E_SRCS) $(SC2E_HDRS) $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	@test -n "$(SC2_MBEDTLS_DIR)" || { echo "set SC2_MBEDTLS_DIR to an mbedTLS 3.x source tree"; exit 1; }
	$(CC) $(CFLAGS) -DSC2_USE_MBEDTLS=1 '-DMBEDTLS_CONFIG_FILE="sc2_mbedtls_config.h"' -I. \
		-I$(SC2_MBEDTLS_DIR)/include $(SC2_INC) -I$(SC2E_DIR) $< $(SC2E_SRCS) $(SC2_SRCS) \
		$(SC2_VENDOR_OBJS) $(SC2_MBEDTLS_SRCS) -o $@

.PHONY: sc2-engine-test sc2-engine-mbedtls-test
sc2-engine-test: sc2_engine_test
	./sc2_engine_test

sc2-engine-mbedtls-test: sc2_engine_mbedtls_test
	./sc2_engine_mbedtls_test

all: sc2_engine_test
sc2-test: sc2-engine-test
test: sc2-engine-test
ifneq ($(SC2_MBEDTLS_DIR),)
sc2-mbedtls-test: sc2-engine-mbedtls-test
endif
TARGETS += sc2_engine_test sc2_engine_mbedtls_test

# SC2 relay client (sc2-sync state machine) against the mini-relay, in process.
sc2_client_test: sc2_client_test.c $(SC2E_DIR)/solar_os_sc2_client.c $(SC2E_DIR)/solar_os_sc2_client.h \
        $(SC2E_SRCS) $(SC2E_HDRS) $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) $(SC2_INC) -I$(SC2E_DIR) $< $(SC2E_DIR)/solar_os_sc2_client.c $(SC2E_SRCS) $(SC2_SRCS) \
		$(SC2_VENDOR_OBJS) -o $@

.PHONY: sc2-client-test
sc2-client-test: sc2_client_test
	./sc2_client_test

all: sc2_client_test
sc2-test: sc2-client-test
test: sc2-client-test
TARGETS += sc2_client_test

sc2_client_lowram_test: sc2_client_test.c $(SC2E_DIR)/solar_os_sc2_client.c $(SC2E_DIR)/solar_os_sc2_client.h \
        $(SC2E_SRCS) $(SC2E_HDRS) $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) -DSC2_LOW_RAM=1 $(SC2_INC) -I$(SC2E_DIR) $< $(SC2E_DIR)/solar_os_sc2_client.c \
		$(SC2E_SRCS) $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

.PHONY: sc2-client-lowram-test
sc2-client-lowram-test: sc2_client_lowram_test
	./sc2_client_lowram_test

all: sc2_client_lowram_test
sc2-test: sc2-client-lowram-test
test: sc2-client-lowram-test
TARGETS += sc2_client_lowram_test

# SC2 Messaging provider class on the real Messaging registry (SC2 key store stubbed).
sc2_provider_test: sc2_provider_test.c messaging_service_test.c $(SC2E_DIR)/solar_os_sc2_provider.c \
        $(ROOT)/src/services/solar_os_messaging_rooms.inc \
        $(SC2E_DIR)/solar_os_sc2_provider.h $(ROOT)/src/services/solar_os_contacts.c \
        $(ROOT)/src/services/solar_os_native_sc2_profile.c $(ROOT)/src/services/generated/native_sc2_profile_dispatch.inc \
        $(ROOT)/src/services/solar_os_messaging.c $(ROOT)/src/services/solar_os_messaging_registry.inc \
        $(ROOT)/src/services/solar_os_messaging_types.c $(ROOT)/src/services/solar_os_messaging.h \
        $(ROOT)/src/services/solar_os_messaging_types.h messaging_stubs/freertos/semphr.h \
        $(ROOT)/src/services/solar_os_storage.c $(ROOT)/src/services/solar_os_storage.h
	$(CC) $(CFLAGS) -pthread -D_GNU_SOURCE -DSOLAR_OS_PACKAGE_SERVICE_SC2_PROVIDER=1 -DpdTICKS_TO_MS\(ticks\)=\(ticks\) -include compat.h \
		-ffunction-sections -fdata-sections \
		-Imessaging_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services -I$(SC2_DIR)/include \
		-I$(ROOT)/src/board -I$(ROOT)/src/drivers \
		$< $(ROOT)/src/services/solar_os_messaging_types.c $(SC2_DIR)/src/sc2_codec.c \
        $(ROOT)/src/services/solar_os_native_sc2_profile.c \
		$(ROOT)/src/services/solar_os_storage.c -Wl,--gc-sections \
		-Wl,--wrap=solar_os_storage_is_mounted,--wrap=solar_os_storage_sd_is_mounted \
		-Wl,--wrap=solar_os_storage_flash_is_mounted,--wrap=solar_os_storage_flash_mount_point \
		-Wl,--wrap=solar_os_storage_sd_mount_point \
		-Wl,--wrap=solar_os_storage_default_path,--wrap=solar_os_storage_mkdir \
		-Wl,--wrap=solar_os_storage_remove,--wrap=solar_os_storage_get_usage,--wrap=rename -o $@

.PHONY: sc2-provider-test
sc2-provider-test: sc2_provider_test
	./sc2_provider_test

all: sc2_provider_test
sc2-test: sc2-provider-test
test: sc2-provider-test
TARGETS += sc2_provider_test

# SC2 membership commits, relay-signed room.mod events and invites.
SC2A_TARGETS := sc2_admin_test
SC2A_MBEDTLS_TARGETS := sc2_admin_mbedtls_test

$(SC2A_TARGETS): %: %.c $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) $(SC2_INC) $< $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

$(SC2A_MBEDTLS_TARGETS): sc2_%_mbedtls_test: sc2_%_test.c sc2_mbedtls_config.h $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	@test -n "$(SC2_MBEDTLS_DIR)" || { echo "set SC2_MBEDTLS_DIR to an mbedTLS 3.x source tree"; exit 1; }
	$(CC) $(CFLAGS) -DSC2_USE_MBEDTLS=1 '-DMBEDTLS_CONFIG_FILE="sc2_mbedtls_config.h"' -I. \
		-I$(SC2_MBEDTLS_DIR)/include $(SC2_INC) $< $(SC2_SRCS) $(SC2_VENDOR_OBJS) $(SC2_MBEDTLS_SRCS) -o $@

.PHONY: sc2-admin-test sc2-admin-mbedtls-test
sc2-admin-test: $(SC2A_TARGETS)
	./sc2_admin_test

sc2-admin-mbedtls-test: $(SC2A_MBEDTLS_TARGETS)
	./sc2_admin_mbedtls_test

all: $(SC2A_TARGETS)
sc2-test: sc2-admin-test
test: sc2-admin-test
ifneq ($(SC2_MBEDTLS_DIR),)
sc2-mbedtls-test: sc2-admin-mbedtls-test
endif
TARGETS += $(SC2A_TARGETS) $(SC2A_MBEDTLS_TARGETS)

# The device engine again in the SC2_LOW_RAM profile (builds without PSRAM):
# same flows, smaller local limits, peak work memory checked against
# SC2E_WORK_BUDGET.
sc2_engine_lowram_test: sc2_engine_test.c $(SC2E_SRCS) $(SC2E_HDRS) $(SC2_SRCS) $(SC2_HDRS) $(SC2_VENDOR_OBJS)
	$(CC) $(CFLAGS) -DSC2_LOW_RAM=1 $(SC2_INC) -I$(SC2E_DIR) $< $(SC2E_SRCS) $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

.PHONY: sc2-engine-lowram-test
sc2-engine-lowram-test: sc2_engine_lowram_test
	./sc2_engine_lowram_test

all: sc2_engine_lowram_test
sc2-test: sc2-engine-lowram-test
test: sc2-engine-lowram-test
TARGETS += sc2_engine_lowram_test

# The SolarOS SC2 service on a host directory: aliases, safety-number
# verification records and public-room notices, with a second
# in-memory engine as the peer.
SC2S_SRCS := $(ROOT)/src/services/solar_os_sc2.c $(SC2E_DIR)/solar_os_sc2_client.c $(SC2E_SRCS)
sc2_service_test: sc2_service_test.c $(SC2S_SRCS) $(ROOT)/src/services/solar_os_sc2.h $(SC2E_HDRS) $(SC2_SRCS) \
        $(SC2E_DIR)/solar_os_sc2_client.h $(SC2_HDRS) $(SC2_VENDOR_OBJS) sc2_service_stubs/esp_random.h
	$(CC) $(CFLAGS) -Wno-format-truncation -pthread -D_GNU_SOURCE -DpdTICKS_TO_MS\(ticks\)=\(ticks\) -include compat.h \
		-Isc2_service_stubs -Imessaging_stubs -I. -I$(ROOT)/src -I$(ROOT)/src/services $(SC2_INC) \
		$< $(SC2S_SRCS) $(SC2_SRCS) $(SC2_VENDOR_OBJS) -o $@

.PHONY: sc2-service-test
sc2-service-test: sc2_service_test
	./sc2_service_test

all: sc2_service_test
sc2-test: sc2-service-test
test: sc2-service-test
TARGETS += sc2_service_test

# sc2-sync relay choice: failover, return to the primary, fallback visits.
sc2_relay_policy_test: sc2_relay_policy_test.c $(ROOT)/src/services/solar_os_sc2_relay_policy.h
	$(CC) $(CFLAGS) -I$(ROOT)/src/services $< -o $@

.PHONY: sc2-relay-policy-test
sc2-relay-policy-test: sc2_relay_policy_test
	./sc2_relay_policy_test

all: sc2_relay_policy_test
sc2-test: sc2-relay-policy-test
test: sc2-relay-policy-test
TARGETS += sc2_relay_policy_test

encoder_service_test: $(MOTION_ENDPOINT_HEADERS)

motor_service_test: $(MOTION_ENDPOINT_HEADERS)

drv8830_test: $(MOTION_ENDPOINT_HEADERS)

pcnt_encoder_test: $(MOTION_ENDPOINT_HEADERS)

robot_integration_test: $(MOTION_ENDPOINT_HEADERS)

controllers_test: $(MOTION_ENDPOINT_HEADERS)

robot_joint_test: $(MOTION_ENDPOINT_HEADERS)

# Shared EPD policy is linked once into each panel transport fixture.
epd_ssd1683_test epd_ssd1677_test epd_ssd2677_test epd_ssd1685_test: override CFLAGS += -I$(ROOT)/src
epd_ssd1683_test epd_ssd1677_test epd_ssd2677_test epd_ssd1685_test: $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/services/solar_os_epd.h

epd_it8951_test epd_ssd1680_test epd_uc8179_test epd_uc8279_test: override CFLAGS += -I$(ROOT)/src
epd_it8951_test epd_ssd1680_test epd_uc8179_test epd_uc8279_test: $(ROOT)/src/services/solar_os_epd.c $(ROOT)/src/services/solar_os_epd.h $(ROOT)/src/drivers/epd_pixel_budget.c

# Reticulum: the job against a scripted service, and the service and job on
# the real microReticulum, whose crypto overlay needs mbedTLS (the ESP-IDF
# copy that PlatformIO installs; set RETICULUM_MBEDTLS_DIR= to skip).
RETICULUM_STUBS := reticulum_stubs
# Threads and a C++ library: always under the sanitizers (RETICULUM_SANITIZE=
# to build without).
RETICULUM_SANITIZE ?= -fsanitize=address,undefined -fno-omit-frame-pointer
# c++, not make's g++: the dev container's c++ sends sanitized builds to clang.
RETICULUM_CXX ?= c++
RETICULUM_INC := $(RETICULUM_SANITIZE) -D_GNU_SOURCE -include $(RETICULUM_STUBS)/host_compat.h -idirafter $(ROOT)/include \
	-I$(RETICULUM_STUBS) -I. -I$(ROOT)/src -I$(ROOT)/src/jobs -I$(ROOT)/src/services \
	-I$(ROOT)/modules/reticulum/engine
RETICULUM_FREERTOS := $(RETICULUM_STUBS)/host_platform.c $(RETICULUM_STUBS)/host_platform.h \
	$(wildcard $(RETICULUM_STUBS)/freertos/*.h)

reticulum_job_test: reticulum_job_test.c $(ROOT)/src/jobs/solar_os_reticulum_job.c $(RETICULUM_FREERTOS)
	$(CC) $(CFLAGS) $(RETICULUM_INC) reticulum_job_test.c \
		$(RETICULUM_STUBS)/host_platform.c -lpthread -o $@

TARGETS += reticulum_job_test

RETICULUM_MBEDTLS_DIR ?= $(firstword $(wildcard $(HOME)/.platformio/packages/framework-espidf/components/mbedtls/mbedtls))
RNS_DIR := $(ROOT)/src/vendor/microreticulum
RNS_OBJ := reticulum_obj
# RNS_RESOURCE_MAX_TRANSFER_SIZE matches the external module build.
RNS_DEFS := -DUSTORE_USE_UNIVERSALFS=1 -DRNS_USE_FS=1 -DRNS_LOG_LEVEL=4 \
	-DRNS_PERSIST_PATHS=0 -DRNS_PERSIST_KNOWN_DESTINATIONS=0 \
	-DRNS_PERSIST_HASHLIST=0 \
	-DRNS_RESOURCE_MAX_TRANSFER_SIZE=131072 \
	'-DMBEDTLS_CONFIG_FILE="rns_mbedtls_config.h"'
# microReticulum's own idiom, RNS::Link({RNS::Type::NONE}), draws clang's
# braced-scalar warning in the code that uses it.
RNS_INC := $(RETICULUM_INC) -Wno-braced-scalar-init -isystem $(RNS_DIR) -isystem $(RETICULUM_MBEDTLS_DIR)/include \
	-I$(ROOT)/components/wireguard_lwip/src
RNS_CXXFLAGS := $(filter-out -std=% -Werror,$(CFLAGS)) -std=gnu++17 -w
RNS_LIB_SRCS := $(shell find $(RNS_DIR) -name '*.cpp' 2>/dev/null)
RNS_C_SRCS := $(shell find $(RNS_DIR) -name '*.c' 2>/dev/null) \
	$(addprefix $(ROOT)/src/vendor/meshcore/ed25519/,add_scalar.c fe.c ge.c key_exchange.c keypair.c sc.c sha512.c sign.c verify.c) \
	$(ROOT)/components/wireguard_lwip/src/crypto/refc/x25519.c
RNS_MBEDTLS_SRCS := $(addprefix $(RETICULUM_MBEDTLS_DIR)/library/,md.c sha256.c sha512.c aes.c platform_util.c constant_time.c)
RNS_LIB_OBJS := $(patsubst $(ROOT)/%.cpp,$(RNS_OBJ)/%.o,$(RNS_LIB_SRCS)) \
	$(patsubst $(ROOT)/%.c,$(RNS_OBJ)/%.o,$(RNS_C_SRCS)) \
	$(addprefix $(RNS_OBJ)/mbedtls/,$(notdir $(RNS_MBEDTLS_SRCS:.c=.o)))
RETICULUM_SERVICE_SRCS := $(addprefix $(ROOT)/modules/reticulum/engine/,solar_os_reticulum.cpp \
	solar_os_reticulum_lora.cpp solar_os_reticulum_tcp.cpp)
RETICULUM_SERVICE_C_SRCS := $(addprefix $(ROOT)/modules/reticulum/engine/,solar_os_reticulum_lora_frame.c \
	solar_os_reticulum_hdlc.c) $(ROOT)/src/jobs/solar_os_reticulum_job.c

$(RNS_OBJ)/%.o: $(ROOT)/%.cpp $(RETICULUM_STUBS)/rns_mbedtls_config.h
	@mkdir -p $(dir $@)
	$(RETICULUM_CXX) $(RNS_CXXFLAGS) $(RNS_DEFS) $(RNS_INC) -c $< -o $@

# orlp's Ed25519 shifts negative limbs on purpose, as MeshCore's copy does.
$(RNS_OBJ)/%.o: $(ROOT)/%.c $(RETICULUM_STUBS)/rns_mbedtls_config.h
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -Werror,$(CFLAGS)) -w $(RNS_DEFS) $(RNS_INC) -fno-sanitize=shift -c $< -o $@

$(RNS_OBJ)/mbedtls/%.o: $(RETICULUM_MBEDTLS_DIR)/library/%.c $(RETICULUM_STUBS)/rns_mbedtls_config.h
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -Werror,$(CFLAGS)) -w $(RNS_DEFS) $(RNS_INC) -c $< -o $@

# The SolarOS sources under test keep -Werror; the library does not.
RETICULUM_TEST_C_SRCS := $(RETICULUM_SERVICE_C_SRCS) $(RETICULUM_STUBS)/host_platform.c
RETICULUM_TEST_C_OBJS := $(addprefix $(RNS_OBJ)/test/,$(notdir $(RETICULUM_TEST_C_SRCS:.c=.o)))
define RETICULUM_TEST_C_RULE
$(RNS_OBJ)/test/$(notdir $(1:.c=.o)): $(1) $(RETICULUM_FREERTOS) $(wildcard $(ROOT)/modules/reticulum/engine/solar_os_reticulum*.h) $(ROOT)/src/services/solar_os_reticulum.h
	@mkdir -p $(RNS_OBJ)/test
	$$(CC) $$(CFLAGS) $$(RETICULUM_INC) -c $(1) -o $$@
endef
$(foreach s,$(RETICULUM_TEST_C_SRCS),$(eval $(call RETICULUM_TEST_C_RULE,$(s))))

reticulum_service_test: reticulum_service_test.cpp $(RETICULUM_SERVICE_SRCS) \
		$(RETICULUM_TEST_C_OBJS) $(RNS_LIB_OBJS) \
		$(wildcard $(ROOT)/modules/reticulum/engine/solar_os_reticulum*.h) $(ROOT)/src/services/solar_os_reticulum.h
	@test -n "$(RETICULUM_MBEDTLS_DIR)" || { echo "set RETICULUM_MBEDTLS_DIR to an mbedTLS 3.x source tree"; exit 1; }
	$(RETICULUM_CXX) $(filter-out -std=%,$(CFLAGS)) -std=gnu++17 $(RNS_DEFS) $(RNS_INC) \
		reticulum_service_test.cpp $(RETICULUM_SERVICE_SRCS) \
		$(RETICULUM_TEST_C_OBJS) $(RNS_LIB_OBJS) -lpthread -o $@

# The LXMF service is included whole, so a test reaches its internals.
LXMF_SYNC_C_SRCS := $(ROOT)/modules/reticulum/engine/solar_os_lxmf_format.c
LXMF_SYNC_C_OBJS := $(addprefix $(RNS_OBJ)/test/,$(notdir $(LXMF_SYNC_C_SRCS:.c=.o)))
$(foreach s,$(LXMF_SYNC_C_SRCS),$(eval $(call RETICULUM_TEST_C_RULE,$(s))))

lxmf_sync_test: lxmf_sync_test.cpp $(ROOT)/modules/reticulum/engine/solar_os_lxmf.cpp \
		$(LXMF_SYNC_C_OBJS) $(RNS_OBJ)/test/host_platform.o $(RNS_LIB_OBJS) \
		$(wildcard $(ROOT)/modules/reticulum/engine/solar_os_lxmf*.h) $(wildcard $(ROOT)/src/services/solar_os_lxmf*.h)
	@test -n "$(RETICULUM_MBEDTLS_DIR)" || { echo "set RETICULUM_MBEDTLS_DIR to an mbedTLS 3.x source tree"; exit 1; }
	$(RETICULUM_CXX) $(filter-out -std=%,$(CFLAGS)) -std=gnu++17 -Wno-deprecated-declarations \
		-Wno-missing-field-initializers -Wno-extra -DSOLAR_OS_RETICULUM_EXTERNAL=1 $(RNS_DEFS) $(RNS_INC) \
		lxmf_sync_test.cpp $(LXMF_SYNC_C_OBJS) $(RNS_OBJ)/test/host_platform.o \
		$(RNS_LIB_OBJS) -lpthread -o $@

.PHONY: reticulum-test
reticulum-test: reticulum_job_test $(if $(RETICULUM_MBEDTLS_DIR),reticulum_service_test lxmf_sync_test)
	./reticulum_job_test
	$(if $(RETICULUM_MBEDTLS_DIR),./reticulum_service_test)
	$(if $(RETICULUM_MBEDTLS_DIR),./lxmf_sync_test)

test: reticulum-test
