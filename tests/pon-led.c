// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Regression test for the PON LED state machine.
 *
 * The sysfs prefixes are overridden at compile time and LED_PON / LED_LOS are
 * plain files in a temporary directory, so the test asserts the exact trigger
 * and pattern the daemon would program into the kernel.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "pon-led.h"

/* The build compiles pon-led.c with the sysfs prefixes redirected here. */
#define ROOT "/tmp/pon-led-test"
#define LED_CLASS ROOT "/leds"
#define PON_SYSFS ROOT "/pon"

static void write_file(const char *path, const char *content)
{
	FILE *f = fopen(path, "w");

	assert(f != NULL);
	fputs(content, f);
	assert(fclose(f) == 0);
}

static void read_file(const char *path, char *buffer, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t length;

	assert(f != NULL);
	length = fread(buffer, 1, size - 1, f);
	fclose(f);
	buffer[length] = '\0';
	while (length && (buffer[length - 1] == '\n' || buffer[length - 1] == ' '))
		buffer[--length] = '\0';
}

static void led_path(char *buffer, size_t size, const char *led, const char *attribute)
{
	snprintf(buffer, size, LED_CLASS "/%s/%s", led, attribute);
}

static void expect_led(const char *led, int pattern)
{
	char path[1024], value[64];

	led_path(path, sizeof(path), led, "trigger");
	read_file(path, value, sizeof(value));
	if (pattern > 1) {
		char number[16];

		assert(!strcmp(value, "timer"));
		snprintf(number, sizeof(number), "%d", pattern);
		led_path(path, sizeof(path), led, "delay_on");
		read_file(path, value, sizeof(value));
		assert(!strcmp(value, number));
		led_path(path, sizeof(path), led, "delay_off");
		read_file(path, value, sizeof(value));
		assert(!strcmp(value, number));
	} else {
		assert(!strcmp(value, "none"));
		led_path(path, sizeof(path), led, "brightness");
		read_file(path, value, sizeof(value));
		assert(!strcmp(value, pattern == 1 ? "1" : "0"));
	}
}

static void set_link(struct pon_link_state *link, const char *mode, unsigned int enabled,
		     unsigned int los, unsigned int state, unsigned int registered,
		     unsigned long long session)
{
	memset(link, 0, sizeof(*link));
	snprintf(link->mode, sizeof(link->mode), "%s", mode);
	link->enabled = enabled;
	link->los = los;
	link->state = state;
	link->registered = registered;
	link->session = session;
}

static void setup(void)
{
	char path[512];

	assert(system("rm -rf " ROOT) == 0);
	assert(mkdir(ROOT, 0755) == 0);
	assert(mkdir(LED_CLASS, 0755) == 0);
	assert(mkdir(PON_SYSFS, 0755) == 0);

	for (int led = 0; led < 2; led++) {
		const char *name = led ? "LED_LOS" : "LED_PON";
		char dir[512];

		snprintf(dir, sizeof(dir), LED_CLASS "/%s", name);
		assert(mkdir(dir, 0755) == 0);
		led_path(path, sizeof(path), name, "trigger");
		write_file(path, "default-on\n");
		led_path(path, sizeof(path), name, "brightness");
		write_file(path, "1\n");
		led_path(path, sizeof(path), name, "delay_on");
		write_file(path, "0\n");
		led_path(path, sizeof(path), name, "delay_off");
		write_file(path, "0\n");
	}
	snprintf(path, sizeof(path), PON_SYSFS "/led_state");
	write_file(path, "mode=xgpon enabled=1 los=0 state=3 registered=0 session=1\n");
}

static void teardown(void)
{
	assert(system("rm -rf " ROOT) == 0);
}

int main(void)
{
	struct pon_link_state link;
	struct pon_led led;

	setup();

	/* Driver state parsing: every field from the real led_state output. */
	write_file(PON_SYSFS "/led_state",
		   "mode=xgpon enabled=1 los=0 state=3 registered=0 session=42\n");
	assert(pon_link_state_read(&link));
	assert(!strcmp(link.mode, "xgpon"));
	assert(link.enabled == 1 && link.los == 0 && link.state == 3);
	assert(link.registered == 0 && link.session == 42);

	/* ITU: O1 turns both lamps off even if the board booted with one lit. */
	set_link(&link, "xgpon", 1, 0, 0, 0, 1);
	pon_led_init(&led);
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 0);
	expect_led("LED_LOS", 0);

	/* O1..O4 use the slow blink; O5 is decided by the OMCI auth result. */
	set_link(&link, "xgpon", 1, 0, 3, 0, 1);	/* O5 in xgtc_states */
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 250);
	pon_led_refresh(&led, &link, 0, 4, 0, false);	/* paths provisioned */
	expect_led("LED_PON", 1);
	pon_led_refresh(&led, &link, 1, 0, 0, false);	/* explicit auth=1 */
	expect_led("LED_PON", 1);
	pon_led_refresh(&led, &link, 2, 4, 0, false);	/* rejected */
	expect_led("LED_PON", 0);

	/* A path error disables the "provisioned" shortcut. */
	pon_led_refresh(&led, &link, 0, 4, 1, false);
	expect_led("LED_PON", 250);

	/* Disabled PON port forces LED_PON off regardless of O5. */
	set_link(&link, "xgpon", 0, 0, 3, 0, 1);
	pon_led_refresh(&led, &link, 1, 4, 0, false);
	expect_led("LED_PON", 0);

	/* LOS blinks at 120 ms and is independent of LED_PON. */
	set_link(&link, "xgpon", 1, 1, 1, 0, 1);	/* O23 */
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 250);
	expect_led("LED_LOS", 120);
	set_link(&link, "xgpon", 1, 0, 1, 0, 1);
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_LOS", 0);

	/*
	 * Mode/session change resets the state machine, so a GPON O6 with no
	 * table entry keeps the reset value (off) ...
	 */
	set_link(&link, "gpon", 1, 0, 5, 0, 7);		/* O6 */
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 0);
	/* ... while staying in the same session, O6 retains the previous O5 state. */
	set_link(&link, "gpon", 1, 0, 4, 0, 7);		/* O5 */
	pon_led_refresh(&led, &link, 1, 0, 0, false);
	expect_led("LED_PON", 1);
	set_link(&link, "gpon", 1, 0, 5, 0, 7);		/* O6 */
	pon_led_refresh(&led, &link, 1, 0, 0, false);
	expect_led("LED_PON", 1);

	/* Session change resets the cached auth verdict. */
	set_link(&link, "xgpon", 1, 0, 3, 0, 8);
	pon_led_refresh(&led, &link, 2, 4, 0, false);
	expect_led("LED_PON", 0);
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 250);

	/* EPON: registered + accepted OAM session -> solid, otherwise slow blink. */
	set_link(&link, "epon-d10g", 1, 0, 0, 0, 1);
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 0);
	set_link(&link, "epon-d10g", 1, 0, 0, 1, 1);
	pon_led_refresh(&led, &link, 0, 0, 0, false);
	expect_led("LED_PON", 250);
	pon_led_refresh(&led, &link, 0, 0, 0, true);
	expect_led("LED_PON", 1);

	/* A board without LED_LOS must still refresh LED_PON and not crash. */
	assert(system("rm -rf " LED_CLASS "/LED_LOS") == 0);
	set_link(&link, "xgpon", 1, 1, 3, 0, 1);
	pon_led_init(&led);
	pon_led_refresh(&led, &link, 1, 0, 0, false);
	expect_led("LED_PON", 1);
	assert(led.los_pattern == 120);	/* cached as handled, not retried */
	assert(access(LED_CLASS "/LED_LOS", F_OK) != 0);

	teardown();
	printf("PASS: PON LED state machine (LOS blink, O1..O7/O23 patterns, auth gating, EPON, session reset)\n");
	return 0;
}
