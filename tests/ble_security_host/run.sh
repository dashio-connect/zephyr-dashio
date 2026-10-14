#!/bin/bash
# Check the BLE security protocol (src/ble/dashio_ble_security.c) against the test vectors in
# the BLE security specification, and the S2 key store (src/ble/dashio_ble_keys.c), on the host, with
# the address and undefined behaviour sanitizers.
#
# Needs a C compiler and a PSA Crypto library. The targets use TF-PSA-Crypto, but the PSA API is
# the same in Mbed TLS 3.6, whose release tarball builds without generated files. Set MBEDTLS_DIR
# to an Mbed TLS 3.6 source tree, or the script downloads 3.6.4 once into build/ and checks it.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
BUILD=$HERE/build
CC=${CC:-cc}
MBEDTLS_VERSION=3.6.4
MBEDTLS_SHA256=ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110
mkdir -p "$BUILD"

if [ -z "${MBEDTLS_DIR:-}" ]; then
	MBEDTLS_DIR=$BUILD/mbedtls-$MBEDTLS_VERSION
	if [ ! -d "$MBEDTLS_DIR" ]; then
		TAR=$BUILD/mbedtls-$MBEDTLS_VERSION.tar.bz2
		curl -sSLf -o "$TAR" "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2"
		echo "$MBEDTLS_SHA256  $TAR" | shasum -a 256 -c - >/dev/null
		tar xjf "$TAR" -C "$BUILD"
		rm "$TAR"
	fi
fi
if [ ! -f "$MBEDTLS_DIR/include/psa/crypto.h" ]; then
	echo "No PSA Crypto headers in $MBEDTLS_DIR" >&2
	exit 1
fi

LIB=$BUILD/libmbedcrypto.a
if [ ! -f "$LIB" ]; then
	echo "Building Mbed TLS from $MBEDTLS_DIR ..."
	mkdir -p "$BUILD/obj"
	for f in "$MBEDTLS_DIR"/library/*.c; do
		$CC -O1 -w -c -I"$MBEDTLS_DIR/include" -I"$MBEDTLS_DIR/library" "$f" \
			-o "$BUILD/obj/$(basename "$f" .c).o" &
		while [ "$(jobs -r | wc -l)" -ge 8 ]; do sleep 0.1; done
	done
	wait
	ar rcs "$LIB" "$BUILD"/obj/*.o
fi

CFLAGS="-Wall -Wextra -fsanitize=address,undefined -DCONFIG_DASHIO_BLE_LOG_LEVEL=0"
INC="-I$HERE/shim -I$MBEDTLS_DIR/include -I$REPO/include"

$CC $CFLAGS -DDASH_SEC_TESTING $INC "$REPO/src/ble/dashio_ble_security.c" \
	"$HERE/test_ble_security.c" "$LIB" -o "$BUILD/test_ble_security"
"$BUILD/test_ble_security" | tail -1

$CC $CFLAGS -DCONFIG_DASHIO_BLE_SECURITY_KEY_ROTATION_DAYS=3 $INC "$HERE/test_ble_keys.c" "$LIB" \
	-o "$BUILD/test_ble_keys"
"$BUILD/test_ble_keys" | tail -1
