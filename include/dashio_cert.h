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
 * in PASSWORD moves to PENDING; one in PENDING or CERT stays there, with the new certificate.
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

#ifdef __cplusplus
}
#endif
