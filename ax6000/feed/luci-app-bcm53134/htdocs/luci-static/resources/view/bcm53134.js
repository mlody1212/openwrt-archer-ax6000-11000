// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require form';
'require uci';
'require fs';
'require ui';

/* Thin GUI over /etc/config/bcm53134 (per-port 802.1Q on the cascaded BCM53134,
   LAN5-LAN8). Save & Apply commits uci and reloads /etc/init.d/bcm53134 (no reboot). */

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('bcm53134'),
			/* the uplink: "sw" in images that give SF2 port 7 to the 53134
			 * instead of the WAN SerDes, "rnr0" through the Runner */
			L.resolveDefault(fs.stat('/sys/class/net/sw'), null),
			L.resolveDefault(fs.stat('/sys/class/net/rnr0'), null)
		]);
	},

	render: function(data) {
		var m, s, o;
		var trunk = (data && data[1]) ? 'sw' : ((data && data[2]) ? 'rnr0' : null);
		var uplink = trunk || 'sw';

		m = new form.Map('bcm53134', _('Switch LAN5-8 (BCM53134)'),
			_('Per-port VLAN for the cascaded BCM53134 (LAN5-LAN8). ' +
			  'Ports sharing a VLAN form one L2 network; different VLANs are isolated. ' +
			  'The native VLAN stays untagged on the uplink (main LAN via the "%s" device); ' +
			  'every other VLAN egresses tagged as %s.&lt;vid&gt; — create a matching interface/network for it. ' +
			  'Changes apply live (no reboot). The sockets on the case run the other way round: ' +
			  'socket 5 = lan8 (chip port 3), 6 = lan7, 7 = lan6, 8 = lan5 (chip port 0).').format(uplink, uplink));

		/* ---------------- global ---------------- */
		s = m.section(form.NamedSection, 'globals', 'globals', _('Global'));
		s.addremove = false;

		o = s.option(form.Flag, 'enabled', _('Enable'),
			_('Apply this configuration to the chip at boot and on reload.'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'vlan', _('Per-port VLAN (802.1Q)'),
			_('Off = flat (all LAN5-8 in one L2 domain, identical to the default). ' +
			  'On = per-port VLAN by PVID below.'));
		o.default = '0';
		o.rmempty = false;

		o = s.option(form.Value, 'native', _('Native VLAN'),
			_('VLAN left untagged on the uplink — usually the main LAN. Default 1.'));
		o.datatype = 'range(1,4094)';
		o.default = '1';
		o.depends('vlan', '1');

		o = s.option(form.Flag, 'filter', _('Strict ingress filtering'),
			_('Drop frames whose VLAN is not permitted on the ingress port. ' +
			  'Isolation already works without it (via VLAN membership); enable only for hard 802.1Q filtering.'));
		o.default = '0';
		o.depends('vlan', '1');

		o = s.option(form.Button, '_reload', _('Apply to switch'),
			_('Re-run the 53134 configuration now (reads the committed config). ' +
			  'Save &amp; Apply already does this automatically.'));
		o.inputtitle = _('Reload 53134');
		o.inputstyle = 'apply';
		o.onclick = function() {
			return fs.exec('/etc/init.d/bcm53134', ['reload']).then(function() {
				ui.addNotification(null, E('p', _('BCM53134 reloaded.')), 'info');
			}).catch(function(e) {
				ui.addNotification(null, E('p', _('Reload failed: %s').format(e.message)));
			});
		};

		/* ---------------- per-port ---------------- */
		s = m.section(form.GridSection, 'port', _('Ports (LAN5-LAN8)'),
			_('PVID = the VLAN assigned to untagged traffic on that port. ' +
			  'Same PVID on several ports = they share a network; different PVIDs = isolated.'));
		s.anonymous = true;
		s.addremove = false;
		s.sortable = false;

		/* The case numbers these sockets opposite to the chip ports, measured
		 * with a cable per socket (docs/PORTY-MAPOWANIE.md). */
		o = s.option(form.DummyValue, '_socket', _('Socket'));
		o.cfgvalue = function(section_id) {
			return { lan5: '8', lan6: '7', lan7: '6', lan8: '5' }[
				uci.get('bcm53134', section_id, 'name')] || '?';
		};

		o = s.option(form.DummyValue, 'name', _('Interface'));

		o = s.option(form.DummyValue, 'dev', _('53134 port'));

		/* Labelled "Link" until 2026-08-24, which was simply wrong: this is a
		 * uci flag that powers the port's PHY up or down (the power-down bit of
		 * its BMCR, /etc/init.d/bcm53134), not a readout of whether a cable is
		 * plugged in. Anyone reading "Link" would take an unticked box as "no
		 * cable" when it actually means "this port is switched off" - and
		 * ticking it to investigate would change the hardware.
		 * Live link state belongs in the Ports page, which reads it from the
		 * chip's LINK_STAT register. */
		o = s.option(form.Flag, 'enabled', _('Enabled'),
			_('Powers the port on. Unticking it shuts the PHY down - this is a setting, not a link indicator.'));
		o.default = '1';
		o.editable = true;

		o = s.option(form.Value, 'tagged', _('Tagged VLANs'),
			_('VLANs this port also carries with their tag kept, separated by spaces: a trunk to an access point or a second switch. The VLAN (PVID) stays untagged. Needs Per-port VLAN on.'));
		o.placeholder = _('none');
		o.rmempty = true;
		o.editable = true;
		o.validate = function(section_id, value) {
			var bad = String(value || '').split(/\s+/).filter(function(v) {
				return v !== '' && !(/^\d+$/.test(v) && +v >= 1 && +v <= 4094);
			});
			return bad.length ? _('Expecting VLAN numbers 1 to 4094, separated by spaces') : true;
		};

		o = s.option(form.Value, 'pvid', _('VLAN (PVID)'));
		o.datatype = 'range(1,4094)';
		o.default = '1';
		o.editable = true;

		o = s.option(form.Flag, 'protected', _('Isolated'),
			_('Isolated ports cannot reach each other, only the other ports and the router.'));
		o.default = '0';
		o.editable = true;

		[
			[ 'storm', _('Storm limit'), _('Mb/s of incoming broadcast, unknown multicast and unknown unicast; the rest is dropped. Meant to limit a storm, e.g. from a cable loop on this socket.') ],
			[ 'rate_in', _('Limit in'), _('Mb/s of all traffic coming in; the rest is dropped, so TCP can stay below the limit.') ],
			[ 'rate_out', _('Limit out'), _('Mb/s of all traffic going out; the rest is queued.') ]
		].forEach(function(l) {
			o = s.option(form.Value, l[0], l[1], l[2]);
			o.datatype = 'range(1,1000)';
			o.placeholder = _('off');
			o.rmempty = true;
			o.editable = true;
		});

		return m.render().then(function(node) {
			if (!trunk) {
				var d = node.querySelector('.cbi-map-descr');
				var warn = E('div', { 'class': 'alert-message warning' }, [
					E('strong', {}, _('LAN5-8 carry no traffic in this image.')), ' ',
					_('SF2 port 7 serves the 2.5G WAN here, and the Runner driver is not running, so these sockets are not connected to the router. Settings are still stored and written to the chip. WAN and LAN5-8 together need the Runner driver (bcm4908-rdp).')
				]);
				if (d)
					d.parentNode.insertBefore(warn, d.nextSibling);
				else
					node.insertBefore(warn, node.firstChild);
			}
			return node;
		});
	},

	handleSaveApply: function(ev, mode) {
		return this.handleSave(ev).then(function() {
			return ui.changes.apply(mode == '0');
		}).then(function() {
			return fs.exec('/etc/init.d/bcm53134', ['reload']).catch(function() {});
		});
	}
});
