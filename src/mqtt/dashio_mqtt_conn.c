#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_mqtt_conn.h>
#include <dashio_internals.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/random/random.h>
#include <string.h>
#include <errno.h>

#define DASHIO_SERVER_URL "dash.dashio.io"
#define DASHIO_SERVER_PORT 8883
#define MQTT_CLIENT_ID_MAX_LEN 64
#define MQTT_KEEPALIVE 60
#define MQTT_CONNECT_TIMEOUT_MS 30000
#define TLS_SEC_TAG 1

K_THREAD_STACK_DEFINE(mqtt_zbus_stack_area, CONFIG_DASHIO_MQTT_TX_STACK_SIZE);
K_THREAD_STACK_DEFINE(mqtt_rx_stack_area, CONFIG_DASHIO_MQTT_RX_STACK_SIZE);

struct k_thread mqtt_zbus_thread_data;
struct k_thread mqtt_rx_thread_data;

ZBUS_SUBSCRIBER_DEFINE(mqtt_outbound_sub, 4);

/* MQTT client instance */
static struct mqtt_client mqtt_cli;
static struct sockaddr_storage broker_addr;
static struct zsock_pollfd mqtt_poll_fd;
static bool mqtt_connected = false;
static k_tid_t mqtt_rx_tid = 0;

/* MQTT buffers */
static uint8_t rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static uint8_t tx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static char client_id[MQTT_CLIENT_ID_MAX_LEN];
static char subscription_topic[128]; /* Buffer for subscription topic */

void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3);
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3);

static k_tid_t mqtt_tx_zbus_tid = 0;


int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len);

static dashio_rx_message_t mqtt_parser;

/* MQTT event handler */
static void dashio_mqtt_event_handler(struct mqtt_client *const cli, const struct mqtt_evt *evt)
{
    switch (evt->type) {
    case MQTT_EVT_CONNACK:
        if (evt->result == 0) {
            printk("MQTT client connected!\n");
            mqtt_connected = true;

            /* Subscribe to control topic after successful connection */
            int ret = dashio_mqtt_subscribe_topic(subscription_topic);
            if (ret != 0) {
                printk("Failed to subscribe to topic %s: %d\n", subscription_topic, ret);
            } else {
                printk("Subscribed to topic: %s\n", subscription_topic);
            }
        } else {
            printk("MQTT connect failed: %d\n", evt->result);
            mqtt_connected = false;
        }
        break;

    case MQTT_EVT_DISCONNECT:
        printk("MQTT client disconnected: %d\n", evt->result);
        mqtt_connected = false;
        break;

    case MQTT_EVT_PUBLISH:
        if (evt->param.publish.message.payload.len > 0) {
            // Process received message
            int processed = dashio_mqtt_rx_msg((const char*)evt->param.publish.message.payload.data,
                                      evt->param.publish.message.payload.len);
            printk("MQTT RX processed %d messages\n", processed);
        }
        break;

    case MQTT_EVT_PUBACK:
        printk("MQTT PUBACK received\n");
        break;

    case MQTT_EVT_SUBACK:
        printk("MQTT SUBACK received\n");
        break;

    case MQTT_EVT_PINGRESP:
        printk("MQTT PINGRESP received\n");
        break;

    default:
        printk("MQTT event: %d\n", evt->type);
        break;
    }
}

/* Setup TLS credentials *//* Setup TLS credentials */

static int dashio_mqtt_setup_tls_credentials(void)
{
    int ret;

    /* Let's Encrypt ISRG Root X1 certificate in DER format (binary) */
    /* This is the same certificate but in binary DER format instead of PEM */
    static const unsigned char isrg_root_x1_cert_der[] = {
        0x30, 0x82, 0x05, 0x6b, 0x30, 0x82, 0x03, 0x53, 0xa0, 0x03, 0x02, 0x01,
        0x02, 0x02, 0x10, 0x02, 0x02, 0x90, 0xcf, 0xb0, 0xd2, 0x40, 0xe3, 0x59,
        0x44, 0x63, 0xe0, 0xbb, 0x63, 0x82, 0x8b, 0x30, 0x0d, 0x06, 0x09, 0x2a,
        0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00, 0x30, 0x4f,
        0x31, 0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55,
        0x53, 0x31, 0x29, 0x30, 0x27, 0x06, 0x03, 0x55, 0x04, 0x0a, 0x13, 0x20,
        0x49, 0x6e, 0x74, 0x65, 0x72, 0x6e, 0x65, 0x74, 0x20, 0x53, 0x65, 0x63,
        0x75, 0x72, 0x69, 0x74, 0x79, 0x20, 0x52, 0x65, 0x73, 0x65, 0x61, 0x72,
        0x63, 0x68, 0x20, 0x47, 0x72, 0x6f, 0x75, 0x70, 0x31, 0x15, 0x30, 0x13,
        0x06, 0x03, 0x55, 0x04, 0x03, 0x13, 0x0c, 0x49, 0x53, 0x52, 0x47, 0x20,
        0x52, 0x6f, 0x6f, 0x74, 0x20, 0x58, 0x31, 0x30, 0x1e, 0x17, 0x0d, 0x31,
        0x35, 0x30, 0x36, 0x30, 0x34, 0x31, 0x31, 0x30, 0x34, 0x33, 0x38, 0x5a,
        0x17, 0x0d, 0x33, 0x35, 0x30, 0x36, 0x30, 0x34, 0x31, 0x31, 0x30, 0x34,
        0x33, 0x38, 0x5a, 0x30, 0x4f, 0x31, 0x0b, 0x30, 0x09, 0x06, 0x03, 0x55,
        0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31, 0x29, 0x30, 0x27, 0x06, 0x03,
        0x55, 0x04, 0x0a, 0x13, 0x20, 0x49, 0x6e, 0x74, 0x65, 0x72, 0x6e, 0x65,
        0x74, 0x20, 0x53, 0x65, 0x63, 0x75, 0x72, 0x69, 0x74, 0x79, 0x20, 0x52,
        0x65, 0x73, 0x65, 0x61, 0x72, 0x63, 0x68, 0x20, 0x47, 0x72, 0x6f, 0x75,
        0x70, 0x31, 0x15, 0x30, 0x13, 0x06, 0x03, 0x55, 0x04, 0x03, 0x13, 0x0c,
        0x49, 0x53, 0x52, 0x47, 0x20, 0x52, 0x6f, 0x6f, 0x74, 0x20, 0x58, 0x31,
        0x30, 0x82, 0x02, 0x22, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
        0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x82, 0x02, 0x0f, 0x00,
        0x30, 0x82, 0x02, 0x0a, 0x02, 0x82, 0x02, 0x01, 0x00, 0xad, 0xe8, 0x24,
        0x73, 0xf4, 0x14, 0x37, 0xf3, 0x9b, 0x9e, 0x2b, 0x57, 0x28, 0x1c, 0x87,
        0xbe, 0xdc, 0xb7, 0xdf, 0x38, 0x90, 0x8c, 0x6e, 0x3c, 0xe6, 0x57, 0xa0,
        0x78, 0xf7, 0x75, 0xc2, 0xa2, 0xfe, 0xf5, 0x6a, 0x6e, 0xf6, 0x00, 0x4f,
        0x28, 0xdb, 0xde, 0x68, 0x86, 0x6c, 0x44, 0x93, 0xb6, 0xb1, 0x63, 0xfd,
        0x14, 0x12, 0x6b, 0xbf, 0x1f, 0xd2, 0xea, 0x31, 0x9b, 0x21, 0x7e, 0xd1,
        0x33, 0x3c, 0xba, 0x48, 0xf5, 0xdd, 0x79, 0xdf, 0xb3, 0xb8, 0xff, 0x12,
        0xf1, 0x21, 0x9a, 0x4b, 0xc1, 0x8a, 0x86, 0x71, 0x69, 0x4a, 0x66, 0x66,
        0x6c, 0x8f, 0x7e, 0x3c, 0x70, 0xbf, 0xad, 0x29, 0x22, 0x06, 0xf3, 0xe4,
        0xc0, 0xe6, 0x80, 0xae, 0xe2, 0x4b, 0x8f, 0xb7, 0x99, 0x7e, 0x94, 0x03,
        0x9f, 0xd3, 0x47, 0x97, 0x7c, 0x99, 0x48, 0x23, 0x53, 0xe8, 0x38, 0xae,
        0x4f, 0x0a, 0x6f, 0x83, 0x2e, 0xd1, 0x49, 0x57, 0x8c, 0x80, 0x74, 0xb6,
        0xda, 0x2f, 0xd0, 0x38, 0x8d, 0x7b, 0x03, 0x70, 0x21, 0x1b, 0x75, 0xf2,
        0x30, 0x3c, 0xfa, 0x8f, 0xae, 0xdd, 0xda, 0x63, 0xab, 0xeb, 0x16, 0x4f,
        0xc2, 0x8e, 0x11, 0x4b, 0x7e, 0xcf, 0x0b, 0xe8, 0xff, 0xb5, 0x77, 0x2e,
        0xf4, 0xb2, 0x7b, 0x4a, 0xe0, 0x4c, 0x12, 0x25, 0x0c, 0x70, 0x8d, 0x03,
        0x29, 0xa0, 0xe1, 0x53, 0x24, 0xec, 0x13, 0xd9, 0xee, 0x19, 0xbf, 0x10,
        0xb3, 0x4a, 0x8c, 0x3f, 0x89, 0xa3, 0x61, 0x51, 0xde, 0xac, 0x87, 0x07,
        0x94, 0xf4, 0x63, 0x71, 0xec, 0x2e, 0xe2, 0x6f, 0x5b, 0x98, 0x81, 0xe1,
        0x89, 0x5c, 0x34, 0x79, 0x6c, 0x76, 0xef, 0x3b, 0x90, 0x62, 0x79, 0xe6,
        0xdb, 0xa4, 0x9a, 0x2f, 0x26, 0xc5, 0xd0, 0x10, 0xe1, 0x0e, 0xde, 0xd9,
        0x10, 0x8e, 0x16, 0xfb, 0xb7, 0xf7, 0xa8, 0xf7, 0xc7, 0xe5, 0x02, 0x07,
        0x98, 0x8f, 0x36, 0x08, 0x95, 0xe7, 0xe2, 0x37, 0x96, 0x0d, 0x36, 0x75,
        0x9e, 0xfb, 0x0e, 0x72, 0xb1, 0x1d, 0x9b, 0xbc, 0x03, 0xf9, 0x49, 0x05,
        0xd8, 0x81, 0xdd, 0x05, 0xb4, 0x2a, 0xd6, 0x41, 0xe9, 0xac, 0x01, 0x76,
        0x95, 0x0a, 0x0f, 0xd8, 0xdf, 0xd5, 0xbd, 0x12, 0x1f, 0x35, 0x2f, 0x28,
        0x17, 0x6c, 0xd2, 0x98, 0xc1, 0xa8, 0x09, 0x64, 0x77, 0x6e, 0x47, 0x37,
        0xba, 0xce, 0xac, 0x59, 0x5e, 0x68, 0x9d, 0x7f, 0x72, 0xd6, 0x89, 0xc5,
        0x06, 0x41, 0x29, 0x3e, 0x59, 0x3e, 0xdd, 0x26, 0xf5, 0x24, 0xc9, 0x11,
        0xa7, 0x5a, 0xa3, 0x4c, 0x40, 0x1f, 0x46, 0xa1, 0x99, 0xb5, 0xa7, 0x3a,
        0x51, 0x6e, 0x86, 0x3b, 0x9e, 0x7d, 0x72, 0xa7, 0x12, 0x05, 0x78, 0x59,
        0xed, 0x3e, 0x51, 0x78, 0x15, 0x0b, 0x03, 0x8f, 0x8d, 0xd0, 0x2f, 0x05,
        0xb2, 0x3e, 0x7b, 0x4a, 0x1c, 0x4b, 0x73, 0x05, 0x12, 0xfc, 0xc6, 0xea,
        0xe0, 0x50, 0x13, 0x7c, 0x43, 0x93, 0x74, 0xb3, 0xca, 0x74, 0xe7, 0x8e,
        0x1f, 0x01, 0x08, 0xd0, 0x30, 0xd4, 0x5b, 0x71, 0x36, 0xb4, 0x07, 0xba,
        0xc1, 0x30, 0x30, 0x5c, 0x48, 0xb7, 0x82, 0x3b, 0x98, 0xa6, 0x7d, 0x60,
        0x8a, 0xa2, 0xa3, 0x29, 0x82, 0xcc, 0xba, 0xbd, 0x83, 0x04, 0x1b, 0xa2,
        0x83, 0x03, 0x41, 0xa1, 0xd6, 0x05, 0xf1, 0x1b, 0xc2, 0xb6, 0xf0, 0xa8,
        0x7c, 0x86, 0x3b, 0x46, 0xa8, 0x48, 0x2a, 0x88, 0xdc, 0x76, 0x9a, 0x76,
        0xbf, 0x1f, 0x6a, 0xa5, 0x3d, 0x19, 0x8f, 0xeb, 0x38, 0xf3, 0x64, 0xde,
        0xc8, 0x2b, 0x0d, 0x0a, 0x28, 0xff, 0xf7, 0xdb, 0xe2, 0x15, 0x42, 0xd4,
        0x22, 0xd0, 0x27, 0x5d, 0xe1, 0x79, 0xfe, 0x18, 0xe7, 0x70, 0x88, 0xad,
        0x4e, 0xe6, 0xd9, 0x8b, 0x3a, 0xc6, 0xdd, 0x27, 0x51, 0x6e, 0xff, 0xbc,
        0x64, 0xf5, 0x33, 0x43, 0x4f, 0x02, 0x03, 0x01, 0x00, 0x01, 0xa3, 0x42,
        0x30, 0x40, 0x30, 0x0e, 0x06, 0x03, 0x55, 0x1d, 0x0f, 0x01, 0x01, 0xff,
        0x04, 0x04, 0x03, 0x02, 0x01, 0x06, 0x30, 0x0f, 0x06, 0x03, 0x55, 0x1d,
        0x13, 0x01, 0x01, 0xff, 0x04, 0x05, 0x30, 0x03, 0x01, 0x01, 0xff, 0x30,
        0x1d, 0x06, 0x03, 0x55, 0x1d, 0x0e, 0x04, 0x16, 0x04, 0x14, 0x79, 0xb4,
        0x59, 0xe6, 0x7b, 0xb6, 0xe5, 0xe4, 0x01, 0x73, 0x80, 0x08, 0x88, 0xc8,
        0x1a, 0x58, 0xf6, 0xe9, 0x9b, 0x6e, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86,
        0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b, 0x05, 0x00, 0x03, 0x82, 0x02,
        0x01, 0x00, 0x55, 0x1f, 0x58, 0xa9, 0xbc, 0xb2, 0xa8, 0x50, 0xd0, 0x0c,
        0xb1, 0xd8, 0x1a, 0x69, 0x20, 0x27, 0x29, 0x08, 0xac, 0x61, 0x75, 0x5c,
        0x8a, 0x6e, 0xf8, 0x82, 0xe5, 0x69, 0x2f, 0xd5, 0xf6, 0x56, 0x4b, 0xb9,
        0xb8, 0x73, 0x10, 0x59, 0xd3, 0x21, 0x97, 0x7e, 0xe7, 0x4c, 0x71, 0xfb,
        0xb2, 0xd2, 0x60, 0xad, 0x39, 0xa8, 0x0b, 0xea, 0x17, 0x21, 0x56, 0x85,
        0xf1, 0x50, 0x0e, 0x59, 0xeb, 0xce, 0xe0, 0x59, 0xe9, 0xba, 0xc9, 0x15,
        0xef, 0x86, 0x9d, 0x8f, 0x84, 0x80, 0xf6, 0xe4, 0xe9, 0x91, 0x90, 0xdc,
        0x17, 0x9b, 0x62, 0x1b, 0x45, 0xf0, 0x66, 0x95, 0xd2, 0x7c, 0x6f, 0xc2,
        0xea, 0x3b, 0xef, 0x1f, 0xcf, 0xcb, 0xd6, 0xae, 0x27, 0xf1, 0xa9, 0xb0,
        0xc8, 0xae, 0xfd, 0x7d, 0x7d, 0x9a, 0xfa, 0x22, 0x04, 0xeb, 0xff, 0xd9,
        0x7f, 0xea, 0x91, 0x2b, 0x22, 0xb1, 0x17, 0x0e, 0x8f, 0xf2, 0x8a, 0x34,
        0x5b, 0x58, 0xd8, 0xfc, 0x01, 0xc9, 0x54, 0xb9, 0xb8, 0x26, 0xcc, 0x8a,
        0x88, 0x33, 0x89, 0x4c, 0x2d, 0x84, 0x3c, 0x82, 0xdf, 0xee, 0x96, 0x57,
        0x05, 0xba, 0x2c, 0xbb, 0xf7, 0xc4, 0xb7, 0xc7, 0x4e, 0x3b, 0x82, 0xbe,
        0x31, 0xc8, 0x22, 0x73, 0x73, 0x92, 0xd1, 0xc2, 0x80, 0xa4, 0x39, 0x39,
        0x10, 0x33, 0x23, 0x82, 0x4c, 0x3c, 0x9f, 0x86, 0xb2, 0x55, 0x98, 0x1d,
        0xbe, 0x29, 0x86, 0x8c, 0x22, 0x9b, 0x9e, 0xe2, 0x6b, 0x3b, 0x57, 0x3a,
        0x82, 0x70, 0x4d, 0xdc, 0x09, 0xc7, 0x89, 0xcb, 0x0a, 0x07, 0x4d, 0x6c,
        0xe8, 0x5d, 0x8e, 0xc9, 0xef, 0xce, 0xab, 0xc7, 0xbb, 0xb5, 0x2b, 0x4e,
        0x45, 0xd6, 0x4a, 0xd0, 0x26, 0xcc, 0xe5, 0x72, 0xca, 0x08, 0x6a, 0xa5,
        0x95, 0xe3, 0x15, 0xa1, 0xf7, 0xa4, 0xed, 0xc9, 0x2c, 0x5f, 0xa5, 0xfb,
        0xff, 0xac, 0x28, 0x02, 0x2e, 0xbe, 0xd7, 0x7b, 0xbb, 0xe3, 0x71, 0x7b,
        0x90, 0x16, 0xd3, 0x07, 0x5e, 0x46, 0x53, 0x7c, 0x37, 0x01, 0x42, 0x8c,
        0xd3, 0xc4, 0x96, 0x9c, 0xd5, 0x99, 0xb5, 0x2a, 0xe0, 0x95, 0x1a, 0x80,
        0x48, 0xae, 0x4c, 0x39, 0x07, 0xce, 0xcc, 0x47, 0xa4, 0x52, 0x95, 0x2b,
        0xba, 0xb8, 0xfb, 0xad, 0xd2, 0x33, 0x53, 0x7d, 0xe5, 0x1d, 0x4d, 0x6d,
        0xd5, 0xa1, 0xb1, 0xc7, 0x42, 0x6f, 0xe6, 0x40, 0x27, 0x35, 0x5c, 0xa3,
        0x28, 0xb7, 0x07, 0x8d, 0xe7, 0x8e, 0x33, 0x90, 0xe7, 0x23, 0x9f, 0xfb,
        0x50, 0x9c, 0x79, 0x6c, 0x46, 0xd5, 0xb4, 0x15, 0xb3, 0x96, 0x6e, 0x7e,
        0x9b, 0x0c, 0x96, 0x3a, 0xb8, 0x52, 0x2d, 0x3f, 0xd6, 0x5b, 0xe1, 0xfb,
        0x08, 0xc2, 0x84, 0xfe, 0x24, 0xa8, 0xa3, 0x89, 0xda, 0xac, 0x6a, 0xe1,
        0x18, 0x2a, 0xb1, 0xa8, 0x43, 0x61, 0x5b, 0xd3, 0x1f, 0xdc, 0x3b, 0x8d,
        0x76, 0xf2, 0x2d, 0xe8, 0x8d, 0x75, 0xdf, 0x17, 0x33, 0x6c, 0x3d, 0x53,
        0xfb, 0x7b, 0xcb, 0x41, 0x5f, 0xff, 0xdc, 0xa2, 0xd0, 0x61, 0x38, 0xe1,
        0x96, 0xb8, 0xac, 0x5d, 0x8b, 0x37, 0xd7, 0x75, 0xd5, 0x33, 0xc0, 0x99,
        0x11, 0xae, 0x9d, 0x41, 0xc1, 0x72, 0x75, 0x84, 0xbe, 0x02, 0x41, 0x42,
        0x5f, 0x67, 0x24, 0x48, 0x94, 0xd1, 0x9b, 0x27, 0xbe, 0x07, 0x3f, 0xb9,
        0xb8, 0x4f, 0x81, 0x74, 0x51, 0xe1, 0x7a, 0xb7, 0xed, 0x9d, 0x23, 0xe2,
        0xbe, 0xe0, 0xd5, 0x28, 0x04, 0x13, 0x3c, 0x31, 0x03, 0x9e, 0xdd, 0x7a,
        0x6c, 0x8f, 0xc6, 0x07, 0x18, 0xc6, 0x7f, 0xde, 0x47, 0x8e, 0x3f, 0x28,
        0x9e, 0x04, 0x06, 0xcf, 0xa5, 0x54, 0x34, 0x77, 0xbd, 0xec, 0x89, 0x9b,
        0xe9, 0x17, 0x43, 0xdf, 0x5b, 0xdb, 0x5f, 0xfe, 0x8e, 0x1e, 0x57, 0xa2,
        0xcd, 0x40, 0x9d, 0x7e, 0x62, 0x22, 0xda, 0xde, 0x18, 0x27
    };

    printk("Adding TLS certificate (DER format) to sec_tag %d (size: %d bytes)\n",
           TLS_SEC_TAG, sizeof(isrg_root_x1_cert_der));

    /* First, try to delete any existing credential with this tag (ignore errors) */
    tls_credential_delete(TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);

    ret = tls_credential_add(TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
                           isrg_root_x1_cert_der, sizeof(isrg_root_x1_cert_der));
    if (ret < 0) {
        printk("ERROR: Failed to add CA certificate: %d\n", ret);
        printk("  errno: %d (%s)\n", errno, strerror(errno));
        return ret;
    }

    printk("TLS certificate (DER) added successfully\n");
    return 0;
}

/* Initialize MQTT client configuration */
static int dashio_mqtt_client_configure(const char *username, const char *password)
{
    struct sockaddr_in *broker4 = (struct sockaddr_in *)&broker_addr;
    int ret;

    /* Generate unique client ID */
    snprintf(client_id, sizeof(client_id), "dashio_client_%08x",
             (unsigned int)sys_rand32_get());

    printk("MQTT Client ID: %s\n", client_id);

    /* Resolve broker address */
    memset(&broker_addr, 0, sizeof(broker_addr));
    broker4->sin_family = AF_INET;
    broker4->sin_port = htons(DASHIO_SERVER_PORT);

    /* Try hostname resolution */
    struct zsock_addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP
    };
    struct zsock_addrinfo *result;

    printk("Resolving hostname: %s\n", DASHIO_SERVER_URL);
    ret = zsock_getaddrinfo(DASHIO_SERVER_URL, NULL, &hints, &result);
    if (ret != 0) {
        printk("Failed to resolve hostname %s: %d (errno: %d)\n",
               DASHIO_SERVER_URL, ret, errno);
        return -ENOENT;
    }

    memcpy(broker4, result->ai_addr, result->ai_addrlen);
    broker4->sin_port = htons(DASHIO_SERVER_PORT);

    /* Print resolved IP address */
    char ip_str[INET_ADDRSTRLEN];
    zsock_inet_ntop(AF_INET, &broker4->sin_addr, ip_str, sizeof(ip_str));
    printk("Resolved %s to %s:%d\n", DASHIO_SERVER_URL, ip_str, DASHIO_SERVER_PORT);

    zsock_freeaddrinfo(result);

    /* Set MQTT connection parameters */
    mqtt_client_init(&mqtt_cli);

    /* Set MQTT connection parameters */
    mqtt_cli.broker = &broker_addr;
    mqtt_cli.evt_cb = dashio_mqtt_event_handler;
    mqtt_cli.client_id.utf8 = (uint8_t *)client_id;
    mqtt_cli.client_id.size = strlen(client_id);
    mqtt_cli.password = (uint8_t *)password;
    //mqtt_cli.password_len = strlen(password);
    mqtt_cli.user_name = (uint8_t *)username;
    //mqtt_cli.user_name_len = strlen(username);
    mqtt_cli.protocol_version = MQTT_VERSION_5_0;

    /* Set keep alive */
    mqtt_cli.keepalive = MQTT_KEEPALIVE;

    /* Setup buffers */
    mqtt_cli.rx_buf = rx_buffer;
    mqtt_cli.rx_buf_size = sizeof(rx_buffer);
    mqtt_cli.tx_buf = tx_buffer;
    mqtt_cli.tx_buf_size = sizeof(tx_buffer);

    /* Setup TLS */
    mqtt_cli.transport.type = MQTT_TRANSPORT_SECURE;

    struct mqtt_sec_config *tls_config = &mqtt_cli.transport.tls.config;

    /* Try without peer verification first to test connection */
    printk("NOTE: TLS peer verification set to OPTIONAL for testing\n");
    tls_config->peer_verify = TLS_PEER_VERIFY_OPTIONAL;
    tls_config->cipher_list = NULL;
    tls_config->sec_tag_list = (sec_tag_t[]){TLS_SEC_TAG};
    tls_config->sec_tag_count = 1;
    tls_config->hostname = DASHIO_SERVER_URL;
    tls_config->session_cache = TLS_SESSION_CACHE_DISABLED;

    /* Clean session for MQTT v5 */
    mqtt_cli.clean_session = 1;

    printk("MQTT client configured successfully\n");
    return 0;
}

/* Connect to MQTT broker */
static int dashio_mqtt_connect(void)
{
    int ret;

    printk("=== MQTT Connection Attempt ===\n");
    printk("  Protocol: MQTT v5.0\n");
    printk("  Transport: TLS (port %d)\n", DASHIO_SERVER_PORT);
    printk("  Server: %s\n", DASHIO_SERVER_URL);
    printk("  Client ID: %s\n", client_id);
    printk("  Username: %s\n", (char *)mqtt_cli.user_name);
    printk("  Keep-alive: %d seconds\n", mqtt_cli.keepalive);
    printk("  TLS Sec Tag: %d\n", TLS_SEC_TAG);
    printk("Calling mqtt_connect()...\n");

    ret = mqtt_connect(&mqtt_cli);

    printk("mqtt_connect() returned: %d\n", ret);

    if (ret != 0) {
        printk("ERROR: mqtt_connect() failed!\n");
        printk("  Return code: %d\n", ret);
        printk("  errno: %d\n", errno);
        printk("  strerror: %s\n", strerror(errno));

        /* Check if socket was created */
        if (mqtt_cli.transport.tcp.sock < 0) {
            printk("  Socket was NOT created (fd=%d)\n", mqtt_cli.transport.tcp.sock);
        } else {
            printk("  Socket WAS created (fd=%d)\n", mqtt_cli.transport.tcp.sock);
        }

        return ret;
    }

    /* Setup poll descriptor */
    mqtt_poll_fd.fd = mqtt_cli.transport.tcp.sock;
    mqtt_poll_fd.events = ZSOCK_POLLIN;

    printk("SUCCESS: MQTT connection initiated, socket fd=%d\n", mqtt_cli.transport.tcp.sock);
    printk("Waiting for CONNACK from broker...\n");
    return 0;
}


/* MQTT receive thread */
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    int ret;
    k_timeout_t poll_timeout = K_MSEC(MQTT_KEEPALIVE * 1000 / 2); // Half keepalive for ping

    printk("MQTT RX thread started\n");

    while (1) {
        if (!mqtt_connected) {
            k_msleep(1000);
            continue;
        }

        /* Poll for MQTT events */
        ret = zsock_poll(&mqtt_poll_fd, 1, k_ticks_to_ms_floor32(poll_timeout.ticks));

        if (ret < 0) {
            printk("Poll error: %d\n", errno);
            k_msleep(1000);
            continue;
        }

        if (ret == 0) {
            /* Timeout - send ping */
            ret = mqtt_ping(&mqtt_cli);
            if (ret != 0) {
                printk("Failed to send MQTT ping: %d\n", ret);
                mqtt_connected = false;
            }
            continue;
        }

        /* Process MQTT input */
        ret = mqtt_input(&mqtt_cli);
        if (ret != 0) {
            printk("MQTT input error: %d\n", ret);
            mqtt_connected = false;
        }

        /* Send any pending output */
        ret = mqtt_live(&mqtt_cli);
        if (ret != 0 && ret != -EAGAIN) {
            printk("MQTT live error: %d\n", ret);
            mqtt_connected = false;
        }
    }
}

/* Subscribe to MQTT topic */
int dashio_mqtt_subscribe_topic(const char *topic)
{
    struct mqtt_topic subscribe_topic = {
        .topic = {
            .utf8 = (uint8_t *)topic,
            .size = strlen(topic)
        },
        .qos = MQTT_QOS_1_AT_LEAST_ONCE
    };

    const struct mqtt_subscription_list subscription_list = {
        .list = &subscribe_topic,
        .list_count = 1,
        .message_id = sys_rand32_get()
    };

    return mqtt_subscribe(&mqtt_cli, &subscription_list);
}

/* Send MQTT message using the library's function */
static int dashio_mqtt_send(const char *topic, const char *payload, uint16_t payload_len, uint8_t qos)
{
    struct mqtt_publish_param param;

    param.message.topic.qos = qos;
    param.message.topic.topic.utf8 = (uint8_t *)topic;
    param.message.topic.topic.size = strlen(topic);
    param.message.payload.data = (uint8_t *)payload;
    param.message.payload.len = payload_len;
    param.message_id = sys_rand32_get();
    param.dup_flag = 0U;
    param.retain_flag = 0U;

    return mqtt_publish(&mqtt_cli, &param);
}

int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len) {

    int err;
    const char *remaining = mqtt_message;
    size_t remaining_len = mqtt_message_len;
    int messages_processed = 0;

    // Set connection info
    err = dashio_conn_mqtt_init(&mqtt_parser.dashio_connection);

    while (remaining_len > 0) {
        // Process fragment, get pointer to remaining data
        const char *next = dashio_message_append_fragment(&mqtt_parser, remaining, remaining_len);

        if (mqtt_parser.error_state != 0) {
            // Error occurred
            printk("Error processing fragment: %d", mqtt_parser.error_state);
            return -mqtt_parser.error_state;
        }

        if (next != NULL) {
            // Message completed
            messages_processed++;

            // Get the completed message structure
            const dashio_rx_msg_t* completed_msg = dashio_get_completed_rx_msg(&mqtt_parser);

            if (completed_msg && completed_msg->control_type != DASHIO_CONTROL_INVALID) {
                // Send the structured message to DCM
                err = send_rx_msg_to_dcm(completed_msg);
                if (err) {
                    printk("Failed to send message to DCM: %d\n", err);
                }
            }

            // Calculate how many bytes were consumed
            size_t consumed = next - remaining;

            // Reset for next message
            dashio_rx_message_reset(&mqtt_parser);
            dashio_conn_mqtt_init(&mqtt_parser.dashio_connection);

            // Continue with remaining fragment
            remaining = next;
            remaining_len -= consumed;
        } else {
            // Fragment completely processed, but message incomplete
            // Wait for more data
            break;
        }
    }
    return messages_processed;
}

int mqtt_send_message_chunk(const char *mqtt_topic, const char *chunk, uint16_t chunk_len) {
    int err;
    int retry_count = 0;
    const int max_retries = 5;

    if (!mqtt_connected) {
        return -ENOTCONN;
    }

    do {
        err = dashio_mqtt_send(mqtt_topic, chunk, chunk_len, MQTT_QOS_1_AT_LEAST_ONCE);

        if (err < 0) {
            if (err == -EAGAIN || err == -EWOULDBLOCK) {
                retry_count++;
                if (retry_count < max_retries) {
                    printk("MQTT buffers full, retry %d/%d\n", retry_count, max_retries);
                    k_msleep(100 * retry_count);
                } else {
                    printk("Failed to send chunk after %d retries\n", max_retries);
                    return err;
                }
            } else {
                printk("Failed to send MQTT, err: %d\n", err);
                return err;
            }
        }
    } while (err < 0 && (err == -EAGAIN || err == -EWOULDBLOCK) && retry_count < max_retries);

    return 0;
}

int mqtt_send_chunky_message(const char *mqtt_topic, const char* message, uint16_t message_length) {
    if (message == NULL || message_length == 0) {
        return -EINVAL;
    }
    int ret;

    if (message_length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) {
        // Single message
        ret = mqtt_send_message_chunk(mqtt_topic, message, message_length);
        if (ret != 0) {
            printk("Failed to send MQTT err: %d\n", ret);
            return ret;
        }
        printk("--> MQTT Sent Length: %d to topic %s\n", message_length, mqtt_topic);
        return 0;
    } else {
        // Multiple chunks - send directly from original buffer
        int start = 0;
        int chunk_num = 0;

        while (start < message_length) {
            int chunk_size = (message_length - start > CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) ?
                           CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH : (message_length - start);

            ret = mqtt_send_message_chunk(mqtt_topic, message + start, chunk_size);
            if (ret != 0) {
                printk("Failed to send MQTT chunk num: %d, err: %d\n", chunk_num, ret);
                return ret;
            }

            start += chunk_size;
            chunk_num++;
        }
    }
    printk("--> MQTT Sent Length: %d bytes to topic %s\n", message_length, mqtt_topic);
    return 0;
}

/* MQTT outbound message subscriber */
static void dashio_mqtt_outbound_subscriber(const struct zbus_channel *chan)
{
    dashio_tx_message_t *tx_msg;
    int ret;

    /* Get the message from the channel */
    ret = zbus_chan_read(chan, &tx_msg, K_MSEC(100));
    if (ret != 0) {
        printk("zbus read failed: %d\n", ret);
        return;
    }

    /* Check if this message is for MQTT connections using target_mask */
    uint32_t mqtt_mask = (1 << DASHIO_MQTT_CONN);
    if (!(tx_msg->target_mask & mqtt_mask)) {
        return; /* Not for MQTT */
    }

    char *mqtt_topic = tx_msg->dashio_to_connection.connection_id.mqtt_topic;
    /* Send the message via MQTT */
    ret = mqtt_send_chunky_message(mqtt_topic, tx_msg->message, tx_msg->message_length);
    if (ret != 0) {
        printk("Failed to send MQTT message err: %d\n", ret);
    }

    dashio_send_complete(DASHIO_MQTT_CONN);
}

/* Dedicated ZBus subscriber thread - handles ONLY outbound messages */
void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    const struct zbus_channel *chan;
    int ret;

    printk("MQTT ZBus thread started\n");
    /* Handle ONLY outbound zbus messages */
    while (1) {
        // Wait for outbound zbus messages (blocking, no timeout)
        ret = zbus_sub_wait(&mqtt_outbound_sub, &chan, K_FOREVER);
        if (ret == 0) {
            dashio_mqtt_outbound_subscriber(chan);
        } else {
            // Small delay to prevent tight loop on persistent errors
            k_msleep(100);
        }
    }
}

void mqtt_task_cleanup(void) {
    // Disconnect MQTT client
    if (mqtt_connected) {
        mqtt_disconnect(&mqtt_cli, NULL);
        mqtt_connected = false;
    }

    // Abort threads
    if (mqtt_rx_tid) {
        k_thread_abort(mqtt_rx_tid);
        mqtt_rx_tid = 0;
    }
    if (mqtt_tx_zbus_tid) {
        k_thread_abort(mqtt_tx_zbus_tid);
        mqtt_tx_zbus_tid = 0;
    }
}

bool mqtt_conn_init(const char *device_id, const char *username, const char *password) {

    if (!device_id || !username || !password) {
        printk("MQTT device_id, username and password required\n");
        return false;
    }

    int ret = dashio_rx_message_init(&mqtt_parser);
    if (ret < 0) {
        printk("Failed to initialize MQTT parser: %d", ret);
        return false;
    }

    /* Give DNS resolver time to initialize */
    printk("Waiting for network to stabilize...\n");
    k_sleep(K_SECONDS(2));

    /* Create subscription topic: username/device_id/control */
    ret = snprintf(subscription_topic, sizeof(subscription_topic),
                   "%s/%s/control", username, device_id);
    if (ret >= sizeof(subscription_topic)) {
        printk("Subscription topic too long\n");
        return false;
    }
    printk("MQTT subscription topic: %s\n", subscription_topic);

    /* Setup TLS credentials */
    ret = dashio_mqtt_setup_tls_credentials();
    if (ret != 0) {
        printk("Failed to setup TLS credentials: %d\n", ret);
        return false;
    }

    /* Initialize MQTT client structure */
    mqtt_client_init(&mqtt_cli);

    /* Configure MQTT client parameters */
    ret = dashio_mqtt_client_configure(username, password);
    if (ret != 0) {
        printk("Failed to configure MQTT client: %d\n", ret);
        return false;
    }

    /* Connect to broker */
    ret = dashio_mqtt_connect();
    if (ret != 0) {
        printk("Failed to connect to MQTT broker: %d\n", ret);
        return false;
    }

    /* Create RX thread */
    mqtt_rx_tid = k_thread_create(
        &mqtt_rx_thread_data,
        mqtt_rx_stack_area,
        K_THREAD_STACK_SIZEOF(mqtt_rx_stack_area),
        dashio_mqtt_rx_thread_function,
        NULL, NULL, NULL,
        MQTT_CONN_PRIORITY,
        0,
        K_NO_WAIT
    );
    k_thread_name_set(mqtt_rx_tid, "DashIO MQTT RX");

    /* Create ZBus subscriber thread */
    mqtt_tx_zbus_tid = k_thread_create(
        &mqtt_zbus_thread_data,
        mqtt_zbus_stack_area,
        K_THREAD_STACK_SIZEOF(mqtt_zbus_stack_area),
        dashio_mqtt_tx_zbus_thread_function,
        NULL, NULL, NULL,
        MQTT_CONN_PRIORITY - 1, // Higher priority for outbound messages
        0,
        K_NO_WAIT
    );
    k_thread_name_set(mqtt_tx_zbus_tid, "DashIO MQTT ZBus");

    printk("MQTT connection init successful\n");
    return true;
}