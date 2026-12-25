/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef RTL9617C_PON_LED_H
#define RTL9617C_PON_LED_H
#include <stdbool.h>

/* Driver view of the LED inputs, read from the PON platform device. */
struct pon_link_state {
	char mode[32];
	unsigned int enabled;
	unsigned int los;
	unsigned int state;
	unsigned int registered;
	unsigned long long session;
};

struct pon_led {
	int pon_pattern;
	int los_pattern;
	char context[64];
	char line_key[128];
	char auth_key[128];
	int current;
	bool have_context;
	bool have_line;
	bool have_auth;
};

void pon_led_init(struct pon_led *led);
bool pon_link_state_read(struct pon_link_state *state);

/*
 * Advance the PON lamp state machine.
 *
 * ITU modes (gpon/xgpon/xgspon) use the OMCI auth result and the service
 * path mapping the caller already holds; EPON uses the OAM session verdict.
 * The inputs that do not apply to the current mode are ignored.
 */
void pon_led_refresh(struct pon_led *led, const struct pon_link_state *link,
		     unsigned int auth, unsigned int paths, int error,
		     bool epon_accepted);

#endif
