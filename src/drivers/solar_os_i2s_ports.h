#pragma once

#include "soc/soc_caps.h"

#if defined(SOC_I2S_NUM)
#define SOLAR_OS_I2S_PORT_COUNT SOC_I2S_NUM
#elif SOC_I2S_SUPPORTED
#include "hal/i2s_ll.h"
#define SOLAR_OS_I2S_PORT_COUNT I2S_LL_INST_NUM
#else
#define SOLAR_OS_I2S_PORT_COUNT 0
#endif
