// mbedtls-config.h
#ifndef MBEDTLS_CONFIG_H
#define MBEDTLS_CONFIG_H

/* Enable necessary features for MQTT over TLS */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_KEY_EXCHANGE_RSA_ENABLED
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_AES_C
#define MBEDTLS_RSA_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_PK_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_CTR_DRBG_C
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_SHA256_C
#define MBEDTLS_MD_C

/* Platform specific */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C

/* Additional configs based on CONFIG_DASHIO_MQTT_MBEDTLS_HEAP_SIZE */
#define MBEDTLS_MEMORY_ALIGN_MULTIPLE 4

#include "mbedtls/check_config.h"

#endif /* MBEDTLS_CONFIG_H */