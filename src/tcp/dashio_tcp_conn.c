#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_tcp_conn.h>
#include <dashio_internals.h>


//Clean TCP usage example for Zephyr:
// Global or task-local parser
static dashio_rx_message_t tcp_parser;


K_THREAD_STACK_DEFINE(tcp_task_stack_area, TCP_CONN_STACK_SIZE);
struct k_thread tcp_task_thread_data;

ZBUS_SUBSCRIBER_DEFINE(tcp_outbound_sub, 4);

void tcp_thread_function(void *p1, void *p2, void *p3);

static k_tid_t tcp_task_tid = 0;

static uint16_t max_tcp_clients = CONFIG_DASHIO_TCP_MAX_CLIENTS;
static uint16_t max_message_length = CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH;


// return number of messages processed
int tcp_rx_msg(int tcp_socket_fd, const char* tcp_message, uint16_t tcp_message_len) {
    int err;
    const char *remaining = tcp_message;
    size_t remaining_len = tcp_message_len;
    int messages_processed = 0;

    while (remaining_len > 0) {
        // Process fragment, get pointer to remaining data
        const char *next = dashio_message_append_fragment(&tcp_parser, remaining, remaining_len);

        if (tcp_parser.error_state != 0) {
            // Error occurred
            printk("Error processing fragment: %d", tcp_parser.error_state);
            return -tcp_parser.error_state;
        }

        if (next != NULL) {
            // Message completed
            messages_processed++;

            // Get the completed message structure
            const dashio_rx_msg_t* completed_msg = dashio_get_completed_rx_msg(&tcp_parser);

            if (completed_msg && completed_msg->control_type != DASHIO_CONTROL_INVALID) {
                // Send the structured message to DCM
                printk("Received type: %d\n", completed_msg->control_type);
                err = send_rx_msg_to_dcm(completed_msg);
                if (err) {
                    printk("Failed to send message to DCM: %d\n", err);
                }
            }

            // Calculate how many bytes were consumed
            size_t consumed = next - remaining;

            // Reset for next message
            dashio_rx_message_reset(&tcp_parser);
            dashio_conn_tcp_peripheral_init(&tcp_parser.dashio_connection, tcp_socket_fd);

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

void tcp_task_cleanup(void) {
    dashio_rx_message_free(&tcp_parser);
}

bool tcp_conn_init(uint8_t max_num_clients) {

    max_tcp_clients = max_num_clients;

    int ret = dashio_rx_message_init(&tcp_parser);
    if (ret < 0) {
        printk("Failed to initialize TCP parser: %d", ret);
        return false;
    }

    tcp_task_tid = k_thread_create(
        &tcp_task_thread_data,
        tcp_task_stack_area,
        K_THREAD_STACK_SIZEOF(tcp_task_stack_area),
        tcp_thread_function,
        NULL,
        NULL,
        NULL,
        TCP_CONN_PRIORITY,
        0,
        K_NO_WAIT
    );
    k_thread_name_set(tcp_task_tid, "DashIO TCP Conn");
    printk("TCP connection init successful\n");
    return true;
}

int send_message_chunk(int tcp_socket_fd, const char *chunk, uint16_t chunk_len) {
    // ... chunking logic ...
    int err;
    int retry_count = 0;
    const int max_retries = 5;
    do {

        // tcp send to tcp_socket_fd here

        if (err == -EAGAIN) {
            retry_count++;
            if (retry_count < max_retries) {
                printk("TCP buffers full, retry %d/%d\n",
                        retry_count, max_retries);
                // Exponential backoff
                k_msleep(100 * retry_count);
            } else {
                printk("Failed to send chunk after %d retries\n", max_retries);
                return err;
            }
        } else if (err) {
            printk("Failed to send TCP, err: %d\n", err);
            return err;
        }
    } while (err == -EAGAIN && retry_count < max_retries);
    return 0;
}

int tcp_send_chunky_message(int tcp_socket_fd, const char* message, uint16_t message_length) {
    if (message == NULL || message_length == 0) {
        return -EINVAL;
    }


    int ret;
    if (message_length <= maxMessageLength) {
        // Single message
        ret =  send_message_chunk(handle, message, message_length);
        if (ret != 0) {
            printk("Failed to send TCP err: %d\n", ret);
            return ret;
        }
        printk("--> TCP Sent Length: %d bytes\n", message_length);
        //printk("--> TCP Sent: %s\n", message);
        return 0;
    } else {
        // Multiple chunks - send directly from original buffer
        int start = 0;
        int chunk_num = 0;

        while (start < message_length) {
            int chunk_size = (message_length - start > max_message_length) ?
                           max_message_length : (message_length - start);

            ret = send_message_chunk(tcp_socket_fd, message + start, chunk_size);
            if (ret != 0) {
                printk("Failed to send TCP chunk num: %d, err: %d", chunk_num, ret);
                return ret;
            }

            start += chunk_size;
            chunk_num++;
        }
    }
    printk("--> TCP Sent Length: %d bytes\n", message_length);
    return 0;
}

static void tcp_send_to_all(const char* message, uint16_t message_length){

}

/* TCP outbound message subscriber */
static void tcp_outbound_subscriber(const struct zbus_channel *chan)
{
    dashio_tx_message_t *tx_msg;
    int ret;

    /* Get the message from the channel */
    ret = zbus_chan_read(chan, &tx_msg, K_MSEC(100));
    if (ret != 0) {
        printk("zbus read failed");
        return;
    }
    /* Check if this message is for TCP connections using target_mask */
    uint32_t tcp_mask = DASHIO_TCP_CONN | DASHIO_ALL_CONN_BIT;
    if (!(tx_msg->target_mask & tcp_mask)) {
        printk("mask read failed");
        return; /* Not for TCP */
    }
    if (tx_msg->dashio_to_connection.connection == DASHIO_ALL_CONN){
        tcp_send_to_all(tx_msg->message, tx_msg->message_length);
    } else {
        /* Get the TCP connection handle */
        int tcp_socket_fd = tx_msg->dashio_to_connection.connection_id.tcp_socket_fd;
        /* Send the message via TCP (no locking needed for reading) */
        ret = tcp_send_chunky_message(tcp_socket_fd, tx_msg->message, tx_msg->message_length);
    }
    /* Signal completion for the appropriate connection type(s) */
    if (tx_msg->target_mask & DASHIO_TCP_CONN_BIT) {
        dashio_send_complete(DASHIO_TCP_CONN);
    }
}

/* TCP thread function - subscribes to ZBUS and processes outbound messages */
void tcp_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    int ret;
    const struct zbus_channel *chan;

    /* Main loop - wait for outbound messages */
    while (1) {
        /* Wait for outbound messages from connection manager */
        ret = zbus_sub_wait(&tcp_outbound_sub, &chan, K_FOREVER);
        if (ret == 0) {
            tcp_outbound_subscriber(chan);
        }
    }
}
