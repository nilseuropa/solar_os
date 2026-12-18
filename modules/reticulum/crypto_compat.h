#pragma once

/* Preserve the native port's streaming HMAC and custom ADC-seeded DRBG on
 * the pinned SDK. These primitives moved to private headers in Mbed TLS 4. */
#if defined(SOLAR_OS_SDK_PSA_CRYPTO)
#define MBEDTLS_DECLARE_PRIVATE_IDENTIFIERS
#include "mbedtls/private/ctr_drbg.h"
#include "mbedtls/private/sha256.h"
#include "mbedtls/private/sha512.h"
#else
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/sha256.h"
#include "mbedtls/sha512.h"
#endif
#include "mbedtls/md.h"
