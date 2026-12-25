#!/usr/bin/ucode
// SPDX-License-Identifier: GPL-2.0-only
// Bind the Wi-Fi netdev LED triggers.  One-shot script, run at boot and from
// the net hotplug handler when a WLAN interface appears or disappears.
// LED_PON / LED_LOS are driven directly by pon-omcid (ITU) and pon-oamd (EPON)
// from the PON driver event device, so nothing here polls.
'use strict';
import { readfile, writefile, glob } from 'fs';

function put(path, value) {
	let text = '' + value + '\n';
	if (writefile(path, text) != length(text)) die('LED write failed: ' + path + '\n');
}

function bind(led, iface) {
	put(led + 'trigger', 'netdev');
	put(led + 'device_name', iface);
	put(led + 'link', 1);
	put(led + 'rx', 1);
	put(led + 'tx', 1);
}

function wifi_packets(net) {
	let rx = readfile(net + 'statistics/rx_packets');
	let tx = readfile(net + 'statistics/tx_packets');
	return (rx != null ? +trim(rx) : 0) + (tx != null ? +trim(tx) : 0);
}

function wifi_leds() {
	let active = [];
	for (let path in glob('/sys/class/net/*/phy80211/device/device')) {
		let id = readfile(path);
		if (id == null) continue;
		id = trim(id);
		if (id != '0xc852' && id != '0x0192') continue;
		let iface = split(path, '/')[4];
		let net = '/sys/class/net/' + iface + '/';
		let net_type = readfile(net + 'type');
		if (net_type == null || trim(net_type) != '1') continue;
		let flags = readfile(net + 'flags');
		if (flags == null || (int(trim(flags), 16) & 1) == 0) continue;
		let carrier = readfile(net + 'carrier');
		if (carrier == null || trim(carrier) != '1') continue;
		let idx = readfile(net + 'ifindex');
		if (idx == null) continue;
		push(active, {
			iface: iface,
			radio: id,
			key: iface + ':' + trim(idx),
			pkts: wifi_packets(net)
		});
	}

	let shared = '/sys/class/leds/LED_WLAN/';
	if (readfile(shared + 'max_brightness') != null) {
		if (length(active) == 0) {
			put(shared + 'trigger', 'none');
			put(shared + 'brightness', 0);
			return;
		}
		let chosen = active[0];
		for (let entry in active)
			if (entry.pkts > chosen.pkts) chosen = entry;
		bind(shared, chosen.iface);
		return;
	}

	let bound = {};
	for (let path in glob('/sys/class/net/*/phy80211/device/device')) {
		let id = readfile(path);
		let name = id != null && trim(id) == '0xc852' ? 'LED_WLAN_5G' :
			id != null && trim(id) == '0x0192' ? 'LED_WLAN_2G' : null;
		if (name == null) continue;
		let iface = split(path, '/')[4];
		let led = '/sys/class/leds/' + name + '/';
		if (readfile(led + 'max_brightness') == null) continue;
		let entry = null;
		for (let item in active)
			if (item.iface == iface) entry = item;
		if (entry != null && (bound[name] == null || entry.pkts > bound[name].pkts)) {
			bound[name] = entry;
			bind(led, iface);
		}
	}
	for (let name in ['LED_WLAN_2G', 'LED_WLAN_5G']) {
		let led = '/sys/class/leds/' + name + '/';
		if (readfile(led + 'max_brightness') == null) continue;
		if (bound[name] == null) {
			put(led + 'trigger', 'none');
			put(led + 'brightness', 0);
		}
	}
}

wifi_leds();
