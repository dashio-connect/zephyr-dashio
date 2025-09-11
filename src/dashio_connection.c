#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <dashio_internals.h>

/**
 * @brief Copy dashio_connection
 * @param conn Pointer to connection structure to initialize
 * @param socket_fd TCP socket file descriptor
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
  int dashio_conn_copy(const dashio_connection_t *from_conn, dashio_connection_t *to_conn)
{
    if ((from_conn == NULL) || (to_conn == NULL)){
        return DASHIO_INVALID_PARAM;
    }
    to_conn->connection = from_conn->connection;
    switch (from_conn->connection)
    {
        case DASHIO_TCP_CONN:
            to_conn->connection_id.tcp_socket_fd = from_conn->connection_id.tcp_socket_fd;
            break;
        case DASHIO_BLE_PERIPHERAL_CONN:
            to_conn->connection_id.ble_connection_handle = from_conn->connection_id.ble_connection_handle;
            break;
        case DASHIO_BLE_CENTRAL_CONN:
            to_conn->connection_id.ble_connection_handle = from_conn->connection_id.ble_connection_handle;
            break;
        case DASHIO_MQTT_CONN:
            to_conn->connection_id.mqtt_client_id = from_conn->connection_id.mqtt_client_id;
            break;
        case DASHIO_SERIAL_CONN:
            to_conn->connection_id.generic_id = from_conn->connection_id.generic_id;
            break;
        case DASHIO_QUEUE_CONN:
            to_conn->connection_id.generic_id = from_conn->connection_id.generic_id;
            break;
        case DASHIO_ALL_CONN:
            to_conn->connection_id.generic_id = from_conn->connection_id.generic_id;
            break;
    }
    return DASHIO_OK;
}

/**
 * @brief Initialize a TCP connection structure
 * @param conn Pointer to connection structure to initialize
 * @param socket_fd TCP socket file descriptor
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
  int dashio_conn_tcp_init(dashio_connection_t *conn, int socket_fd)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_TCP_CONN;
    conn->connection_id.tcp_socket_fd = socket_fd;
    return DASHIO_OK;
}

/**
 * @brief Initialize a BLE peripheral connection structure
 * @param conn Pointer to connection structure to initialize
 * @param handle BLE connection handle
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_ble_peripheral_init(dashio_connection_t *conn, uint16_t handle)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_BLE_PERIPHERAL_CONN;
    conn->connection_id.ble_connection_handle = handle;
    return DASHIO_OK;
}

/**
 * @brief Initialize a BLE central connection structure
 * @param conn Pointer to connection structure to initialize
 * @param handle BLE connection handle
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
  int dashio_conn_ble_central_init(dashio_connection_t *conn, uint16_t handle)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_BLE_CENTRAL_CONN;
    conn->connection_id.ble_connection_handle = handle;
    return DASHIO_OK;
}

/**
 * @brief Initialize an MQTT connection structure
 * @param conn Pointer to connection structure to initialize
 * @param client_id MQTT client identifier
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
  int dashio_conn_mqtt_init(dashio_connection_t *conn, uint32_t client_id)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_MQTT_CONN;
    conn->connection_id.mqtt_client_id = client_id;
    return DASHIO_OK;
}

/**
 * @brief Initialize a serial connection structure
 * @param conn Pointer to connection structure to initialize
 * @param port Serial port number
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
  int dashio_conn_serial_init(dashio_connection_t *conn, uint8_t port)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_SERIAL_CONN;
    conn->connection_id.serial_port = port;
    return DASHIO_OK;
}

/**
 * @brief Initialize a queue connection structure
 * @param conn Pointer to connection structure to initialize
 * @param queue_id Queue identifier
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_queue_init(dashio_connection_t *conn, uint32_t queue_id)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_QUEUE_CONN;
    conn->connection_id.generic_id = queue_id;
    return DASHIO_OK;
}

/**
 * @brief Initialize an "all connections" structure
 * @param conn Pointer to connection structure to initialize
 * @return DASHIO_OK on success, DASHIO_INVALID_PARAM if conn is NULL
 */
int dashio_conn_all_init(dashio_connection_t *conn)
{
    if (conn == NULL) {
        return DASHIO_INVALID_PARAM;
    }

    conn->connection = DASHIO_ALL_CONN;
    conn->connection_id.generic_id = 0;
    return DASHIO_OK;
}

/* Connection type checker functions */

/**
 * @brief Check if connection is TCP type
 * @param conn Pointer to connection structure
 * @return true if TCP connection, false otherwise
 */
bool dashio_conn_is_tcp(const dashio_connection_t *conn)
{
    return (conn != NULL) && (conn->connection == DASHIO_TCP_CONN);
}

/**
 * @brief Check if connection is BLE type (peripheral or central)
 * @param conn Pointer to connection structure
 * @return true if BLE connection, false otherwise
 */
bool dashio_conn_is_ble(const dashio_connection_t *conn)
{
    return (conn != NULL) &&
           ((conn->connection == DASHIO_BLE_PERIPHERAL_CONN) ||
            (conn->connection == DASHIO_BLE_CENTRAL_CONN));
}

/**
 * @brief Check if connection is MQTT type
 * @param conn Pointer to connection structure
 * @return true if MQTT connection, false otherwise
 */
  bool dashio_conn_is_mqtt(const dashio_connection_t *conn)
{
    return (conn != NULL) && (conn->connection == DASHIO_MQTT_CONN);
}

/**
 * @brief Check if connection is serial type
 * @param conn Pointer to connection structure
 * @return true if serial connection, false otherwise
 */
  bool dashio_conn_is_serial(const dashio_connection_t *conn)
{
    return (conn != NULL) && (conn->connection == DASHIO_SERIAL_CONN);
}

/**
 * @brief Check if connection is queue type
 * @param conn Pointer to connection structure
 * @return true if queue connection, false otherwise
 */
  bool dashio_conn_is_queue(const dashio_connection_t *conn)
{
    return (conn != NULL) && (conn->connection == DASHIO_QUEUE_CONN);
}

/**
 * @brief Check if connection is "all connections" type
 * @param conn Pointer to connection structure
 * @return true if all connection, false otherwise
 */
  bool dashio_conn_is_all(const dashio_connection_t *conn)
{
    return (conn != NULL) && (conn->connection == DASHIO_ALL_CONN);
}

/* Connection ID getter functions with error handling */

/**
 * @brief Get TCP socket file descriptor
 * @param conn Pointer to connection structure
 * @param socket_fd Pointer to store the socket FD
 * @return DASHIO_OK on success, negative error code on failure
 */
  int dashio_conn_get_tcp_fd(const dashio_connection_t *conn, int *socket_fd)
{
    if ((conn == NULL) || (socket_fd == NULL)) {
        return DASHIO_INVALID_PARAM;
    }

    if (!dashio_conn_is_tcp(conn)) {
        return DASHIO_INVALID_CONN_TYPE;
    }

    *socket_fd = conn->connection_id.tcp_socket_fd;
    return DASHIO_OK;
}

/**
 * @brief Get BLE connection handle
 * @param conn Pointer to connection structure
 * @param handle Pointer to store the BLE handle
 * @return DASHIO_OK on success, negative error code on failure
 */
int dashio_conn_get_ble_handle(const dashio_connection_t *conn, uint16_t *handle)
{
    if ((conn == NULL) || (handle == NULL)) {
        return DASHIO_INVALID_PARAM;
    }

    if (!dashio_conn_is_ble(conn)) {
        return DASHIO_INVALID_CONN_TYPE;
    }

    *handle = conn->connection_id.ble_connection_handle;
    return DASHIO_OK;
}

/**
 * @brief Get MQTT client ID
 * @param conn Pointer to connection structure
 * @param client_id Pointer to store the client ID
 * @return DASHIO_OK on success, negative error code on failure
 */
  int dashio_conn_get_mqtt_id(const dashio_connection_t *conn, uint32_t *client_id)
{
    if ((conn == NULL) || (client_id == NULL)) {
        return DASHIO_INVALID_PARAM;
    }

    if (!dashio_conn_is_mqtt(conn)) {
        return DASHIO_INVALID_CONN_TYPE;
    }

    *client_id = conn->connection_id.mqtt_client_id;
    return DASHIO_OK;
}

/**
 * @brief Get serial port number
 * @param conn Pointer to connection structure
 * @param port Pointer to store the port number
 * @return DASHIO_OK on success, negative error code on failure
 */
  int dashio_conn_get_serial_port(const dashio_connection_t *conn, uint8_t *port)
{
    if ((conn == NULL) || (port == NULL)) {
        return DASHIO_INVALID_PARAM;
    }

    if (!dashio_conn_is_serial(conn)) {
        return DASHIO_INVALID_CONN_TYPE;
    }

    *port = conn->connection_id.serial_port;
    return DASHIO_OK;
}

/**
 * @brief Get generic connection ID
 * @param conn Pointer to connection structure
 * @param generic_id Pointer to store the generic ID
 * @return DASHIO_OK on success, negative error code on failure
 */
  int dashio_conn_get_generic_id(const dashio_connection_t *conn, uint32_t *generic_id)
{
    if ((conn == NULL) || (generic_id == NULL)) {
        return DASHIO_INVALID_PARAM;
    }

    *generic_id = conn->connection_id.generic_id;
    return DASHIO_OK;
}

/**
 * @brief Get connection type as string (for logging/debugging)
 * @param conn_type Connection type enum value
 * @return String representation of connection type
 */
  const char *dashio_conn_type_to_str(dashio_connection_type conn_type)
{
    switch (conn_type) {
    case DASHIO_TCP_CONN:
        return "TCP";
    case DASHIO_BLE_PERIPHERAL_CONN:
        return "BLE_PERIPHERAL";
    case DASHIO_BLE_CENTRAL_CONN:
        return "BLE_CENTRAL";
    case DASHIO_MQTT_CONN:
        return "MQTT";
    case DASHIO_SERIAL_CONN:
        return "SERIAL";
    case DASHIO_QUEUE_CONN:
        return "QUEUE";
    case DASHIO_ALL_CONN:
        return "ALL";
    default:
        return "UNKNOWN";
    }
}
