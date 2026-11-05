/*
 * dashio_cert.h
 *
 * The device's own certificate for the Dash server (CONFIG_DASHIO_CERT): its key pair in PSA
 * storage, the signing request it sends to be signed, and the certificate it gets back, checked
 * and kept in settings. See dash_docs ClientCertificates/DashIO_Client_Certificates.md.
 * Copyright (c) DashIO Connect Ltd
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <psa/crypto.h>

#include <dashio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Which login the device uses (the spec's "device's states") */
enum dashio_cert_state {
	DASHIO_CERT_STATE_PASSWORD, // No certificate: the password on 8883
	DASHIO_CERT_STATE_PENDING,  // A certificate not yet used: 8885, else the password
	DASHIO_CERT_STATE_CERT,     // A certificate that has worked: 8885 only
};

/* The CRT error codes, sent in ERR messages and as lastError */
enum dashio_crt_err {
	DASHIO_CRT_NOT_SUPPORTED = 400,       // Can't do certificates, or not with that key type
	DASHIO_CRT_KEYGEN_ERR = 401,          // Couldn't make a key pair
	DASHIO_CRT_CSR_ERR = 402,             // Couldn't make the request
	DASHIO_CRT_INVALID = 403,             // Doesn't parse, isn't for our key, names another device
	DASHIO_CRT_STORE_ERR = 404,           // Couldn't store the key, certificate or CA
	DASHIO_CRT_REFUSED = 410,             // The server won't sign
	DASHIO_CRT_NOT_DUE = 411,             // A renewal before the certificate's last year
	DASHIO_CRT_RATE_LIMIT = 412,          // A request within a minute of the last
	DASHIO_CRT_SERVER_ERR = 413,          // The server couldn't sign it
	DASHIO_CRT_HANDSHAKE_REFUSED = 420,   // The broker refused the certificate
	DASHIO_CRT_EXPIRED = 421,             // Expired, by the device's clock
};

/* The only key type so far, as the CRT messages name it */
#define DASHIO_CERT_KEY_TYPE "EC-P256"

/* A certificate serial number in lowercase hex: up to 20 bytes */
#define DASHIO_CERT_SERIAL_LEN 41

struct dashio_cert_info {
	enum dashio_cert_state state;
	bool has_key;  // A key, for the certificate or a request
	bool has_cert; // A certificate (state PENDING or CERT)
	char serial[DASHIO_CERT_SERIAL_LEN];
	int64_t not_after; // Expiry, epoch seconds
	uint16_t last_error; // The last enum dashio_crt_err, 0 for none
};

/**
 * dashio_cert_init() - Load the stored state and certificate.
 * @device_id: the device ID the certificate names, as d-<device_id>
 *
 * Return: 0, or a negative errno if PSA crypto can't start.
 */
int dashio_cert_init(const char *device_id);

/**
 * dashio_cert_get_info() - The state, and the certificate's serial number and expiry.
 */
void dashio_cert_get_info(struct dashio_cert_info *info);

/**
 * dashio_cert_make_request() - A PKCS#10 request, DER, for CN d-<device id>.
 * @new_key: make a new key pair, even if there is one
 * @der: where to write it
 * @size: its size
 *
 * Makes a key pair first if there is none, or with @new_key. A new key is kept beside the
 * current one, which stays in use until a certificate for the new one is installed. Making a key
 * takes a moment: call it from a work queue, not a receive callback.
 *
 * Return: the request's length, or -DASHIO_CRT_KEYGEN_ERR or -DASHIO_CRT_CSR_ERR.
 */
int dashio_cert_make_request(bool new_key, uint8_t *der, size_t size);

/**
 * dashio_cert_install() - Check a certificate and keep it.
 * @crt: the certificate, DER
 * @crt_len: its length
 * @ca: the DashIO Server CA, DER, or NULL to keep the one in use
 * @ca_len: its length
 *
 * The certificate must parse, carry one of the device's keys, and name d-<device id>. A device
 * in PASSWORD moves to PENDING; one in PENDING or CERT stays there, with the new certificate. In
 * CERT it's a renewal: the certificate it replaces is kept until dashio_cert_confirm(), and
 * dashio_cert_rollback() goes back to it.
 *
 * Return: 0, or -DASHIO_CRT_INVALID or -DASHIO_CRT_STORE_ERR.
 */
int dashio_cert_install(const uint8_t *crt, size_t crt_len, const uint8_t *ca, size_t ca_len);

/**
 * dashio_cert_set_state() - Move to another state (PENDING to CERT on the first login).
 *
 * Return: 0, or a negative errno if it couldn't be saved.
 */
int dashio_cert_set_state(enum dashio_cert_state state);

/**
 * dashio_cert_set_last_error() - Keep the last error for REQUEST INFO and SVR_STATUS.
 * @code: an enum dashio_crt_err, or 0
 */
void dashio_cert_set_last_error(uint16_t code);

/**
 * dashio_cert_confirm() - The certificate has logged in: a renewal's predecessor, kept until now,
 * goes with its key.
 *
 * Return: true if there was one, i.e. a renewed certificate has just worked.
 */
bool dashio_cert_confirm(void);

/**
 * dashio_cert_rollback() - The broker refused a renewed certificate: go back to its predecessor.
 *
 * Return: 0, -ENOENT if there's none (the certificate isn't an untried renewal), or -EIO.
 */
int dashio_cert_rollback(void);

/* A renewed certificate is installed but hasn't logged in yet */
bool dashio_cert_renewal_untried(void);

/**
 * dashio_cert_crt() - The certificate, DER, for the TLS connection.
 * @len: set to its length
 *
 * Return: the certificate, or NULL in PASSWORD. It stays valid until the next install.
 */
const uint8_t *dashio_cert_crt(size_t *len);

/**
 * dashio_cert_ca() - The DashIO Server CA, DER: the one installed, or else the built-in one.
 * @len: set to its length
 */
const uint8_t *dashio_cert_ca(size_t *len);

/**
 * dashio_cert_key_id() - The PSA key the certificate is for, PSA_KEY_ID_NULL in PASSWORD.
 */
psa_key_id_t dashio_cert_key_id(void);

/* An exported P-256 key, SEC1 DER: about 121 bytes */
#define DASHIO_CERT_KEY_DER_MAX_LEN 160

/**
 * dashio_cert_export_key() - The certificate's private key, DER, for a TLS stack that can't sign
 * with a PSA key: Zephyr's before TLS_CREDENTIAL_PRIVATE_KEY_PSA, and the LTE modems'.
 * @der: where to write it
 * @size: its size, DASHIO_CERT_KEY_DER_MAX_LEN
 *
 * Return: its length, or a negative error (-ENOTSUP where the key can't be exported).
 */
int dashio_cert_export_key(uint8_t *der, size_t size);

/*
 * CRT messages (\t<id>\tDATA\tCRT\t<type>\t<JSON>\t<certificate>\n), in dashio_crt_msg.c. The
 * parser decodes one whole into this, in the message's payload block: a certificate and its CA
 * don't fit the strings a received message keeps.
 */
struct dashio_crt_msg {
	char action[8];    // REQUEST's action: INFO or CSR
	char key_type[12]; // REQUEST CSR's keyType, "" for the default
	bool new_key;      // REQUEST CSR's newKey
	uint16_t error;    // ERR's code; or DASHIO_CRT_INVALID if the certificate didn't decode
	size_t crt_len;    // UPDATE's or SVR_CRT's certificate
	size_t ca_len;     // Its caCert, 0 for none
	uint8_t crt[CONFIG_DASHIO_CERT_MAX_SIZE];
	uint8_t ca[CONFIG_DASHIO_CERT_MAX_SIZE];
};

/* The longest CRT message: a certificate and a CA, base64, and the rest */
#define DASHIO_BASE64_LEN(n)   (((n) + 2) / 3 * 4)
#define DASHIO_CRT_MSG_MAX_LEN (2 * DASHIO_BASE64_LEN(CONFIG_DASHIO_CERT_MAX_SIZE) + 256)

/**
 * dashio_crt_msg_decode() - Decode a CRT message's JSON and certificate into a payload block.
 * @data: the DATA message, whose data_message_type is set
 * @json: its JSON (decoded in place), or NULL
 * @base64: its certificate, or NULL
 *
 * Return: 0, or -ENOMEM if the block is in use (the message is dropped).
 */
int dashio_crt_msg_decode(dashio_data_msg_t *data, char *json, const char *base64);

/* Handle a CRT message, on the DCM */
void dashio_crt_message(dashio_rx_msg_t *msg);

/**
 * dashio_cert_send_server_request() - Send SVR_CSR to the Dash server, on the announce topic.
 * @renew: renewing over the certificate login
 * @new_key: for a new key (a retry uses the one the last request was for)
 *
 * Makes a key first if there is none. The server answers SVR_CRT or ERR on the control topic.
 *
 * Return: 0, or a negative error.
 */
int dashio_cert_send_server_request(bool renew, bool new_key);

/* Send SVR_STATUS to the Dash server: the certificate status, as REQUEST INFO's reply */
int dashio_cert_send_server_status(void);

#ifdef __cplusplus
}
#endif
