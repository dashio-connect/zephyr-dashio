/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The protocol test app: one control of each common type, a Menu and a ButtonGroup (config_1.c64,
 * from layout.py), reached over the serial connection by pytest/test_protocol.py. Each handler sends
 * the new value back, as an application would, so the tests see the whole round trip.
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <dashio.h>
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_TASKS)
#include <dashio_tasks.h>
#endif

static const char *selections[] = {"Red", "Green", "Blue"};
static bool button_on;
static char text[64] = "Hello";

static void knob_handler(const dashio_rx_msg_t *msg)
{
	dashio_send_knob(msg->control_id, msg->control_data.rx_float_value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_KNOB, "KNB", knob_handler);

static void slider_handler(const dashio_rx_msg_t *msg)
{
	dashio_send_slider(msg->control_id, msg->control_data.rx_float_value);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SLIDER, NULL, slider_handler); // SLDR and MSLDR

static void button_handler(const dashio_rx_msg_t *msg)
{
	button_on = !button_on;
	dashio_send_button(msg->control_id, button_on ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "BTN", button_handler);

/* The ButtonGroup's buttons: the one pressed on, the other off */
static void group_handler(const dashio_rx_msg_t *msg)
{
	bool gb1 = strcmp(msg->control_id, "GB1") == 0;

	dashio_send_button("GB1", gb1 ? DASHIO_BUTTON_ON : DASHIO_BUTTON_OFF);
	dashio_send_button("GB2", gb1 ? DASHIO_BUTTON_OFF : DASHIO_BUTTON_ON);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "GB1", group_handler);
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_BUTTON, "GB2", group_handler);

static void text_handler(const dashio_rx_msg_t *msg)
{
	snprintf(text, sizeof(text), "%s", msg->control_data.text); /* msg is only valid here */
	dashio_send_text_box("TXT", text, DASHIO_COLOR_WHITE);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "TXT", text_handler);

static void selector_handler(const dashio_rx_msg_t *msg)
{
	int position = msg->control_data.rx_int_value;

	if (position >= 0 && position < (int)ARRAY_SIZE(selections)) {
		dashio_send_selector_position("SLCT", position);
	}
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_SELECTOR, "SLCT", selector_handler);

#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
/*
 * Test only: a certificate that has logged in (CERT), which an installation needs. Here there's no
 * Dash server to log in to.
 */
static void cert_state_handler(const dashio_rx_msg_t *msg)
{
	ARG_UNUSED(msg);
	(void)dashio_cert_set_state(DASHIO_CERT_STATE_CERT);
}
DASHIO_HANDLER_DEFINE(DASHIO_CONTROL_TEXT, "CERTSTATE", cert_state_handler);
#endif

#if IS_ENABLED(CONFIG_DASHIO_TASKS)
/* A function for tasks' call outputs: says what it was given, on the text box */
static void echo(const struct dashio_task_value *args, size_t count)
{
	static char said[64];
	int len = snprintf(said, sizeof(said), "echo");

	for (size_t i = 0; i < count && len < (int)sizeof(said); i++) {
		len += (args[i].type == DASHIO_TASK_NUMBER)
			       ? snprintf(&said[len], sizeof(said) - len, " %g", (double)args[i].number)
			       : snprintf(&said[len], sizeof(said) - len, " %s", args[i].text);
	}
	dashio_send_text_box("TXT", said, DASHIO_COLOR_WHITE);
}
DASHIO_TASK_CALL_DEFINE(echo, echo);
#endif

int main(void)
{
	dashio_init("ProtoTest", "Protocol test");
	dashio_init_knob("KNB", 25.0f);
	dashio_init_slider("SLDR", 50.0f);
	dashio_init_slider("MSLDR", 75.0f);
	dashio_init_dial("DIAL", 12.5f);
	dashio_init_button("BTN", DASHIO_BUTTON_OFF);
	dashio_init_button("GB1", DASHIO_BUTTON_ON);
	dashio_init_button("GB2", DASHIO_BUTTON_OFF);
	dashio_init_text_box("TXT", text, DASHIO_COLOR_WHITE);
	dashio_init_selector("SLCT", 0, selections, ARRAY_SIZE(selections));
	printk("Protocol test app ready\n");
	return 0;
}
