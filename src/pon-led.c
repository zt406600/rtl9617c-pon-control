/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Stock RTL9617C PON LED spec 2, driven from the PON control daemons.
 *
 * The PON LEDs used to be driven by a polled ucode helper reading the same
 * sysfs state and the OMCI status file.  Both control daemons already learn
 * about every input change (driver event device / OAM session state), so the
 * state machine lives here and is refreshed only when something changed. */
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "pon-led.h"

#ifndef PON_LED_SYSFS_PREFIX
#define PON_LED_SYSFS_PREFIX "/sys/bus/platform/devices/4f5500000.pon/"
#endif
#ifndef PON_LED_CLASS_PREFIX
#define PON_LED_CLASS_PREFIX "/sys/class/leds/"
#endif
#define PON_SYSFS PON_LED_SYSFS_PREFIX
#define LED_CLASS PON_LED_CLASS_PREFIX
#define LED_PON "LED_PON"
#define LED_LOS "LED_LOS"
#define LED_BLINK_MS 120
#define LED_SLOW_MS 250

static const char *const gpon_states[] = {
	"O1", "O2", "O3", "O4", "O5", "O6", "O7"
};
static const char *const xgtc_states[] = {
	"O1", "O23", "O4", "O5", "O6", "O7"
};

static bool led_available(const char *led)
{
	char path[128];
	struct stat st;

	snprintf(path, sizeof(path), LED_CLASS "%s/brightness", led);
	return stat(path, &st) == 0;
}

/* Returns 1 on success, 0 when the lamp does not exist (board without it),
 * -1 on a real write error. */
static int led_write(const char *led, const char *attribute, const char *value)
{
	char path[128], text[32];
	int fd, written, length;

	snprintf(path, sizeof(path), LED_CLASS "%s/%s", led, attribute);
	if (!led_available(led))
		return 0;
	fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? 0 : -1;
	length = snprintf(text, sizeof(text), "%s\n", value);
	written = write(fd, text, (size_t)length);
	close(fd);
	return written == length ? 1 : -1;
}

static void led_pattern(const char *led, int *cache, int value)
{
	char number[16];

	if (*cache == value)
		return;
	if (value > 1) {
		snprintf(number, sizeof(number), "%d", value);
		if (led_write(led, "trigger", "timer") < 0 ||
		    led_write(led, "delay_on", number) < 0 ||
		    led_write(led, "delay_off", number) < 0)
			return;
	} else {
		if (led_write(led, "trigger", "none") < 0 ||
		    led_write(led, "brightness", value ? "1" : "0") < 0)
			return;
	}
	/* A missing lamp counts as satisfied so we do not retry every wakeup. */
	*cache = value;
}

static bool led_field(const char *text, const char *key, char *output, size_t capacity)
{
	size_t key_length = strlen(key);
	const char *position = text;

	while (position && *position) {
		const char *end;

		while (*position == ' ' || *position == '\n' || *position == '\t')
			position++;
		end = position;
		while (*end && *end != ' ' && *end != '\n' && *end != '\t')
			end++;
		if ((size_t)(end - position) > key_length &&
		    !strncmp(position, key, key_length) && position[key_length] == '=') {
			size_t length = (size_t)(end - position) - key_length - 1;

			if (length >= capacity)
				length = capacity - 1;
			memcpy(output, position + key_length + 1, length);
			output[length] = '\0';
			return true;
		}
		position = *end ? end + 1 : end;
	}
	return false;
}

bool pon_link_state_read(struct pon_link_state *state)
{
	char text[256], mode[32] = "unknown", value[32];
	size_t length;
	FILE *stream;

	memset(state, 0, sizeof(*state));
	snprintf(state->mode, sizeof(state->mode), "unknown");
	stream = fopen(PON_SYSFS "led_state", "r");
	if (!stream)
		return false;
	length = fread(text, 1, sizeof(text) - 1, stream);
	fclose(stream);
	text[length] = '\0';
	if (led_field(text, "mode", mode, sizeof(mode)))
		snprintf(state->mode, sizeof(state->mode), "%s", mode);
	state->enabled = led_field(text, "enabled", value, sizeof(value)) ? atoi(value) : 0;
	state->los = led_field(text, "los", value, sizeof(value)) ? atoi(value) : 0;
	state->state = led_field(text, "state", value, sizeof(value)) ? (unsigned int)atoi(value) : 0;
	state->registered = led_field(text, "registered", value, sizeof(value)) ? atoi(value) : 0;
	state->session = led_field(text, "session", value, sizeof(value)) ?
		strtoull(value, NULL, 10) : 0;
	return true;
}

static int itu_pattern(const char *state)
{
	if (!strcmp(state, "O2") || !strcmp(state, "O23") ||
	    !strcmp(state, "O4") || !strcmp(state, "O5"))
		return LED_SLOW_MS;
	if (!strcmp(state, "O1") || !strcmp(state, "O7"))
		return 0;
	return -1;	/* retain the previous pattern */
}

void pon_led_init(struct pon_led *led)
{
	memset(led, 0, sizeof(*led));
	/* -1 forces the first refresh to write the lamp, even for "off", so a
	 * board that booted with a lit default-trigger lamp is reset. */
	led->pon_pattern = -1;
	led->los_pattern = -1;
}

void pon_led_refresh(struct pon_led *led, const struct pon_link_state *link,
		     unsigned int auth, unsigned int paths, int error,
		     bool epon_accepted)
{
	char context[64], key[128];

	snprintf(context, sizeof(context), "%s:%llu", link->mode, link->session);
	if (!led->have_context || strcmp(context, led->context)) {
		led->current = 0;
		led->have_line = led->have_auth = false;
		snprintf(led->context, sizeof(led->context), "%s", context);
		led->have_context = true;
	}
	led_pattern(LED_LOS, &led->los_pattern, link->los == 1 ? LED_BLINK_MS : 0);

	if (!strncmp(link->mode, "epon", 4)) {
		bool registered = link->enabled == 1 && link->registered == 1;

		snprintf(key, sizeof(key), "%s:%d", link->mode, registered);
		if (!led->have_line || strcmp(key, led->line_key)) {
			led->current = registered ? 1 : 0;
			snprintf(led->line_key, sizeof(led->line_key), "%s", key);
			led->have_line = true;
			led->have_auth = false;
		}
		if (registered)
			led->current = epon_accepted ? 1 : LED_SLOW_MS;
	} else {
		const char *const *states = !strcmp(link->mode, "gpon") ?
			gpon_states : xgtc_states;
		size_t count = !strcmp(link->mode, "gpon") ?
			sizeof(gpon_states) / sizeof(gpon_states[0]) :
			sizeof(xgtc_states) / sizeof(xgtc_states[0]);
		const char *name = link->state < count ? states[link->state] : NULL;
		int pattern = name ? itu_pattern(name) : -1;
		bool provisioned = paths > 0 && error == 0;

		snprintf(key, sizeof(key), "%s:%u:%llu:%s", link->mode, link->enabled,
			 link->session, name ? name : "-");
		if (!led->have_line || strcmp(key, led->line_key)) {
			if (link->enabled != 1)
				led->current = 0;
			else if (pattern >= 0)
				led->current = pattern;
			snprintf(led->line_key, sizeof(led->line_key), "%s", key);
			led->have_line = true;
			led->have_auth = false;
		}
		snprintf(key, sizeof(key), "%s:%llu:%u:%d", link->mode, link->session,
			 auth, provisioned);
		if (!led->have_auth || strcmp(key, led->auth_key)) {
			if (link->enabled == 1 && name && !strcmp(name, "O5"))
				led->current = auth == 1 || (auth == 0 && provisioned) ? 1 :
					auth > 1 ? 0 : LED_SLOW_MS;
			snprintf(led->auth_key, sizeof(led->auth_key), "%s", key);
			led->have_auth = true;
		}
	}
	led_pattern(LED_PON, &led->pon_pattern, led->current);
}
