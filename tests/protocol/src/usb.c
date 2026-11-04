/*
 * Copyright (c) 2026 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * USB for boards whose UARTs are USB CDC ACM ports: registers every port in the devicetree (the
 * console and the Dash protocol), which Zephyr's CDC_ACM_SERIAL_INITIALIZE_AT_BOOT doesn't (it
 * registers only the first).
 */

#include <zephyr/init.h>
#include <zephyr/usb/usbd.h>

USBD_DEVICE_DEFINE(proto_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), 0x2fe3, 0x0001);
USBD_DESC_LANG_DEFINE(proto_lang);
USBD_DESC_MANUFACTURER_DEFINE(proto_mfr, "DashIO");
USBD_DESC_PRODUCT_DEFINE(proto_product, "DashIO protocol test");
USBD_DESC_CONFIG_DEFINE(proto_fs_desc, "FS Configuration");
USBD_DESC_CONFIG_DEFINE(proto_hs_desc, "HS Configuration");
USBD_CONFIGURATION_DEFINE(proto_fs_cfg, 0, 125, &proto_fs_desc);
USBD_CONFIGURATION_DEFINE(proto_hs_cfg, 0, 125, &proto_hs_desc);

static int add_configuration(enum usbd_speed speed)
{
	int err = usbd_add_configuration(&proto_usbd, speed,
					 speed == USBD_SPEED_HS ? &proto_hs_cfg : &proto_fs_cfg);

	if (err == 0) {
		err = usbd_register_all_classes(&proto_usbd, speed, 1, NULL);
	}
	if (err == 0) {
		/* Interface association descriptors, for more than one CDC ACM port */
		err = usbd_device_set_code_triple(&proto_usbd, speed, USB_BCC_MISCELLANEOUS, 0x02,
						  0x01);
	}
	return err;
}

static int proto_usb_init(void)
{
	int err = usbd_add_descriptor(&proto_usbd, &proto_lang);

	err = err ?: usbd_add_descriptor(&proto_usbd, &proto_mfr);
	err = err ?: usbd_add_descriptor(&proto_usbd, &proto_product);
	if (err == 0 && USBD_SUPPORTS_HIGH_SPEED &&
	    usbd_caps_speed(&proto_usbd) == USBD_SPEED_HS) {
		err = add_configuration(USBD_SPEED_HS);
	}
	err = err ?: add_configuration(USBD_SPEED_FS);
	err = err ?: usbd_init(&proto_usbd);
	err = err ?: usbd_enable(&proto_usbd);
	return err;
}
SYS_INIT(proto_usb_init, POST_KERNEL, 99);
