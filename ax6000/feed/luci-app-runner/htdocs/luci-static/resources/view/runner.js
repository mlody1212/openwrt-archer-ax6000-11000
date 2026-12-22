// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require dom';
'require fs';
'require poll';
'require form';

/*
 * The Runner, the packet processor of the BCM4908 (kmod-bcm4908-rdp): its state from the driver and its settings
 * (/etc/config/bcm4908-rdp). The guard of its memory and its checks are on the page of the long-run logger.
 */

var HELPER = '/usr/libexec/luci-runner';

/* the reasons of a reset by the watchdog, bits of last_reason (rdp_main.c) */
var REASONS = [
	[ 0x01, _('its memory changed') ],
	[ 0x02, _('a core did not answer') ],
	[ 0x04, _('frames stopped') ],
	[ 0x08, _('a core ran without frames') ],
	[ 0x10, _('frame buffers ran out') ],
	[ 0x20, _('frames of the CPU went nowhere') ],
	[ 0x40, _('the TX completions of a radio stopped') ],
	[ 0x80, _('the last restart had failed') ]
];

function readState() {
	return fs.exec(HELPER).then(function(r) {
		var st = {};

		((r && r.stdout) || '').split('\n').forEach(function(l) {
			var i = l.indexOf('=');

			if (i > 0)
				st[l.substr(0, i)] = l.substr(i + 1);
		});
		return st;
	}).catch(function() {
		return {};
	});
}

function reasons(hex) {
	var v = parseInt(hex, 16), out = [];

	if (!v)
		return _('none');
	REASONS.forEach(function(r) {
		if (v & r[0])
			out.push(r[1]);
	});
	return out.join(', ') || hex;
}

function row(label, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, [ label ]),
		E('td', { 'class': 'td left' }, [ String(value) ])
	]);
}

function radio(st, i, name) {
	if (st.wifi_supported !== '1')
		return null;
	return row(name, st['wifi' + i + '_on'] === '1'
		? _('through the Runner, %s connections in its flowrings').format(st['wifi' + i + '_rings_runner'] || '0')
		: _('through the CPU'));
}

var last = null;

function stateTable(st) {
	var now = Date.now(), rate = '-';

	if (st.loaded !== '1') {
		last = null;
		if (st.module !== '1')
			return E('p', {}, [ _('The driver of the Runner is not loaded: everything goes through the CPU.') ]);
		return E('p', {}, [
			_('The Runner is off: its microcode is not in /lib/firmware/%s (%s of 8 files there), or it did not come up. Everything goes through the CPU and the WAN socket works on the switch; sockets 5-8 work only with the Runner. The microcode cannot come with the image: put it into that directory and restart the router.')
				.format(st.fwdir || 'rdp', st.fw_files || '0')
		]);
	}
	if (last && st.cpu_frames !== undefined && now > last.t)
		rate = Math.max(0, Math.round((st.cpu_frames - last.cpu) * 1000 / (now - last.t))) + ' /s';
	last = { t: now, cpu: +st.cpu_frames || 0 };

	return E('table', { 'class': 'table' }, [
		row(_('State'), st.gave_up === '1'
			? _('given up by the watchdog: the LAN and the radios through the CPU, it tries again later')
			: _('running')),
		row(_('Resets by the watchdog'), st.resets || '0'),
		row(_('Reason of the last one'), reasons(st.last_reason || '0')),
		row(_('WAN socket'), st.wan_on_runner === '1'
			? _('on the Runner (sockets 5-8 on port 7 of the switch)')
			: _('on the switch (sockets 5-8 off)')),
		row(_('LAN through the Runner'), st.lan_conduit === '1' ? _('yes') : _('no')),
		row(_('Connections in hardware'), st.sqm
			? _('none: SQM on %s needs to see the frames, so the connections go through the CPU').format(st.sqm)
			: (st.flows || '0')),
		row(_('Upload limit (experimental)'), +st.upload_kbps
			? _('%s Mbit/s, a queue of %s frames').format((st.upload_kbps / 1000).toFixed(1), st.upload_queue || '-')
			: _('none')),
		row(_('Frames through the CPU'), rate),
		row(_('Free frame buffers'), st.fpm_free || '-'),
		row(_('Memory taken since the start'), (st.mem_growth_mb || '0') + ' MB'),
		row(_('Wi-Fi through the Runner'), st.wifi_supported === '1'
			? _('possible; connections back to the CPU for mixed DSCP: %s').format(st.flows_wifi_mixed || '0')
			: _('not in this kernel')),
		radio(st, 0, _('5 GHz')),
		radio(st, 1, _('2.4 GHz'))
	].filter(function(e) { return e; }));
}

return view.extend({
	load: function() {
		return readState();
	},

	render: function(st) {
		var box = E('div', {}, [ stateTable(st) ]), m, s, o;

		m = new form.Map('bcm4908-rdp', _('Runner'),
			_('Forwarding of routed connections in hardware by the packet processor of the BCM4908, with the firewall deciding as before. The first frames of every connection go through the CPU.'));

		s = m.section(form.NamedSection, 'main', 'runner', _('Settings'));

		o = s.option(form.Flag, 'enabled', _('Runner'), _('Forwarding in hardware. With the WAN socket on the Runner, off keeps the driver for the WAN and turns off the hardware offload of the firewall at once; otherwise it takes effect at the next start of the router.'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'lan', _('LAN through the Runner'), _('Takes effect at the next start of the router.'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.ListValue, 'wifi', _('Wi-Fi through the Runner'),
			_('Changes at once. Gains nothing while the network marks the frames of one connection with different DSCP: such connections go back to the CPU.'));
		o.value('0', _('off'));
		o.value('1', _('5 GHz'));
		o.value('2', _('2.4 GHz'));
		o.value('3', _('both'));
		o.default = '0';
		if (st.wifi_supported !== '1')
			o.readonly = true;

		o = s.option(form.Value, 'wifi_mixed_tos_pct', _('Back to the CPU at mixed DSCP (%)'),
			_('A connection to Wi-Fi with more of its frames than this of another DSCP goes back to the CPU as a whole. 0 never.'));
		o.datatype = 'range(0,100)';
		o.placeholder = '5';

		o = s.option(form.Value, 'upload_kbps', _('Upload limit (kbit/s, experimental)'),
			_('Everything sent to the WAN, kept by the Runner without the CPU; changes at once. A little below the upload speed of the line (90-95 %) keeps the queue in the router, where it is short, if the ping grows while sending. 0 none. Experimental: should the Runner restart with a limit set, the limit is left off (see the system log). SQM (cake) on the WAN or a LAN socket turns the forwarding in hardware off instead.'));
		o.datatype = 'range(0,2097000)';
		o.placeholder = '0';

		poll.add(function() {
			return readState().then(function(st) {
				dom.content(box, stateTable(st));
			});
		}, 5);

		return m.render().then(function(formEl) {
			return E('div', {}, [
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('State') ]), box ]),
				formEl,
				E('div', { 'class': 'cbi-section' }, [
					E('p', {}, [ _('The guard of its memory and its checks: '),
						E('a', { 'href': L.url('admin/status/rejestrator') }, [ _('Long-run logger') ]) ])
				])
			]);
		});
	}
});
