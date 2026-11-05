# Certificate module tests

`src/cert/dashio_cert.c` on `native_sim`, against real PSA storage and Mbed TLS: the device's key,
its signing request, and checking and keeping the certificates a test CA issues for it. Run from a
Zephyr workspace (Linux):

    west twister -T <zephyr-dashio>/tests/cert -p native_sim/native/64 --inline-logs

The log has one request as the CRT messages carry it (base64 DER, `CSR <base64>`). To check it
with openssl:

    grep -o 'CSR .*' <log> | head -1 | cut -c5- | base64 -d | openssl req -inform der -noout -verify -subject
