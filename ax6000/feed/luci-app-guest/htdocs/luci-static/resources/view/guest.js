// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require form';
'require uci';
'require fs';
'require ui';

/* Guest WiFi network on one page, instead of Wireless + Interfaces + Firewall.

   It writes ordinary UCI - wifi-iface sections guest_2g / guest_5g, network
   "guest" on bridge br-guest (192.168.3.1/24), its DHCP pool, a firewall zone
   that may reach only the WAN plus rules for DHCP and DNS - and lets LuCI's
   Save & Apply do the rest, with its rollback if the router stops answering.
   The network, DHCP and firewall sections are created once and never
   overwritten, so hand edits made on the other pages survive.

   The guest BSSID matters on this hardware: the Broadcom chip recognises the
   BSSes of one radio through an address mask over the low bits, so a guest
   BSSID outside the main AP's block of eight addresses gets beacons out but
   drops everything clients send to it (2026-09-27: authentication timed out).
   The page takes the main AP's address with bit 0 of the last octet flipped,
   like /usr/sbin/ax6000-guest does. */

var BANDS = [ '2g', '5g' ];
var BAND_NAME = { '2g': '2.4 GHz', '5g': '5 GHz' };

function radioOf(band) {
	var radio = null;

	uci.sections('wireless', 'wifi-device', function(s) {
		if (!radio && s.band == band)
			radio = s['.name'];
	});
	return radio;
}

function mainMac(radio) {
	var mac = null;

	uci.sections('wireless', 'wifi-iface', function(s) {
		if (mac || s.device != radio || s['.name'].indexOf('guest_') == 0 || !s.macaddr)
			return;
		mac = s.macaddr;
	});
	return mac;
}

function guestMac(radio) {
	var mac = mainMac(radio), p;

	if (!mac)
		return null;
	p = mac.toLowerCase().split(':');
	p[5] = ('0' + (parseInt(p[5], 16) ^ 1).toString(16)).slice(-2);
	return p.join(':');
}

/* create a named section once; never touch one that exists */
function ensure(conf, name, type, values) {
	if (uci.get(conf, name))
		return;
	uci.add(conf, type, name);
	for (var k in values)
		uci.set(conf, name, k, values[k]);
}

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('wireless'),
			uci.load('network'),
			uci.load('dhcp'),
			uci.load('firewall'),
			L.resolveDefault(fs.exec('/usr/sbin/ax6000-guest', [ 'status' ]), null)
		]);
	},

	render: function(data) {
		var status = data[4], g = {}, on = [], any, cfg, m, s, o, warn = [];

		BANDS.forEach(function(b) {
			g[b] = uci.get('wireless', 'guest_' + b);
			if (g[b] && g[b].disabled != '1')
				on.push(b);
			if (radioOf(b) && !mainMac(radioOf(b)))
				warn.push(BAND_NAME[b]);
		});
		any = g['2g'] || g['5g'];

		cfg = {
			enabled: on.length ? '1' : '0',
			ssid: any ? any.ssid : 'Guest',
			bands: on.length == 1 ? on[0] : 'both',
			encryption: (!any || (any.encryption && any.encryption != 'none')) ? 'psk2' : 'none',
			key: any && any.key ? any.key : '',
			isolate: any && any.isolate == '0' ? '0' : '1'
		};

		m = this.map = new form.JSONMap({ guest: cfg }, _('Guest network'),
			_('A separate WiFi network for visitors: its own addresses (192.168.3.0/24, handed ' +
			  'out by the router), the internet, and nothing else - not the home network, not ' +
			  'the router\'s pages, and with isolation not the other guests either. The router ' +
			  'answers guests only for DHCP and DNS.') + ' ' +
			_('Applying restarts WiFi on both radios; clients reconnect within seconds. On a ' +
			  'radar (DFS) channel the 5 GHz networks come back after the radar check.'));

		s = m.section(form.NamedSection, 'guest', 'guest');

		o = s.option(form.Flag, 'enabled', _('Enable guest network'));
		o.rmempty = false;

		o = s.option(form.Value, 'ssid', _('Network name (SSID)'));
		o.datatype = 'maxlength(32)';
		o.rmempty = false;
		o.depends('enabled', '1');

		o = s.option(form.ListValue, 'bands', _('Bands'));
		o.value('both', _('2.4 GHz and 5 GHz'));
		o.value('2g', _('2.4 GHz only'));
		o.value('5g', _('5 GHz only'));
		o.depends('enabled', '1');

		o = s.option(form.ListValue, 'encryption', _('Security'));
		o.value('psk2', _('WPA2 with a password'));
		o.value('none', _('Open (no password)'));
		o.depends('enabled', '1');

		o = s.option(form.Value, 'key', _('Password'));
		o.password = true;
		o.datatype = 'wpakey';
		o.rmempty = false;
		o.depends({ enabled: '1', encryption: 'psk2' });

		o = s.option(form.Flag, 'isolate', _('Isolate guests from each other'),
			_('Guests can then reach only the internet, not each other\'s devices.'));
		o.rmempty = false;
		o.depends('enabled', '1');

		return m.render().then(function(node) {
			if (warn.length)
				node.appendChild(E('div', { 'class': 'cbi-section' }, E('p', { 'class': 'alert-message warning' },
					_('The main network on %s has no fixed MAC address, so the guest BSSID cannot ' +
					  'be put in its address block and the guest network may not accept clients ' +
					  'there. Set a MAC address on the main network (Wireless, Advanced settings).')
						.format(warn.join(', ')))));

			node.appendChild(E('div', { 'class': 'cbi-section' }, [
				E('h3', _('Status')),
				E('p', _('Running guest networks, connected guests, and whether a guest device ' +
				         'shows up in the home network bridge (it must not).')),
				E('pre', { 'style': 'white-space:pre-wrap' },
					status ? (status.stdout || status.stderr || '') :
						_('Status needs /usr/sbin/ax6000-guest (part of the AX6000 image).'))
			]));
			return node;
		});
	},

	handleSave: function(ev) {
		var m = this.map;

		return m.save().then(function() {
			var get = function(opt) { return m.data.get('json', 'guest', opt); };
			var enabled = get('enabled') == '1', bands = get('bands') || 'both',
			    enc = get('encryption') || 'psk2', want;

			want = bands == 'both' ? BANDS : [ bands ];

			if (enabled) {
				ensure('network', 'guest_dev', 'device',
					{ type: 'bridge', name: 'br-guest' });
				ensure('network', 'guest', 'interface',
					{ proto: 'static', device: 'br-guest', ipaddr: '192.168.3.1', netmask: '255.255.255.0' });
				ensure('dhcp', 'guest', 'dhcp',
					{ interface: 'guest', start: '100', limit: '150', leasetime: '2h', dhcpv4: 'server' });
				/* dnsmasq of current OpenWrt hands out no IPv4 address on a pool without
				   dhcpv4 "server"; set it on a pool made by an older version of this page too */
				if (!uci.get('dhcp', 'guest', 'dhcpv4'))
					uci.set('dhcp', 'guest', 'dhcpv4', 'server');
				ensure('firewall', 'guest', 'zone',
					{ name: 'guest', network: 'guest', input: 'REJECT', output: 'ACCEPT', forward: 'REJECT' });
				ensure('firewall', 'guest_wan', 'forwarding',
					{ src: 'guest', dest: 'wan' });
				ensure('firewall', 'guest_dhcp', 'rule',
					{ name: 'Guest-DHCP', src: 'guest', proto: 'udp', dest_port: '67-68', target: 'ACCEPT' });
				ensure('firewall', 'guest_dns', 'rule',
					{ name: 'Guest-DNS', src: 'guest', proto: 'tcp udp', dest_port: '53', target: 'ACCEPT' });
			}

			BANDS.forEach(function(b) {
				var sec = 'guest_' + b, radio = radioOf(b), mac;

				if (!enabled || want.indexOf(b) < 0 || !radio) {
					if (uci.get('wireless', sec))
						uci.set('wireless', sec, 'disabled', '1');
					return;
				}

				if (!uci.get('wireless', sec))
					uci.add('wireless', 'wifi-iface', sec);
				uci.set('wireless', sec, 'device', radio);
				uci.set('wireless', sec, 'mode', 'ap');
				uci.set('wireless', sec, 'network', 'guest');
				uci.set('wireless', sec, 'ssid', get('ssid'));
				uci.set('wireless', sec, 'isolate', get('isolate') == '0' ? '0' : '1');
				uci.set('wireless', sec, 'encryption', enc);
				if (enc == 'none')
					uci.unset('wireless', sec, 'key');
				else
					uci.set('wireless', sec, 'key', get('key'));
				mac = guestMac(radio);
				if (mac)
					uci.set('wireless', sec, 'macaddr', mac);
				uci.set('wireless', sec, 'disabled', '0');
			});

			return uci.save();
		});
	}
});
