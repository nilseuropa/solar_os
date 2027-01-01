#pragma once

/* These tests exercise key policy without SDK power or Bluetooth services. */
#ifndef CONFIG_PM_ENABLE
#define CONFIG_PM_ENABLE 0
#endif
#ifndef CONFIG_BT_ENABLED
#define CONFIG_BT_ENABLED 0
#endif
