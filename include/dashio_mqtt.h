// dashio_mqtt.h
#ifndef DASHIO_MQTT_H
#define DASHIO_MQTT_H

#ifdef CONFIG_DASHIO_MQTT

#include <zephyr/kernel.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/tls_credentials.h>

typedef enum {
    DASHIO_MQTT_DISCONNECTED,
    DASHIO_MQTT_CONNECTING,
    DASHIO_MQTT_CONNECTED,
    DASHIO_MQTT_TLS_HANDSHAKE,
    DASHIO_MQTT_ERROR
} dashio_mqtt_status_t;

typedef enum {
    DASHIO_MQTT_EVT_CONNECTED,
    DASHIO_MQTT_EVT_DISCONNECTED,
    DASHIO_MQTT_EVT_MESSAGE_RECEIVED,
    DASHIO_MQTT_EVT_PUBLISH_ACK,
    DASHIO_MQTT_EVT_TLS_ERROR,
    DASHIO_MQTT_EVT_ERROR
} dashio_mqtt_event_type_t;

typedef struct {
    dashio_mqtt_event_type_t type;
    union {
        struct {
            const char *topic;
            const uint8_t *payload;
            size_t payload_len;
        } message;
        struct {
            int error_code;
            const char *description;
        } error;
    } data;
} dashio_mqtt_event_t;

typedef void (*dashio_mqtt_event_cb_t)(const dashio_mqtt_event_t *event);

typedef struct {
    const char *broker_hostname;
    uint16_t broker_port;
    const char *client_id;
    const char *username;
    const char *password;
    uint16_t keepalive;
    bool clean_session;
    struct {
        const char *topic;
        const char *message;
        uint8_t qos;
        bool retain;
    } will;
    /* TLS configuration - mandatory */
    struct {
        sec_tag_t ca_cert_tag;          /* CA certificate tag */
        sec_tag_t client_cert_tag;      /* Client certificate tag (optional) */
        sec_tag_t client_key_tag;       /* Client key tag (optional) */
        bool hostname_verify;           /* Verify server hostname */
        int peer_verify;                /* Peer verification level */
    } tls;
} dashio_mqtt_config_t;

/* Certificate management functions */
int dashio_mqtt_add_ca_certificate(sec_tag_t tag, const char *cert, size_t cert_len);
int dashio_mqtt_add_client_certificate(sec_tag_t cert_tag, const char *cert, size_t cert_len,
                                      sec_tag_t key_tag, const char *key, size_t key_len);
int dashio_mqtt_remove_certificates(sec_tag_t tag);

/* MQTT functions */
int dashio_mqtt_init(const dashio_mqtt_config_t *config, dashio_mqtt_event_cb_t callback);
int dashio_mqtt_connect(void);
int dashio_mqtt_disconnect(void);
int dashio_mqtt_publish(const char *topic, const void *payload, size_t payload_len,
                       uint8_t qos, bool retain);
int dashio_mqtt_subscribe(const char *topic, uint8_t qos);
int dashio_mqtt_unsubscribe(const char *topic);
dashio_mqtt_status_t dashio_mqtt_get_status(void);

/* Convenience functions using default configuration */
int dashio_mqtt_init_default(dashio_mqtt_event_cb_t callback);
int dashio_mqtt_publish_simple(const char *topic, const char *message);

#endif /* CONFIG_DASHIO_MQTT */

#endif /* DASHIO_MQTT_H */