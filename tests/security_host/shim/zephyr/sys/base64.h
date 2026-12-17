#pragma once
/* Zephyr's base64 API has the same signatures as mbedtls's */
#include <mbedtls/base64.h>
#define base64_encode mbedtls_base64_encode
#define base64_decode mbedtls_base64_decode
