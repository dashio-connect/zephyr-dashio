#ifndef TCP_CONN_H
#define TCP_CONN_H

#pragma once

#include <zephyr/sys/byteorder.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TCP_CONN_STACK_SIZE 4096
#define TCP_CONN_PRIORITY 5

bool tcp_client_init(uint8_t max_num_clients);

bool tcp_has_connection(void);

#ifdef __cplusplus
}
#endif


#endif // TCP_CONN_H