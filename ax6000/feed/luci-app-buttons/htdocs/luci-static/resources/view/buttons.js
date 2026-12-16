// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require form';
'require uci';

/* Thin GUI over /etc/config/buttons. /etc/rc.button/dispatch re-reads that file on
   every press, so Save & Apply is enough - nothing to restart.

   The action list is a fixed dropdown ON PURPOSE. An earlier version had a "custom"
   action with a free-text shell command that dispatch ran through `eval` as root.
   This router has no root password, so that field handed arbitrary root code
   execution to anyone who reached LuCI. Removed 2026-08-24 (task #64). To add a
   capability, add a named case to /etc/rc.button/dispatch and list it here. */

var ACTIONS = [
	[ 'none',         _('Nothing') ],
	[ 'reset',        _('Reset (short press = reboot, hold 5s = factory reset)') ],
	[ 'reboot',       _('Reboot') ],
	[ 'wifi',         _('WiFi on/off (toggle)') ],
	[ 'wifi_on',      _('WiFi on') ],
	[ 'wifi_off',     _('WiFi off') ],
	[ 'wifi_restart', _('Restart WiFi') ],
	[ 'leds',         _('LEDs on/off (night mode)') ]
];

return view.extend({
	load: function() {
		return uci.load('buttons');
	},

	render: function() {
		var m, s, o, i;

		m = new form.Map('buttons', _('Buttons'),
			_('Choose what each physical button does. The action runs when the button is ' +
			  'RELEASED, so a press can still be abandoned by holding the button and walking ' +
			  'away from it. Changes take effect on the next press - nothing restarts.') + ' ' +
			_('All four buttons on this board are listed. The "Power" switch on the spec ' +
			  'sheet is not one of them - it cuts power in hardware and the system never ' +
			  'sees it.') + ' ' +
			_('WPS: with no action assigned here the WPS button pairs devices - a press ' +
			  'opens a two-minute WPS push-button window on the main WiFi networks (WPS ' +
			  'enabled in their settings; PIN pairing stays off). Giving it an action here ' +
			  'takes the button over and WPS pairing is no longer started by it.'));

		s = m.section(form.GridSection, 'button');
		s.addremove = false;
		s.anonymous = false;
		s.nodescriptions = true;

		o = s.option(form.Flag, 'enabled', _('Enabled'),
			_('Off = the button is ignored entirely. The press is still written to the ' +
			  'system log, so a button can be identified with: logread -f | grep button'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.ListValue, 'action', _('Action'));
		for (i = 0; i < ACTIONS.length; i++)
			o.value(ACTIONS[i][0], ACTIONS[i][1]);
		o.default = 'none';
		o.rmempty = false;

		/* A config written by an older image can still carry action='custom'. dispatch
		   ignores unknown actions, but the dropdown would silently show the first entry
		   and a plain Save would rewrite it - so say what happened instead. */
		o.cfgvalue = function(section_id) {
			var v = uci.get('buttons', section_id, 'action');

			if (v == 'custom')
				return 'none';

			return v;
		};

		o.description = _('"Custom command" was removed for security: it ran a shell ' +
			'command from this page as root, and this router has no root password. ' +
			'A button still set to it does nothing and shows as "Nothing" here.');

		return m.render();
	}
});
