// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require form';
'require fs';
'require ui';
'require uci';

var COLORS = [
	[ '0x00', 'Off' ],
	[ '0x01', 'Blue' ],
	[ '0x02', 'Red' ],
	[ '0x03', 'Orange' ],
	[ '0x04', 'Ring animation #1' ],
	[ '0x05', 'Ring animation #2' ],
	[ '0x06', 'Ring animation #3' ],
	[ '0x07', 'Ring animation #4' ],
	[ '0x09', 'Red, blinking' ]
];

var STATES = {
	boot: _('Booting'), checking: _('Checking internet'), ok: _('Online'),
	nointernet: _('No internet'), error: _('Serious fault')
};

function colourName(b) {
	for (var i = 0; i < COLORS.length; i++)
		if (COLORS[i][0] === b)
			return _(COLORS[i][1]);
	return b || '?';
}

return view.extend({
	/* what the LED shows right now: led-monitor writes the state it set to
	 * /tmp/led_state, a fault reason sits in /tmp/led_error */
	load: function() {
		return Promise.all([
			L.resolveDefault(fs.read('/tmp/led_state'), ''),
			L.resolveDefault(fs.read('/tmp/led_error'), ''),
			uci.load('ledcenter')
		]);
	},

	renderNow: function(state, err) {
		var night = uci.get('ledcenter', 'globals', 'night_off') === '1';
		var on = uci.get('ledcenter', 'globals', 'enabled') !== '0';
		var text;

		if (!on)
			text = _('LEDs are disabled.');
		else if (night)
			text = _('Night mode: every LED is dark.');
		else if (STATES[state])
			text = _('%s - %s').format(STATES[state],
				colourName(uci.get('ledcenter', state, 'byte')));
		else
			text = _('unknown - the LED monitor has not reported yet');

		return E('div', { 'class': 'alert-message ' + (state === 'error' ? 'warning' : 'notice') }, [
			E('strong', {}, _('LED now: ')), text,
			(state === 'error' && err) ? E('div', { 'style': 'margin-top:4px' },
				_('Reason: %s').format(err)) : ''
		]);
	},

	render: function(data) {
		var m, s, o, self = this;
		var state = ((data && data[0]) || '').trim();
		var err = ((data && data[1]) || '').trim();

		m = new form.Map('ledcenter', _('LEDs (AX6000)'),
			_('The RGB LED controller is an i2c chip at address 0x10 on the BSC bus, driven by a ' +
			  'single status byte that selects a colour or an animation. Assign a colour to each ' +
			  'system state below and preview it on the hardware.'));

		s = m.section(form.NamedSection, 'globals', 'ledcenter', _('General'));
		s.addremove = false;

		o = s.option(form.Flag, 'enabled', _('Enable LEDs'));
		o.default = '1'; o.rmempty = false;

		o = s.option(form.Flag, 'night_off', _('Night mode'), _('Keep every LED dark'));
		o.default = '0';

		o = s.option(form.Value, 'interval', _('Internet check interval (s)'));
		o.datatype = 'uinteger'; o.default = '20';

		o = s.option(form.Value, 'check_hosts', _('Ping hosts'),
			_('Used to decide whether the internet is reachable'));
		o.default = '1.1.1.1 8.8.8.8';

		o = s.option(form.Value, 'temp_alert', _('Temperature alarm threshold (°C)'),
			_('Above this SoC temperature the LEDs switch to the serious-fault state (red, blinking).'));
		o.datatype = 'range(50,130)'; o.default = '100';

		function stateSection(secname, title, hint) {
			var ss = m.section(form.NamedSection, secname, 'state', title, hint);
			ss.addremove = false;

			var b = ss.option(form.ListValue, 'byte', _('Colour / animation'));
			COLORS.forEach(function(c) { b.value(c[0], c[1] + ' (' + c[0] + ')'); });

			var t = ss.option(form.Button, '_test', _('Preview'));
			t.inputtitle = _('Show now');
			t.inputstyle = 'apply';
			t.onclick = ui.createHandlerFn(this, function(section_id, ev) {
				var opt = this.map.lookupOption('byte', section_id);
				var val = (opt && opt[0]) ? opt[0].formvalue(section_id) : null;
				if (!val) return;
				return fs.exec('/usr/bin/led-ax6000', [ val ]).then(function() {
					ui.addNotification(null, E('p', _('Sent %s to the LED controller (0x10)').format(val)), 'info');
				}).catch(function(e) {
					ui.addNotification(null, E('p', _('Failed: %s').format(e)), 'error');
				});
			});
		}

		stateSection('boot',       _('Booting'),               _('Shown during startup, before the network state is known.'));
		stateSection('checking',   _('Checking internet'),     _('Brief flash whenever the connection state changes.'));
		stateSection('ok',         _('Online'),                _('The internet is reachable.'));
		stateSection('nointernet', _('No internet'),           _('The link is up but the internet cannot be reached.'));
		stateSection('error',      _('Serious fault'),         _('Triggered by the /tmp/led_error file - temperature monitor, watchdog, or any other fault.'));

		return m.render().then(function(node) {
			var d = node.querySelector('.cbi-map-descr');
			var now = self.renderNow(state, err);

			if (d)
				d.parentNode.insertBefore(now, d.nextSibling);
			else
				node.insertBefore(now, node.firstChild);
			return node;
		});
	},

	handleSaveApply: function(ev, mode) {
		return this.super('handleSaveApply', [ ev, mode ]).then(function() {
			return fs.exec('/etc/init.d/led-ax6000', [ 'reload' ]);
		});
	}
});
