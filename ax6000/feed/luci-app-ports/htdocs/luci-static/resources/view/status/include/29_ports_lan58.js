// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require baseclass';
'require fs';

/*
 * LuCI's own "Port status" block lists network devices. The sockets behind the
 * BCM53134 have none outside the DSA build, so they would be missing from the
 * overview page; this block shows them, in the same look, from the same backend
 * as the Ports page. In the DSA build the block stays hidden: LuCI lists them itself.
 */
return baseclass.extend({
	title: _('Port status: LAN 5 – 8'),

	load: function () {
		return fs.exec('/usr/sbin/ax6000-ports', [ 'status' ]).then(function (r) {
			return JSON.parse((r && r.stdout) || '{}');
		}).catch(function () { return {}; });
	},

	render: function (d) {
		var ports = ((d && d.ports) || []).filter(function (p) {
			return p.switch === 'bcm53134' && p.dev !== undefined;
		}).sort(function (a, b) { return Number(a.socket) - Number(b.socket); });

		if (!ports.length)
			return null;

		var path = ports[0].datapath !== false;
		var boxes = ports.map(function (p) {
			var up = p.link && path;

			return E('div', { 'class': 'ifacebox', 'style': 'margin:.25em;min-width:70px;max-width:100px' }, [
				E('div', { 'class': 'ifacebox-head', 'style': 'font-weight:bold' }, _('Port %s').format(p.socket)),
				E('div', { 'class': 'ifacebox-body' }, [
					E('img', { 'src': L.resource('icons/port_%s.svg').format(up ? 'up' : 'down') }),
					E('br'),
					E('span', { 'style': 'font-size:80%' }, p.link ? '%s Mbit/s'.format(p.speed) : _('no link'))
				]),
				E('div', { 'class': 'ifacebox-body', 'style': 'text-align:left;font-size:80%' }, [
					path ? (p.role === 'br-lan' ? _('LAN') : (p.role || _('in no network'))) : _('no traffic in this build')
				])
			]);
		});

		return E('div', { 'style': 'display:flex;flex-wrap:wrap;margin-bottom:1em' }, boxes);
	}
});
