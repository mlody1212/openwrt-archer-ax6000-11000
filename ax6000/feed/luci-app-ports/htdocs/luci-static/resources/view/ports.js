// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require dom';
'require fs';
'require ui';
'require poll';

/*
 * Ethernet ports of the TP-Link Archer AX6000 v1 (task #63).
 *
 * Laid out after the TL-SG108E web UI, which gets the essentials right: a
 * Port Setting form (pick ports, set status / speed-duplex / flow control,
 * Apply), a table that shows Config and Actual side by side, and Port
 * Statistics with good/bad counters and Clear. On top sits a picture of the
 * router's sockets, numbered as printed on the case and lit by link speed;
 * clicking a socket (or a table row) picks that port for the form.
 *
 * Everything comes from /usr/sbin/ax6000-ports: `status` (JSON), `set`,
 * `admin`, `flow`, `clear`, `arl`, `cable`, `cable-result`. `set` and `admin` arm a revert that puts the port
 * back unless `confirm` follows - forcing the port the page is reached through
 * would otherwise lock the user out with no way back.
 */

var BIN = '/usr/sbin/ax6000-ports';
var POLL_SECONDS = 3;

/* The back panel as it looks from behind, two rows (drawn from the owner's
 * sketch of the unit, 2026-09-27):
 *
 *          2  4    6  8
 *     WAN  1  3    5  7
 *
 * Only the NUMBERS carry the mapping - measured with a cable per socket
 * (docs/PORTY-MAPOWANIE.md) and translated to interface names by the
 * backend - so a unit that reads differently only needs this table changed.
 * null = empty place. The upper row of a stacked jack sits upside down. */
var PANEL = [
	{ title: 'WAN', rows: [ [ null ], [ 'WAN' ] ] },
	{ title: 'LAN 1 – 4', rows: [ [ '2', '4' ], [ '1', '3' ] ] },
	{ title: 'LAN 5 – 8', rows: [ [ '6', '8' ], [ '5', '7' ] ] }
];

/* tables list the ports in numeric order */
var ORDER = [ 'WAN', '1', '2', '3', '4', '5', '6', '7', '8' ];

/* Speed/duplex choices, labelled the way the TL-SG108E labels them. */
var SPEEDS = [
	[ 'auto', 'Auto' ],
	[ '10/half', '10MH' ], [ '10/full', '10MF' ],
	[ '100/half', '100MH' ], [ '100/full', '100MF' ],
	[ '1000/full', '1000MF' ], [ '2500/full', '2500MF' ]
];

var CSS = [
	'.axp-panel{position:relative;display:flex;flex-wrap:wrap;justify-content:center;align-items:flex-end;gap:22px;padding:26px 22px 14px;margin:4px 0 8px;border-radius:16px;',
	'background:linear-gradient(180deg,#2e333b 0%,#1b1e23 100%);color:#c9d1db;',
	'box-shadow:inset 0 1px 0 rgba(255,255,255,.07),inset 0 -3px 8px rgba(0,0,0,.45),0 8px 22px rgba(0,0,0,.18)}',
	'.axp-brand{position:absolute;left:22px;top:9px;font:600 10px/1 sans-serif;letter-spacing:.2em;color:#6d7683;text-transform:uppercase}',
	'.axp-group{display:flex;flex-direction:column;align-items:center;gap:7px}',
	'.axp-gtitle{font:600 10px/1 sans-serif;letter-spacing:.14em;text-transform:uppercase;color:#8a94a2}',
	'.axp-gports{display:flex;flex-direction:column;gap:6px;padding:8px 6px 6px;border-radius:12px;background:rgba(0,0,0,.25);border:1px solid rgba(255,255,255,.05)}',
	'.axp-prow{display:flex;gap:4px}',
	'.axp-ghost{visibility:hidden;pointer-events:none}',
	'.axp-grole{font-size:11px;color:#8a94a2;min-height:13px}',
	'.axp-port{display:flex;flex-direction:column;align-items:center;gap:5px;width:60px;padding:7px 2px 5px;border-radius:10px;cursor:pointer;',
	'user-select:none}',
	'.axp-port:hover{background:rgba(255,255,255,.07)}',
	'.axp-port.sel{background:rgba(77,163,255,.18);box-shadow:inset 0 0 0 2px #4da3ff}',
	'.axp-jack{position:relative;width:44px;height:36px;border-radius:5px;padding:3px;background:linear-gradient(180deg,#a3acb6,#687079)}',
	'.axp-port.wan .axp-jack{background:linear-gradient(180deg,#6fb6ff,#2f6fb3)}',
	'.axp-hole{position:relative;width:100%;height:100%;border-radius:3px;background:linear-gradient(180deg,#040507,#1a1d22)}',
	'.axp-hole:before{content:"";position:absolute;left:7px;right:7px;top:4px;height:6px;',
	'background:repeating-linear-gradient(90deg,#c9a64a 0 2px,transparent 2px 4px);opacity:.7}',
	'.axp-hole:after{content:"";position:absolute;left:50%;bottom:0;width:16px;height:7px;margin-left:-8px;background:#0a0b0e;',
	'border-radius:2px 2px 0 0;box-shadow:0 -1px 0 rgba(255,255,255,.07)}',
	'.axp-led{position:absolute;top:-4px;width:10px;height:5px;border-radius:2px;background:#30353c;box-shadow:inset 0 0 1px rgba(0,0,0,.8)}',
	'.axp-led.l{left:2px}',
	'.axp-port.top .axp-hole:before{top:auto;bottom:4px}',
	'.axp-port.top .axp-hole:after{top:0;bottom:auto;border-radius:0 0 2px 2px}',
	'.axp-port.spd-2g5 .axp-led.l{background:#29b6f6;box-shadow:0 0 8px #29b6f6}',
	'.axp-port.spd-1g .axp-led.l{background:#39d98a;box-shadow:0 0 8px #39d98a}',
	'.axp-port.spd-100 .axp-led.l{background:#ffb020;box-shadow:0 0 8px #ffb020}',
	'.axp-port.off .axp-hole{background:repeating-linear-gradient(45deg,#4a1f1f 0 5px,#2b1313 5px 10px)}',
	'.axp-port.nopath{opacity:.42}',
	'.axp-port.absent{opacity:.25;cursor:default}',
	'.axp-num{font:700 15px/1 sans-serif;color:#eef2f6}',
	'.axp-port.wan .axp-num{color:#7cc4ff}',
	'.axp-if{font:11px/1 monospace;color:#8a94a2}',
	'.axp-spd{font:600 11px/1.1 sans-serif;min-height:12px;color:#8a94a2}',
	'.axp-port.spd-2g5 .axp-spd{color:#29b6f6}.axp-port.spd-1g .axp-spd{color:#39d98a}.axp-port.spd-100 .axp-spd{color:#ffb020}',
	'.axp-port.off .axp-spd{color:#e5534b}',
	'.axp-legend{display:flex;flex-wrap:wrap;gap:16px;font-size:12px;opacity:.85;margin:2px 2px 16px}',
	'.axp-legend span:before{content:"";display:inline-block;width:12px;height:6px;border-radius:2px;margin-right:6px;vertical-align:middle;background:var(--c)}',
	'.axp-form{display:flex;flex-wrap:wrap;gap:14px 18px;align-items:flex-end;padding:12px 14px;margin:4px 0 14px;',
	'border-radius:10px;border:1px solid rgba(127,127,127,.28)}',
	'.axp-field{display:flex;flex-direction:column;gap:5px}',
	'.axp-field > label{font-size:12px;opacity:.75}',
	'.axp-field select{min-width:120px}',
	'.axp-ports-field{flex:1 1 220px}',
	'.axp-chips{display:flex;flex-wrap:wrap;gap:5px;min-height:30px;align-items:center}',
	'.axp-chip{padding:3px 9px;border-radius:999px;background:#4da3ff;color:#fff;font-size:12px;font-weight:600}',
	'.axp-hint{font-size:12px;opacity:.6}',
	'.axp-links a{font-size:12px;margin-right:10px;cursor:pointer}',
	'.axp tr.axp-row{cursor:pointer}',
	'.axp tr.axp-sel > td{background:rgba(77,163,255,.14)!important}',
	'.axp-dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:6px;background:#999;vertical-align:middle}',
	'.axp-dot.up{background:#39d98a}.axp-dot.off{background:#e5534b}',
	'.axp-sub{display:block;font-size:11px;opacity:.65;margin-top:2px}',
	'.axp-bad{color:#e5534b;font-weight:700}',
	'.axp-warn{color:#e88000;font-weight:700}',
	'.axp-th2 th{font-size:11px;opacity:.8}',
	'.axp-buttons{margin-top:10px}'
].join('');

/* What this build can do, from the backend's "build" field. Without it (an older
 * backend) the page says nothing rather than guess. */
function buildNote(d) {
	var lan58 = _('LAN 1 – 8 work. The WAN runs on socket 1 at up to 1 Gbit/s: without the Runner, SF2 port 7 serves either the 2.5G WAN or this switch.');

	switch (d && d.build) {
	case 'runner':
		// settings kept from an image without the Runner do not have the trunk in br-lan
		if (!(d.ports || []).some(function (p) { return p.switch === 'bcm53134' && p.role; }))
			return [ 'warning', _('Build with the Runner'),
				_('The Runner works, but LAN 5 – 8 do not reach the LAN yet: %s is in no network. Add it to the ports of br-lan (Network → Interfaces → Devices).')
					.format(d.trunk || 'sw') ];
		return [ 'success', _('Build with the Runner'),
			_('WAN and LAN 1 – 8 work together. The Runner forwards between WAN and LAN (NAT) in hardware, without the CPU. Its state and settings: Network → Runner.') ];
	case 'runner-off':
		return [ 'warning', _('Build with the Runner, driver not running'),
			_('This image has the Runner, but it is not running: the bcm4908-rdp driver is not loaded, or /lib/firmware/rdp has no microcode. WAN and LAN 1 – 4 work, LAN 5 – 8 carry no traffic.') ];
	case 'wan':
		return [ 'info', _('Build without the Runner: 2.5G WAN'),
			_('2.5G WAN and LAN 1 – 4 work. LAN 5 – 8 carry no traffic: SF2 port 7 serves the WAN, and the switch behind it has no other way to the CPU.') ];
	case 'lan58':
		return [ 'info', _('Build without the Runner: LAN 5 – 8'), lan58 ];
	case 'lan58dsa':
		return [ 'info', _('Build without the Runner: LAN 5 – 8 (DSA)'), lan58 ];
	}
	return null;
}

function fetchStatus() {
	return fs.exec(BIN, [ 'status' ]).then(function (r) {
		try { return JSON.parse((r && r.stdout) || '{}'); }
		catch (e) { return {}; }
	}).catch(function () { return {}; });
}

function words(s) {
	return (s || '').split(/\s+/).filter(function (x) { return x !== ''; });
}

/* --- labels ------------------------------------------------------------------ */

function mfLabel(speed, duplex) {
	return speed + ((duplex || 'full') === 'half' ? 'MH' : 'MF');
}

function speedShort(p) {
	var s = Number(p.speed);

	if (!p.link || !s)
		return '';
	return s >= 1000 ? (s / 1000) + 'G' : s + 'M';
}

function speedClass(p) {
	var s = Number(p.speed);

	if (p.admin === 'down')
		return 'off';
	if (p.datapath === false)
		return 'nopath';
	if (!p.link || !s)
		return 'down';
	return s >= 2500 ? 'spd-2g5' : (s >= 1000 ? 'spd-1g' : 'spd-100');
}

function statusLabel(p) {
	if (!p.admin)
		return _('Enabled');
	return p.admin === 'down' ? _('Disabled') : _('Enabled');
}

function cfgLabel(p) {
	if (!p.cfg_speed || p.cfg_speed === 'auto')
		return _('Auto');
	return mfLabel(p.cfg_speed, p.cfg_duplex);
}

function actLabel(p) {
	return p.link && p.speed ? mfLabel(p.speed, p.duplex) : _('Link Down');
}

function flowCfgLabel(p) {
	return { auto: _('Auto'), on: _('On'), off: _('Off') }[p.flow] || '—';
}

function flowActLabel(p) {
	if (!p.link)
		return '—';
	return { on: _('On'), off: _('Off'), rx: _('RX only'), tx: _('TX only') }[p.flow_act] || '—';
}

/* What the port is for. */
function roleLabel(p) {
	if (p.role === 'wan')
		return _('Internet (WAN)');
	if (p.role === 'br-lan')
		return _('LAN');
	if (p.role)
		return p.role;
	return p.datapath === false ? _('not connected in this build') : _('in no network');
}

/* What sits behind the socket. The WAN goes through SF2 port 7 too, but on
 * the wire it is the external 2.5G PHY behind the SoC SerDes. */
function chipLabel(p) {
	if (p.ext_phy)
		return _('%s via SerDes').format(p.ext_phy);
	return p['switch'] === 'bcm53134' ? _('BCM53134 switch') : _('BCM4908 switch (SF2)');
}

function portTitle(p) {
	var t = (p.socket === 'WAN' ? _('WAN') : _('Socket %s').format(p.socket)) +
		' · ' + p.name + ' · ' + roleLabel(p) + '\n' + chipLabel(p) + '\n';

	if (p.admin === 'down')
		t += _('Disabled');
	else if (p.datapath === false)
		t += _('No data path in this build.');
	else if (p.link)
		t += _('Link: %s Mbit/s, %s duplex').format(p.speed, p.duplex || '?');
	else
		t += _('No link');

	return t;
}

function fmtBytes(n) {
	var u = [ 'B', 'KiB', 'MiB', 'GiB', 'TiB' ], i = 0;

	n = Number(n) || 0;
	while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }

	return (i === 0 ? n : n.toFixed(1)) + ' ' + u[i];
}

/* --- the view ----------------------------------------------------------------- */

return view.extend({
	handleSave: null,
	handleSaveApply: null,
	handleReset: null,

	load: function () {
		return fetchStatus();
	},

	byName: function (name) {
		var ports = (this.data && this.data.ports) || [];

		for (var i = 0; i < ports.length; i++)
			if (ports[i].name === name)
				return ports[i];
		return null;
	},

	bySocket: function (sock) {
		var ports = (this.data && this.data.ports) || [];

		for (var i = 0; i < ports.length; i++)
			if (ports[i].socket === sock)
				return ports[i];
		return null;
	},

	/* all ports in numeric order (WAN, 1..8), whatever the backend order is */
	ordered: function () {
		var self = this;

		return ORDER.map(function (s) { return self.bySocket(s); })
			.filter(function (p) { return !!p; });
	},

	selectedPorts: function () {
		var self = this;

		return this.ordered().filter(function (p) { return self.selected[p.name]; });
	},

	toggle: function (name) {
		if (this.selected[name])
			delete this.selected[name];
		else
			this.selected[name] = true;
		this.redraw();
		this.updateForm();
	},

	/* --- rear panel --- */

	renderPanel: function () {
		var self = this;

		function socket(s, top) {
			var p = self.bySocket(s);

			if (!p)
				return E('div', {
					'class': 'axp-port absent' + (top ? ' top' : ''),
					'title': _('Socket %s: not present in this build').format(s)
				}, [
					E('div', { 'class': 'axp-jack' }, E('div', { 'class': 'axp-hole' })),
					E('div', { 'class': 'axp-num' }, s),
					E('div', { 'class': 'axp-if' }, '—'),
					E('div', { 'class': 'axp-spd' }, '')
				]);

			return E('div', {
				'class': 'axp-port ' + speedClass(p) + (s === 'WAN' ? ' wan' : '') +
					(top ? ' top' : '') + (self.selected[p.name] ? ' sel' : ''),
				'title': portTitle(p),
				'click': function () { self.toggle(p.name); }
			}, [
				E('div', { 'class': 'axp-jack' }, [
					E('span', { 'class': 'axp-led l' }),
					E('div', { 'class': 'axp-hole' })
				]),
				E('div', { 'class': 'axp-num' }, s),
				E('div', { 'class': 'axp-if' }, p.name),
				E('div', { 'class': 'axp-spd' },
					p.admin === 'down' ? _('off') : speedShort(p))
			]);
		}

		/* what a group is for, when all of its ports agree */
		function groupRole(g) {
			var roles = [];

			g.rows.forEach(function (row) {
				row.forEach(function (s) {
					var p = s && self.bySocket(s);
					if (p && roles.indexOf(roleLabel(p)) < 0)
						roles.push(roleLabel(p));
				});
			});
			return roles.length === 1 ? roles[0] : '';
		}

		/* E() does not flatten nested arrays - the groups go in as one list */
		return E('div', { 'class': 'axp-panel' }, [
			E('div', { 'class': 'axp-brand' }, 'Archer AX6000')
		].concat(PANEL.map(function (g) {
			return E('div', { 'class': 'axp-group' }, [
				E('div', { 'class': 'axp-gtitle' }, g.title),
				E('div', { 'class': 'axp-gports' }, g.rows.map(function (row, i) {
					return E('div', { 'class': 'axp-prow' }, row.map(function (s) {
						/* an empty place keeps a socket's size, so the rows line up
						 * the way they do on the case */
						return s ? socket(s, i === 0 && g.rows.length > 1)
							 : E('div', { 'class': 'axp-port axp-ghost' }, [
								E('div', { 'class': 'axp-jack' }),
								E('div', { 'class': 'axp-num' }, '0'),
								E('div', { 'class': 'axp-if' }, '-'),
								E('div', { 'class': 'axp-spd' }, '')
							 ]);
					}));
				})),
				E('div', { 'class': 'axp-grole' }, groupRole(g))
			]);
		})));
	},

	renderLegend: function () {
		return E('div', { 'class': 'axp-legend' }, [
			E('span', { 'style': '--c:#29b6f6' }, _('2.5 Gbit/s')),
			E('span', { 'style': '--c:#39d98a' }, _('1 Gbit/s')),
			E('span', { 'style': '--c:#ffb020' }, _('10/100 Mbit/s')),
			E('span', { 'style': '--c:#30353c' }, _('no link')),
			E('span', { 'style': '--c:#e5534b' }, _('disabled')),
			E('span', { 'class': 'axp-hint' }, _('Click sockets to pick ports for the settings below.'))
		]);
	},

	/* --- Port Setting: table --- */

	renderSettingTable: function () {
		var self = this, ports = this.ordered();

		if (!ports.length)
			return E('p', { 'class': 'cbi-value-description' },
				_('No Ethernet ports reported. Is /usr/sbin/ax6000-ports installed?'));

		return E('table', { 'class': 'table' }, [
			E('tr', { 'class': 'tr table-titles' }, [
				E('th', { 'class': 'th', 'rowspan': '2', 'style': 'width:28%' }, _('Port')),
				E('th', { 'class': 'th', 'rowspan': '2' }, _('Network')),
				E('th', { 'class': 'th', 'rowspan': '2' }, _('Status')),
				E('th', { 'class': 'th center', 'colspan': '2' }, _('Speed/Duplex')),
				E('th', { 'class': 'th center', 'colspan': '2' }, _('Flow Control'))
			]),
			E('tr', { 'class': 'tr table-titles axp-th2' }, [
				E('th', { 'class': 'th' }, _('Config')),
				E('th', { 'class': 'th' }, _('Actual')),
				E('th', { 'class': 'th' }, _('Config')),
				E('th', { 'class': 'th' }, _('Actual'))
			])
		].concat(ports.map(function (p) {
			/* a forced port that never came up is the case worth pointing at */
			var mismatch = p.cfg_speed && p.cfg_speed !== 'auto' && !p.link;

			return E('tr', {
				'class': 'tr axp-row' + (self.selected[p.name] ? ' axp-sel' : ''),
				'click': function () { self.toggle(p.name); }
			}, [
				E('td', { 'class': 'td', 'data-title': _('Port') }, [
					E('strong', {}, p.socket === 'WAN' ? _('WAN') : _('Port %s').format(p.socket)),
					' ', E('span', { 'style': 'opacity:.7' }, '(' + p.name + ')'),
					E('span', { 'class': 'axp-sub' }, chipLabel(p))
				]),
				E('td', { 'class': 'td', 'data-title': _('Network') }, roleLabel(p)),
				E('td', { 'class': 'td', 'data-title': _('Status') }, [
					E('span', { 'class': 'axp-dot ' + (p.admin === 'down' ? 'off' : (p.link ? 'up' : '')) }),
					statusLabel(p)
				]),
				E('td', { 'class': 'td', 'data-title': _('Config') }, cfgLabel(p)),
				E('td', { 'class': 'td' + (mismatch ? ' axp-warn' : ''), 'data-title': _('Actual') }, actLabel(p)),
				E('td', { 'class': 'td', 'data-title': _('Flow Control') }, flowCfgLabel(p)),
				E('td', { 'class': 'td', 'data-title': _('Actual') }, flowActLabel(p))
			]);
		})));
	},

	/* --- Port Statistics --- */

	renderStats: function () {
		var ports = this.ordered();

		/* data-title labels the cells when LuCI stacks the table on a phone */
		function num(v, title, bad) {
			return E('td', {
				'class': 'td' + (bad && Number(v) > 0 ? ' axp-bad' : ''),
				'data-title': title
			}, String(v));
		}

		return E('table', { 'class': 'table' }, [
			E('tr', { 'class': 'tr table-titles' }, [
				E('th', { 'class': 'th' }, _('Port')),
				E('th', { 'class': 'th' }, _('Status')),
				E('th', { 'class': 'th' }, _('Link Status')),
				E('th', { 'class': 'th' }, _('TxGoodPkt')),
				E('th', { 'class': 'th' }, _('TxBadPkt')),
				E('th', { 'class': 'th' }, _('RxGoodPkt')),
				E('th', { 'class': 'th' }, _('RxBadPkt')),
				E('th', { 'class': 'th' }, _('TX')),
				E('th', { 'class': 'th' }, _('RX'))
			])
		].concat(ports.map(function (p) {
			var s = p.stats;
			var head = [
				E('td', { 'class': 'td', 'data-title': _('Port') }, [
					E('strong', {}, p.socket === 'WAN' ? _('WAN') : _('Port %s').format(p.socket)),
					' ', E('span', { 'style': 'opacity:.7' }, '(' + p.name + ')')
				]),
				E('td', { 'class': 'td', 'data-title': _('Status') }, statusLabel(p)),
				E('td', { 'class': 'td', 'data-title': _('Link Status') }, actLabel(p))
			];

			/* The 53134 ports have no netdev to count on in this build; say so
			 * instead of printing zeros that read as "no traffic ever". */
			if (!s)
				return E('tr', { 'class': 'tr' }, head.concat([
					E('td', { 'class': 'td', 'colspan': '6', 'style': 'opacity:.6' },
						_('no counters - this port has no network device'))
				]));

			return E('tr', { 'class': 'tr' }, head.concat([
				num(s.tx_good, _('TxGoodPkt')), num(s.tx_bad, _('TxBadPkt'), true),
				num(s.rx_good, _('RxGoodPkt')), num(s.rx_bad, _('RxBadPkt'), true),
				E('td', { 'class': 'td', 'data-title': _('TX') }, fmtBytes(s.tx_bytes)),
				E('td', { 'class': 'td', 'data-title': _('RX') }, fmtBytes(s.rx_bytes))
			]));
		})));
	},

	/* --- a change waiting for confirmation (page reloaded, dialog gone) --- */

	renderPending: function () {
		var self = this, pend = words(this.data && this.data.pending);

		if (!pend.length || this.dialogOpen)
			return E('div');

		return E('div', { 'class': 'alert-message warning' }, [
			E('p', {}, _('Port changes waiting for confirmation: %s. They revert on their own unless kept.').format(pend.join(', '))),
			E('div', {}, [
				E('button', {
					'class': 'btn cbi-button-positive',
					'click': ui.createHandlerFn(this, function () {
						return fs.exec(BIN, [ 'confirm' ]).then(function () { return self.refresh(); });
					})
				}, _('Keep')),
				' ',
				E('button', {
					'class': 'btn',
					'click': ui.createHandlerFn(this, function () {
						return fs.exec(BIN, [ 'revert' ]).then(function () { return self.refresh(); });
					})
				}, _('Revert now'))
			])
		]);
	},

	redraw: function () {
		dom.content(this.panelBox, this.renderPanel());
		dom.content(this.settingBox, this.renderSettingTable());
		dom.content(this.statsBox, this.renderStats());
		dom.content(this.pendingBox, this.renderPending());
	},

	/* Who sits behind sockets 5 - 8, from the switch chip's own address table.
	 * Hidden when the backend has none to show (e.g. the DSA build). */
	refreshDevices: function () {
		var self = this;

		return fs.exec(BIN, [ 'arl' ]).then(function (r) {
			var d = {};

			try { d = JSON.parse((r && r.stdout) || '{}'); } catch (e) {}
			self.drawDevices(d.devices || []);
		}).catch(function () { self.drawDevices([]); });
	},

	drawDevices: function (list) {
		list.sort(function (a, b) {
			return (Number(a.socket) - Number(b.socket)) || (a.vid - b.vid) || (a.mac < b.mac ? -1 : 1);
		});
		dom.content(this.devBox, list.length ? [
			E('h3', {}, _('Devices on sockets 5 – 8')),
			E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr table-titles' }, [
					E('th', { 'class': 'th' }, _('Socket')),
					E('th', { 'class': 'th' }, _('MAC address')),
					E('th', { 'class': 'th' }, _('VLAN')),
					E('th', { 'class': 'th' }, _('Name')),
					E('th', { 'class': 'th' }, _('IP address'))
				])
			].concat(list.map(function (x) {
				return E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, '%s (%s)'.format(x.socket, x.port)),
					E('td', { 'class': 'td' }, x.mac),
					E('td', { 'class': 'td' }, x.vid ? String(x.vid) : '—'),
					E('td', { 'class': 'td' }, x.name || '—'),
					E('td', { 'class': 'td' }, x.ip || '—')
				]);
			})))
		] : '');
	},

	/* The test breaks the link, so it asks first. The result is polled for: the WAN
	 * takes up to 20 s, and the page's own connection may drop on the way. */
	cableAsk: function () {
		var self = this;
		var name = this.cableSel.value;

		if (!name)
			return;
		ui.showModal(_('Test cable'), [
			E('p', {}, name === 'wan' ?
				_('The WAN link and the internet drop for up to 20 seconds.') :
				_('The link on the selected socket drops for a few seconds. If this page goes through it, the page waits and carries on.')),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'btn', 'click': ui.hideModal }, _('Cancel')),
				' ',
				E('button', {
					'class': 'btn cbi-button-action',
					'click': function () {
						ui.hideModal();
						self.cableRun(name);
					}
				}, _('Test cable'))
			])
		]);
	},

	cableRun: function (name) {
		var self = this;

		this.cableBtn.disabled = true;
		dom.content(this.cableBox, E('p', {}, E('em', { 'class': 'spinning' }, _('Testing the cable…'))));
		return fs.exec(BIN, [ 'cable', name ]).then(function (r) {
			var d = {};

			try { d = JSON.parse((r && r.stdout) || '{}'); } catch (e) {}
			return d.error ? d : self.cableWait(40);
		}).catch(function () {
			return self.cableWait(40);
		}).then(function (d) {
			self.cableBtn.disabled = false;
			self.drawCable(d);
		});
	},

	cableWait: function (left) {
		var self = this;

		return new Promise(function (resolve) {
			window.setTimeout(resolve, 1000);
		}).then(function () {
			return fs.exec(BIN, [ 'cable-result' ]).catch(function () { return null; });
		}).then(function (r) {
			var d = null;

			try { d = JSON.parse((r && r.stdout) || ''); } catch (e) {}
			if (d && !d.running)
				return d;
			if (left <= 0)
				return { error: _('no result in time') };
			return self.cableWait(left - 1);
		});
	},

	drawCable: function (d) {
		var pairs = d.pairs || [];
		var label = {
			ok: _('OK'),
			open: _('Open'),
			short: _('Short within the pair'),
			cross: _('Short to another pair'),
			none: _('No result')
		};

		function all(f) { return pairs.length > 0 && pairs.every(f); }
		function isOpen(x) { return x.status === 'open'; }

		if (d.error) {
			dom.content(this.cableBox, E('p', { 'class': 'alert-message warning' },
				_('Cable test failed: %s').format(d.error)));
			return;
		}

		var note = all(isOpen) && all(function (x) { return x.cm === 0; }) ?
				_('Looks like no cable, or a very short one.') :
			all(isOpen) ?
				_('Looks like a cable with nothing answering at the other end.') :
			pairs.some(function (x) { return x.status === 'short' || x.status === 'cross'; }) ?
				_('Looks like a fault on the cable.') :
			all(function (x) { return x.status === 'ok'; }) ?
				_('Looks like a working cable.') : '';

		dom.content(this.cableBox, [
			E('p', {}, [
				E('strong', {}, d.socket === 'WAN' ? 'WAN' : _('Socket %s (%s)').format(d.socket, d.port)),
				': ', note
			]),
			E('table', { 'class': 'table' }, [
				E('tr', { 'class': 'tr table-titles' }, [
					E('th', { 'class': 'th' }, _('Pair')),
					E('th', { 'class': 'th' }, _('Status')),
					E('th', { 'class': 'th' }, _('Distance'))
				])
			].concat(pairs.map(function (x) {
				return E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td' }, x.pair),
					E('td', { 'class': 'td' }, label[x.status] || x.status),
					E('td', { 'class': 'td' }, x.cm < 0 ? '—' : '%.2f m'.format(x.cm / 100))
				]);
			}))),
			d.link ? E('p', {}, _('The link was up before the test, so the device at the other end may affect the distances.')) : ''
		]);
	},

	drawBuild: function () {
		var n = buildNote(this.data);

		dom.content(this.buildBox, n ? E('div', { 'class': 'alert-message ' + n[0] }, [
			E('strong', {}, n[1]), ' ', n[2]
		]) : '');
	},

	refresh: function () {
		var self = this;

		return fetchStatus().then(function (d) {
			self.data = d;
			self.drawBuild();
			self.redraw();
			self.updateForm(true);
		});
	},

	/* --- Port Setting: form --- */

	/* Rebuilds a select only when its choices changed: the page polls every few
	 * seconds, and replacing the options under an open drop-down closes it. */
	setOptions: function (sel, opts, keep) {
		var old = sel.value;
		var key = opts.map(function (o) { return o[0]; }).join(',');

		if (sel.getAttribute('data-opts') !== key) {
			dom.content(sel, opts.map(function (o) {
				return E('option', { 'value': o[0] }, o[1]);
			}));
			sel.setAttribute('data-opts', key);
		}
		sel.value = (keep && opts.some(function (o) { return o[0] === old; })) ? old : opts[0][0];
	},

	/* Options offered are the ones EVERY picked port can take; with a single
	 * port the form shows its current settings, as the TL-SG108E does. On a
	 * poll the choices are kept, so the form does not jump while being used. */
	updateForm: function (keep) {
		var ports = this.selectedPorts();
		var nochange = [ 'keep', _('— no change —') ];

		dom.content(this.chips, ports.length
			? ports.map(function (p) {
				return E('span', { 'class': 'axp-chip' },
					p.socket === 'WAN' ? _('WAN') : _('Port %s').format(p.socket));
			})
			: E('span', { 'class': 'axp-hint' }, _('Pick ports on the panel above or in the table below.')));

		var allAdmin = ports.length && ports.every(function (p) { return !!p.admin; });
		var allFlow = ports.length && ports.every(function (p) { return !!p.flow; });

		var speeds = SPEEDS.filter(function (s) {
			if (s[0] === 'auto')
				return true;
			var v = s[0].split('/');
			return ports.every(function (p) {
				return words(v[1] === 'half' ? p.supported_half : p.supported).indexOf(v[0]) >= 0;
			});
		}).map(function (s) { return [ s[0], s[1] ]; });

		this.setOptions(this.stSel, allAdmin
			? [ nochange, [ 'up', _('Enable') ], [ 'down', _('Disable') ] ] : [ nochange ], keep);
		this.setOptions(this.spSel, ports.length ? [ nochange ].concat(speeds) : [ nochange ], keep);
		this.setOptions(this.fcSel, allFlow
			? [ nochange, [ 'auto', _('Auto') ], [ 'on', _('On') ], [ 'off', _('Off') ] ] : [ nochange ], keep);

		if (ports.length === 1 && !keep) {
			var p = ports[0];

			if (allAdmin)
				this.stSel.value = (p.admin === 'down') ? 'down' : 'up';
			var cur = (!p.cfg_speed || p.cfg_speed === 'auto') ? 'auto'
				: p.cfg_speed + '/' + (p.cfg_duplex || 'full');
			if (speeds.some(function (s) { return s[0] === cur; }))
				this.spSel.value = cur;
			if (allFlow)
				this.fcSel.value = p.flow;
		}

		this.stSel.disabled = !allAdmin;
		this.fcSel.disabled = !allFlow;
		this.spSel.disabled = !ports.length;
		this.applyBtn.disabled = !ports.length;
	},

	/* Runs the chosen changes port by port. Speed and admin changes on ports
	 * with a netdev arm the backend's revert, so they end in the confirmation
	 * dialog; flow control cannot cost the link and applies directly. */
	applySettings: function () {
		var self = this, ports = this.selectedPorts();
		var st = this.stSel.value, sp = this.spSel.value, fc = this.fcSel.value;
		var cmds = [], armed = [];

		ports.forEach(function (p) {
			if (st !== 'keep' && p.admin && ((st === 'down') !== (p.admin === 'down'))) {
				cmds.push([ 'admin', p.name, st ]);
				armed.push(p.name);
			}
			if (sp !== 'keep') {
				var v = sp.split('/');
				cmds.push([ 'set', p.name, v[0] ].concat(v[1] ? [ v[1] ] : []));
				if (p.stats)
					armed.push(p.name);
			}
			if (fc !== 'keep' && p.flow && fc !== p.flow)
				cmds.push([ 'flow', p.name, fc ]);
		});

		if (!cmds.length) {
			ui.addNotification(null, E('p', _('Nothing to change.')), 'info');
			return Promise.resolve();
		}

		var errors = [];
		var chain = Promise.resolve();

		cmds.forEach(function (c) {
			chain = chain.then(function () {
				return fs.exec(BIN, c).then(function (r) {
					if (r && r.code !== 0)
						errors.push(c[1] + ': ' + ((r.stderr || '').trim() || _('failed')));
				});
			});
		});

		return chain.then(function () {
			if (errors.length)
				ui.addNotification(null, E('p', _('Some changes failed: %s').format(errors.join('; '))), 'error');

			armed = armed.filter(function (n, i) { return armed.indexOf(n) === i; });
			if (armed.length)
				self.confirmDialog(armed);
			return self.refresh();
		});
	},

	/* The backend reverts on its own unless confirmed. The dialog makes that
	 * visible; if the page cannot be reached any more, doing nothing is the
	 * correct outcome and the ports come back by themselves. */
	confirmDialog: function (names) {
		var self = this;
		var left = (this.data && this.data.revert_seconds) || 60;
		var counter = E('strong', {}, String(left));
		var timer;

		function stop() {
			if (timer) { clearInterval(timer); timer = null; }
			self.dialogOpen = false;
			ui.hideModal();
		}

		this.dialogOpen = true;
		timer = setInterval(function () {
			left--;
			counter.textContent = String(left);
			if (left <= 0) {
				stop();
				ui.addNotification(null, E('p',
					_('%s reverted automatically - the change was not confirmed.').format(names.join(', '))));
				self.refresh();
			}
		}, 1000);

		ui.showModal(_('Confirm port change'), [
			E('p', {}, _('Changed: %s.').format(names.join(', '))),
			E('p', {}, [
				_('If you can still read this, the change did no harm. It reverts on its own in '),
				counter,
				_(' seconds unless you keep it.')
			]),
			E('p', { 'class': 'alert-message warning' },
				_('Should the connection have dropped instead, simply wait - the ports return to their previous setting without any action.')),
			E('div', { 'class': 'right' }, [
				E('button', {
					'class': 'btn',
					'click': function () {
						stop();
						fs.exec(BIN, [ 'revert' ]).then(function () { return self.refresh(); });
					}
				}, _('Revert now')),
				' ',
				E('button', {
					'class': 'btn cbi-button-positive',
					'click': function () {
						stop();
						fs.exec(BIN, [ 'confirm' ]).then(function () {
							ui.addNotification(null, E('p', _('%s kept.').format(names.join(', '))), 'info');
							return self.refresh();
						});
					}
				}, _('Keep this setting'))
			])
		]);
	},

	render: function (data) {
		var self = this;

		this.data = data || {};
		this.selected = {};
		this.dialogOpen = false;

		this.buildBox = E('div');
		this.devBox = E('div', { 'class': 'cbi-section' });
		this.cableBox = E('div');
		this.cableSel = E('select', { 'class': 'cbi-input-select' }, this.ordered().map(function (p) {
			return E('option', { 'value': p.name },
				p.socket === 'WAN' ? 'WAN' : _('Socket %s (%s)').format(p.socket, p.name));
		}));
		this.cableBtn = E('button', {
			'class': 'btn cbi-button-action',
			'click': ui.createHandlerFn(this, 'cableAsk')
		}, _('Test cable'));
		this.panelBox = E('div');
		this.settingBox = E('div');
		this.statsBox = E('div');
		this.pendingBox = E('div');
		this.chips = E('div', { 'class': 'axp-chips' });
		this.stSel = E('select', { 'class': 'cbi-input-select' });
		this.spSel = E('select', { 'class': 'cbi-input-select' });
		this.fcSel = E('select', { 'class': 'cbi-input-select' });
		this.applyBtn = E('button', {
			'class': 'btn cbi-button-apply',
			'click': ui.createHandlerFn(this, 'applySettings')
		}, _('Apply'));

		var form = E('div', { 'class': 'axp-form' }, [
			E('div', { 'class': 'axp-field axp-ports-field' }, [
				E('label', {}, _('Ports')),
				this.chips,
				E('div', { 'class': 'axp-links' }, [
					E('a', { 'click': function () {
						self.ordered().forEach(function (p) { self.selected[p.name] = true; });
						self.redraw(); self.updateForm();
					} }, _('select all')),
					E('a', { 'click': function () {
						self.selected = {};
						self.redraw(); self.updateForm();
					} }, _('clear selection'))
				])
			]),
			E('div', { 'class': 'axp-field' }, [ E('label', {}, _('Status')), this.stSel ]),
			E('div', { 'class': 'axp-field' }, [ E('label', {}, _('Speed/Duplex')), this.spSel ]),
			E('div', { 'class': 'axp-field' }, [ E('label', {}, _('Flow Control')), this.fcSel ]),
			E('div', { 'class': 'axp-field' }, [ this.applyBtn ])
		]);

		this.redraw();
		this.drawBuild();
		this.updateForm();

		this.refreshDevices();
		poll.add(function () { return self.refreshDevices(); }, 15);
		poll.add(function () {
			return fetchStatus().then(function (d) {
				self.data = d;
				self.redraw();
				self.drawBuild();
				self.updateForm(true);
			});
		}, POLL_SECONDS);

		return E('div', { 'class': 'axp' }, [
			E('style', {}, CSS),
			E('h2', {}, _('Ports')),
			E('div', { 'class': 'cbi-map-descr' },
				_('Ethernet sockets numbered as printed on the case. Pick ports on the panel or in the table, choose the settings and press Apply. Speed and status changes undo themselves after 60 seconds unless confirmed, so a mistake on the port you are connected through cannot lock you out.')),
			this.buildBox,
			this.pendingBox,
			E('div', { 'class': 'cbi-section' }, [
				this.panelBox,
				this.renderLegend()
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('Port Setting')),
				form,
				this.settingBox
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('Port Statistics')),
				this.statsBox,
				E('div', { 'class': 'axp-buttons' }, [
					E('button', {
						'class': 'btn cbi-button',
						'click': ui.createHandlerFn(this, 'refresh')
					}, _('Refresh')),
					' ',
					E('button', {
						'class': 'btn cbi-button-reset',
						'click': ui.createHandlerFn(this, function () {
							return fs.exec(BIN, [ 'clear' ]).then(function () { return self.refresh(); });
						})
					}, _('Clear'))
				])
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('h3', {}, _('Cable Test')),
				E('p', { 'class': 'alert-message warning' },
					_('Experimental, not proven yet: the results still need testing and proof with new cables of known length, so treat them only as a hint.')),
				E('div', { 'class': 'axp-form' }, [
					E('div', { 'class': 'axp-field' }, [ E('label', {}, _('Port')), this.cableSel ]),
					E('div', { 'class': 'axp-field' }, [ this.cableBtn ])
				]),
				this.cableBox
			]),
			this.devBox
		]);
	}
});
