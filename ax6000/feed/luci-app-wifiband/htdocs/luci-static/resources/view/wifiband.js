// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require form';
'require network';

/* Per-device band pinning (task #75): a form for /etc/config/wifiband.

   /usr/sbin/ax6000-bandpin does the work and the wifiband service re-applies it
   every 'interval' seconds. A pinned device is first asked to move with an
   802.11v BSS transition request (ax6000-btm); a device that does not follow is
   then refused on the other band through hostapd's ban list, so with one shared
   SSID it settles on its band by itself. Saving restarts the service through the
   procd reload trigger on the wifiband config. */

return view.extend({
	load: function() {
		return network.getHostHints();
	},

	render: function(hosts) {
		var m, s, o;

		m = new form.Map('wifiband', _('WiFi band pinning'),
			_('Keeps chosen devices on one band (2.4 GHz or 5 GHz) while both bands share one network name. A device is first asked to move (802.11v); one that does not follow is refused on the other band until it joins the chosen one.'));

		s = m.section(form.NamedSection, 'global', 'wifiband', _('Settings'));

		o = s.option(form.Flag, 'enabled', _('Enable band pinning'),
			_('Off by default: moving a device makes it reconnect once.'));
		o.rmempty = false;

		o = s.option(form.Value, 'interval', _('Refresh interval'),
			_('Seconds between re-applying the pins (they are lost when the WiFi restarts).'));
		o.datatype = 'range(60,3600)';
		o.placeholder = '600';

		s = m.section(form.GridSection, 'device', _('Devices'));
		s.addremove = true;
		s.anonymous = true;
		s.nodescriptions = true;

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.default = o.enabled;
		o.editable = true;
		o.rmempty = false;

		o = s.option(form.Value, 'name', _('Name'));

		o = s.option(form.Value, 'mac', _('MAC address'));
		o.datatype = 'macaddr';
		o.rmempty = false;
		hosts.getMACHints(false).forEach(function(hint) {
			o.value(hint[0], hint[1] ? '%s (%s)'.format(hint[0], hint[1]) : hint[0]);
		});

		o = s.option(form.ListValue, 'band', _('Keep on'));
		o.value('5g', '5 GHz');
		o.value('2g', '2.4 GHz');
		o.default = '5g';

		return m.render();
	}
});
