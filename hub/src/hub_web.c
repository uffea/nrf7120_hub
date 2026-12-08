/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Web UI of the nRF7120 Hub.
 *
 *   http://nRF7120-Hub.local/           single page UI (web/index.html)
 *   GET  /api/status                    hub status
 *   GET  /api/devices                   nodes of the hub's fabric and their state
 *   GET  /api/events?since=<seq>        recent events (button presses, ...)
 *   POST /api/command                   {"node":3,"endpoint":1,"command":"toggle"}
 *                                       command: on | off | toggle | level (+ "value":0-254)
 *   POST /api/node                      {"node":3,"action":"remove"}  forget an offline node
 *
 * The host name and the _http._tcp service are published with OpenThread's mDNS
 * (the Border Router's responder on the Wi-Fi interface), so that the hub does
 * not run a third mDNS responder next to it and Matter's minimal mDNS.
 */

#include "hub_devices.h"
#include "hub_web.h"

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/openthread.h>

#include <openthread/mdns.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(hub_web, CONFIG_CHIP_APP_LOG_LEVEL);

/* Section of the sram_hi devicetree node (zephyr,memory-region = "SRAM_HI"). */
#define HUB_SRAM_HI __attribute__((section("SRAM_HI")))

#define HUB_HOST_NAME "nRF7120-Hub"
#define HUB_HTTP_PORT 80

/* Response and request buffers (the HTTP server handles one client at a time). */
static char json_buf[12288] HUB_SRAM_HI;
static char body_buf[256];
static size_t body_len;

/* ---- Static page ---- */

static const uint8_t index_html_gz[] = {
#include "index.html.gz.inc"
};

static struct http_resource_detail_static index_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_STATIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
		.content_encoding = "gzip",
		.content_type = "text/html",
	},
	.static_data = index_html_gz,
	.static_data_len = sizeof(index_html_gz),
};

/* ---- JSON helpers ---- */

static int respond(struct http_response_ctx *response_ctx, int len)
{
	if (len < 0) {
		len = snprintf(json_buf, sizeof(json_buf), "{\"error\":\"response too large\"}");
		response_ctx->status = HTTP_500_INTERNAL_SERVER_ERROR;
	}
	response_ctx->body = (const uint8_t *)json_buf;
	response_ctx->body_len = len;
	response_ctx->final_chunk = true;
	return 0;
}

static int respond_result(struct http_response_ctx *response_ctx, int err)
{
	if (err != 0) {
		response_ctx->status = HTTP_400_BAD_REQUEST;
	}
	return respond(response_ctx,
		       snprintf(json_buf, sizeof(json_buf), "{\"ok\":%s,\"error\":%d}", err ? "false" : "true", err));
}

/* Minimal lookup of "key":value in a flat JSON object; returns the value text. */
static const char *json_value(const char *json, const char *key)
{
	char pattern[24];
	const char *p;

	snprintf(pattern, sizeof(pattern), "\"%s\"", key);
	p = strstr(json, pattern);
	if (p == NULL) {
		return NULL;
	}
	p = strchr(p + strlen(pattern), ':');
	if (p == NULL) {
		return NULL;
	}
	p++;
	while (*p == ' ' || *p == '\t') {
		p++;
	}
	return p;
}

static bool json_string(const char *json, const char *key, char *out, size_t size)
{
	const char *p = json_value(json, key);
	size_t n = 0;

	if (p == NULL || *p != '"') {
		return false;
	}
	for (p++; *p != '\0' && *p != '"' && n + 1 < size; p++) {
		out[n++] = *p;
	}
	out[n] = '\0';
	return true;
}

static bool json_number(const char *json, const char *key, long long *out)
{
	const char *p = json_value(json, key);
	char *end;

	if (p == NULL) {
		return false;
	}
	*out = strtoll(p, &end, 0);
	return end != p;
}

/* Collect a POST body; returns true once the whole body is in body_buf. */
static bool collect_body(enum http_transaction_status status, const struct http_request_ctx *request_ctx)
{
	if (status == HTTP_SERVER_TRANSACTION_ABORTED || status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		body_len = 0;
		return false;
	}
	if (request_ctx->data_len > 0) {
		size_t n = MIN(request_ctx->data_len, sizeof(body_buf) - 1 - body_len);

		memcpy(body_buf + body_len, request_ctx->data, n);
		body_len += n;
	}
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return false;
	}
	body_buf[body_len] = '\0';
	body_len = 0;
	return true;
}

/* ---- API handlers ---- */

static int status_handler(struct http_client_ctx *client, enum http_transaction_status status,
			  const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			  void *user_data)
{
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	return respond(response_ctx, hub_json_status(json_buf, sizeof(json_buf)));
}

static int devices_handler(struct http_client_ctx *client, enum http_transaction_status status,
			   const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			   void *user_data)
{
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	return respond(response_ctx, hub_json_devices(json_buf, sizeof(json_buf)));
}

static int events_handler(struct http_client_ctx *client, enum http_transaction_status status,
			  const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			  void *user_data)
{
	uint32_t since = 0;
	const char *query;

	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	query = strstr((const char *)client->url_buffer, "since=");
	if (query != NULL) {
		since = strtoul(query + strlen("since="), NULL, 10);
	}
	return respond(response_ctx, hub_json_events(json_buf, sizeof(json_buf), since));
}

static int command_handler(struct http_client_ctx *client, enum http_transaction_status status,
			   const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			   void *user_data)
{
	char command[16];
	long long node, endpoint = 1, value = 0;

	if (!collect_body(status, request_ctx)) {
		return 0;
	}
	if (!json_number(body_buf, "node", &node) || !json_string(body_buf, "command", command, sizeof(command))) {
		return respond_result(response_ctx, -EINVAL);
	}
	(void)json_number(body_buf, "endpoint", &endpoint);
	(void)json_number(body_buf, "value", &value);
	return respond_result(response_ctx, hub_command((uint64_t)node, (uint16_t)endpoint, command, (int)value));
}

static int node_handler(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			void *user_data)
{
	char action[16] = "";
	long long node;

	if (!collect_body(status, request_ctx)) {
		return 0;
	}
	if (!json_number(body_buf, "node", &node) || !json_string(body_buf, "action", action, sizeof(action)) ||
	    strcmp(action, "remove") != 0) {
		return respond_result(response_ctx, -EINVAL);
	}
	return respond_result(response_ctx, hub_remove_node((uint64_t)node));
}

#define API_RESOURCE(name, methods)                                                                \
	static struct http_resource_detail_dynamic name##_detail = {                               \
		.common = {                                                                        \
			.type = HTTP_RESOURCE_TYPE_DYNAMIC,                                        \
			.bitmask_of_supported_http_methods = (methods),                            \
			.content_type = "application/json",                                        \
		},                                                                                 \
		.cb = name##_handler,                                                              \
	}

API_RESOURCE(status, BIT(HTTP_GET));
API_RESOURCE(devices, BIT(HTTP_GET));
API_RESOURCE(events, BIT(HTTP_GET));
API_RESOURCE(command, BIT(HTTP_POST));
API_RESOURCE(node, BIT(HTTP_POST));

static uint16_t hub_http_port = HUB_HTTP_PORT;
HTTP_SERVICE_DEFINE(hub_http_service, NULL, &hub_http_port, CONFIG_HTTP_SERVER_MAX_CLIENTS, 4, NULL, NULL, NULL);

HTTP_RESOURCE_DEFINE(index_resource, hub_http_service, "/", &index_detail);
HTTP_RESOURCE_DEFINE(index2_resource, hub_http_service, "/index.html", &index_detail);
HTTP_RESOURCE_DEFINE(status_resource, hub_http_service, "/api/status", &status_detail);
HTTP_RESOURCE_DEFINE(devices_resource, hub_http_service, "/api/devices", &devices_detail);
HTTP_RESOURCE_DEFINE(events_resource, hub_http_service, "/api/events", &events_detail);
HTTP_RESOURCE_DEFINE(command_resource, hub_http_service, "/api/command", &command_detail);
HTTP_RESOURCE_DEFINE(node_resource, hub_http_service, "/api/node", &node_detail);

/* ---- mDNS: nRF7120-Hub.local and _http._tcp ---- */

static bool http_service_registered;

static void mdns_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(mdns_work, mdns_work_handler);

static void mdns_registered(otInstance *instance, otMdnsRequestId request_id, otError error)
{
	if (error == OT_ERROR_NONE) {
		LOG_INF("Web UI published as http://%s.local/", HUB_HOST_NAME);
	} else {
		LOG_ERR("mDNS registration of the web UI failed: %d", error);
	}
}

/* Registrations are dropped when the Border Router stops mDNS (Wi-Fi down), so
 * check periodically and register again when it is (re)enabled. */
static void mdns_work_handler(struct k_work *work)
{
	static const uint8_t txt[] = { sizeof("path=/") - 1, 'p', 'a', 't', 'h', '=', '/' };
	otInstance *instance = openthread_get_default_instance();

	openthread_mutex_lock();
	if (!otMdnsIsEnabled(instance)) {
		http_service_registered = false;
	} else if (!http_service_registered) {
		otMdnsService service = {
			.mHostName = NULL, /* the local host: nRF7120-Hub */
			.mServiceInstance = HUB_HOST_NAME,
			.mServiceType = "_http._tcp",
			.mTxtData = txt,
			.mTxtDataLength = sizeof(txt),
			.mPort = HUB_HTTP_PORT,
		};

		http_service_registered =
			otMdnsRegisterService(instance, &service, 1, mdns_registered) == OT_ERROR_NONE;
	}
	openthread_mutex_unlock();

	k_work_schedule(&mdns_work, K_SECONDS(10));
}

void hub_web_set_host_name(void)
{
	otError error;

	/* Must be set while the BR's mDNS module is still disabled (before Wi-Fi is up). */
	openthread_mutex_lock();
	error = otMdnsSetLocalHostName(openthread_get_default_instance(), HUB_HOST_NAME);
	openthread_mutex_unlock();

	if (error != OT_ERROR_NONE) {
		LOG_ERR("Setting the mDNS host name failed: %d", error);
	}
}

int hub_web_start(void)
{
	int ret = http_server_start();

	if (ret != 0) {
		LOG_ERR("HTTP server start failed: %d", ret);
		return ret;
	}
	LOG_INF("HTTP server listening on port %d", HUB_HTTP_PORT);
	k_work_schedule(&mdns_work, K_SECONDS(1));
	return 0;
}
