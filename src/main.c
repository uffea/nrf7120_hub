/*
 * Copyright 2025-2026 NXP
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/openthread.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net/wifi_credentials.h>
#include <net/wifi_ready.h>
#include <openthread/dataset.h>

#if defined(CONFIG_NRF71_SR_COEX_DRIVER)
#include <drivers/nrf71_sr_coex/nrf71_sr_coex_sr.h>
#endif

#ifdef CONFIG_OTBR_WEB_SERVER
#include "web_server/web_server.h"
#endif

LOG_MODULE_REGISTER(border_router_main, CONFIG_OTBR_LOG_LEVEL);

static K_SEM_DEFINE(wifi_ready_sem, 0, 1);

static void wifi_ready_cb(bool wifi_ready)
{
	if (wifi_ready) {
		k_sem_give(&wifi_ready_sem);
	}
}

/*
 * With a Wi-Fi backbone the BR code does not bring the Thread interface up,
 * so resume a previously stored Thread network here. Without a stored dataset,
 * form or join one from the shell.
 */
static void thread_resume(void)
{
	bool commissioned;

	openthread_mutex_lock();
	commissioned = otDatasetIsCommissioned(openthread_get_default_instance());
	openthread_mutex_unlock();

	if (!commissioned) {
		LOG_INF("No Thread dataset stored, configure one using the 'ot' shell");
		return;
	}

	LOG_INF("Stored Thread dataset found, starting Thread network");
	if (openthread_run() != 0) {
		LOG_ERR("Failed to start Thread network");
	}
}

/*
 * Connect the backbone to stored Wi-Fi credentials, if any. Border Router
 * services start automatically when the Wi-Fi interface comes up.
 */
static void wifi_backbone_connect(struct net_if *wifi_iface)
{
	int ret;

	if (wifi_credentials_is_empty()) {
		LOG_INF("No Wi-Fi credentials stored, add with 'wifi cred add' and "
			"connect with 'wifi cred auto_connect'");
		return;
	}

	ret = net_mgmt(NET_REQUEST_WIFI_CONNECT_STORED, wifi_iface, NULL, 0);
	if (ret) {
		LOG_ERR("Wi-Fi connect request failed (%d)", ret);
	} else {
		LOG_INF("Connecting Wi-Fi backbone to stored network");
	}
}

/*
 * Enable Wi-Fi / 802.15.4 coexistence: the COEXC manager is configured by the
 * nRF71 coex driver when the Wi-Fi interface comes up; reporting the SR radio
 * as powered up enables coexistence requests from the 802.15.4 radio (MPSL CX).
 */
static void coex_enable(void)
{
#if defined(CONFIG_NRF71_SR_COEX_DRIVER)
	int ret;

	for (int i = 0; i < 10; i++) {
		ret = nrf71_sr_coex_sr_power_notify(NRF71_SR_COEX_SR_POWERED_UP_READY);
		if (ret != -EBUSY) {
			break;
		}
		k_msleep(100);
	}

	if (ret) {
		LOG_ERR("Wi-Fi/802.15.4 coexistence enable failed (%d)", ret);
	} else {
		LOG_INF("Wi-Fi/802.15.4 coexistence enabled");
	}
#endif
}

int main(void)
{
	struct net_if *wifi_iface = net_if_get_first_wifi();
	wifi_ready_callback_t cb = {
		.wifi_ready_cb = wifi_ready_cb,
	};

#ifdef CONFIG_OTBR_WEB_SERVER
	/* Setup web server */
	LOG_INF("Zephyr OTBR Web Server setup ...");
	web_server_setup();
#endif

	if (wifi_iface == NULL || register_wifi_ready_callback(cb, wifi_iface) != 0) {
		LOG_ERR("Wi-Fi interface not available");
	} else {
		k_sem_take(&wifi_ready_sem, K_FOREVER);
		LOG_INF("Wi-Fi ready");
		coex_enable();
		wifi_backbone_connect(wifi_iface);
	}

	thread_resume();

	return 0;
}
