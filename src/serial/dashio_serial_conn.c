/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The Dash protocol on a UART (the devicetree's dashio-serial alias): one host, always there as far
 * as the library can tell. The UART interrupt moves bytes between the UART and two ring buffers;
 * a receive thread feeds the parser, and a send thread queues each outbound message whole.
 */

#include <dashio_serial_conn.h>
#include <dashio_internals.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/ring_buffer.h>

LOG_MODULE_REGISTER(dashio_serial_conn, CONFIG_DASHIO_SERIAL_LOG_LEVEL);

#define SERIAL_UART DT_ALIAS(dashio_serial)

/* How long a message waits for the host to take earlier ones before it's dropped */
#define SERIAL_TX_TIMEOUT K_MSEC(500)

static const struct device *const serial_uart = DEVICE_DT_GET(SERIAL_UART);

RING_BUF_DECLARE(serial_rx_ring, CONFIG_DASHIO_SERIAL_RX_BUF_SIZE);
RING_BUF_DECLARE(serial_tx_ring, CONFIG_DASHIO_SERIAL_TX_BUF_SIZE);
static K_SEM_DEFINE(serial_rx_ready, 0, 1);
static K_SEM_DEFINE(serial_tx_space, 0, 1);

static atomic_t serial_enabled = ATOMIC_INIT(1); // serial_set_enabled(), maybe before init
static atomic_t serial_rx_dropped;
static dashio_rx_message_t serial_parser;

DASHIO_TX_QUEUE_DEFINE(serial_tx_queue, DASHIO_SERIAL_CONN_BIT);

K_THREAD_STACK_DEFINE(serial_rx_stack_area, CONFIG_DASHIO_SERIAL_RX_STACK_SIZE);
K_THREAD_STACK_DEFINE(serial_tx_stack_area, CONFIG_DASHIO_SERIAL_TX_STACK_SIZE);
static struct k_thread serial_rx_thread_data;
static struct k_thread serial_tx_thread_data;

static void serial_uart_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	(void)uart_irq_update(dev);

	while (uart_irq_rx_ready(dev)) {
		uint8_t bytes[32];
		int len = uart_fifo_read(dev, bytes, sizeof(bytes));

		if (len <= 0) {
			break;
		}
		if (ring_buf_put(&serial_rx_ring, bytes, len) < (uint32_t)len) {
			atomic_add(&serial_rx_dropped, len);
		}
		k_sem_give(&serial_rx_ready);
	}

	/*
	 * Peek, then take what the FIFO accepted: Zephyr main's ring buffer has no claim/finish,
	 * and NCS's has no get_ptr/consume
	 */
	if (uart_irq_tx_ready(dev)) {
		uint8_t bytes[32];
		uint32_t len = ring_buf_peek(&serial_tx_ring, bytes, sizeof(bytes));

		if (len == 0) {
			uart_irq_tx_disable(dev);
		} else {
			int sent = uart_fifo_fill(dev, bytes, len);

			if (sent > 0) {
				ring_buf_get(&serial_tx_ring, bytes, sent);
				k_sem_give(&serial_tx_space);
			}
		}
	}
}

/* Wait until the send buffer has room for len bytes (or is empty, for a longer message) */
static bool serial_tx_wait_space(size_t len)
{
	size_t wanted = MIN(len, ring_buf_capacity_get(&serial_tx_ring));

	while (ring_buf_space_get(&serial_tx_ring) < wanted) {
		if (k_sem_take(&serial_tx_space, SERIAL_TX_TIMEOUT) != 0) {
			return false;
		}
	}
	return true;
}

/* Queue a message for the UART, whole: a host that isn't reading never gets part of one */
static void serial_write(const uint8_t *data, size_t len)
{
	if (!serial_tx_wait_space(len)) {
		LOG_DBG("Host not reading: %zu bytes dropped", len);
		return;
	}
	while (len > 0) {
		uint32_t put = ring_buf_put(&serial_tx_ring, data, len);

		uart_irq_tx_enable(serial_uart);
		data += put;
		len -= put;
		if (len > 0 && !serial_tx_wait_space(1)) {
			LOG_WRN("Host stopped reading: %zu bytes of a message dropped", len);
			return;
		}
	}
}

static void serial_rx_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (1) {
		uint8_t chunk[64];
		uint32_t len;

		k_sem_take(&serial_rx_ready, K_FOREVER);
		while ((len = ring_buf_get(&serial_rx_ring, chunk, sizeof(chunk))) > 0) {
			if (atomic_get(&serial_enabled)) {
				dashio_rx_feed(&serial_parser, (const char *)chunk, len);
			}
		}
		atomic_val_t dropped = atomic_set(&serial_rx_dropped, 0);

		if (dropped > 0) {
			LOG_WRN("Receive buffer full: %ld bytes dropped", (long)dropped);
		}
	}
}

static void serial_tx_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_tx_queue_start(&serial_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&serial_tx_queue, K_FOREVER);

		if (buf == NULL) {
			continue;
		}
		if (atomic_get(&serial_enabled)) {
			serial_write(buf->data, buf->len);
		}
		net_buf_unref(buf);
	}
}

int serial_set_enabled(bool enable)
{
	atomic_set(&serial_enabled, enable ? 1 : 0);
	return 0;
}

bool serial_is_enabled(void)
{
	return atomic_get(&serial_enabled) != 0;
}

bool serial_conn_init(void)
{
	if (!device_is_ready(serial_uart)) {
		LOG_ERR("UART %s not ready", serial_uart->name);
		return false;
	}

	dashio_rx_message_init(&serial_parser);
	dashio_conn_serial_init(&serial_parser.dashio_connection, 0);

	int err = uart_irq_callback_user_data_set(serial_uart, serial_uart_isr, NULL);

	if (err) {
		LOG_ERR("UART %s has no interrupt API: %d", serial_uart->name, err);
		return false;
	}
	uart_irq_rx_enable(serial_uart);

	k_tid_t tid = k_thread_create(&serial_rx_thread_data, serial_rx_stack_area,
				      K_THREAD_STACK_SIZEOF(serial_rx_stack_area),
				      serial_rx_thread_function, NULL, NULL, NULL,
				      SERIAL_CONN_PRIORITY, 0, K_NO_WAIT);
	k_thread_name_set(tid, "DashIO Serial RX");
	tid = k_thread_create(&serial_tx_thread_data, serial_tx_stack_area,
			      K_THREAD_STACK_SIZEOF(serial_tx_stack_area), serial_tx_thread_function,
			      NULL, NULL, NULL, SERIAL_CONN_PRIORITY - 1, 0, K_NO_WAIT);
	k_thread_name_set(tid, "DashIO Serial TX");

	LOG_INF("Serial connection on %s", serial_uart->name);
	return true;
}
