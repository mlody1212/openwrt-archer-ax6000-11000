'use strict';
'require view';
'require fs';
'require poll';
'require ui';

// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
// SPDX-License-Identifier: Apache-2.0
//
// The system log with the addresses hidden: what logread shows, through the same filter the
// long-run logger uses for system.log on the stick (MAC -> per-boot alias, IP -> "IPv4"/"IPv6",
// DNS queries left out). Both can be turned off here, and so can the query log of dnsmasq.

var HELPER = '/usr/libexec/luci-rejestrator';
var CTL = '/usr/libexec/luci-rejestrator-ctl';

return view.extend({
	hide: true,
	dns: false,

	load: function() {
		return fs.exec_direct(HELPER, [ 'dnslog' ]).catch(function() { return '0'; });
	},

	fetch: function() {
		return fs.exec_direct(HELPER, [ 'syslog', this.hide ? '1' : '0', this.dns ? '1' : '0' ])
			.catch(function(e) { return _('Unable to read the log: %s').format(e.message); });
	},

	update: function(text) {
		var ta = document.getElementById('rejestrator-syslog');
		if (!ta)
			return;
		var atEnd = ta.scrollTop + ta.clientHeight >= ta.scrollHeight - 20;
		var lines = (text || '').trim().split(/\n/);
		ta.rows = Math.min(Math.max(lines.length, 10), 40);
		ta.value = lines.join('\n');
		if (atEnd)
			ta.scrollTop = ta.scrollHeight;
	},

	refresh: function() {
		return this.fetch().then(L.bind(this.update, this));
	},

	render: function(dnslog) {
		var self = this;
		var dnsOn = String(dnslog).trim() === '1';

		var hideBox = E('input', { 'type': 'checkbox', 'checked': 'checked', 'id': 'rejestrator-hide' });
		var dnsBox = E('input', { 'type': 'checkbox', 'id': 'rejestrator-dns' });
		hideBox.addEventListener('change', function() { self.hide = hideBox.checked; self.refresh(); });
		dnsBox.addEventListener('change', function() { self.dns = dnsBox.checked; self.refresh(); });

		var dnsState = E('span', {}, dnsOn ? _('on') : _('off'));
		var dnsButton = E('button', { 'class': 'btn cbi-button' }, dnsOn ? _('Turn off') : _('Turn on'));
		dnsButton.addEventListener('click', function() {
			var on = dnsState.textContent !== _('on');
			dnsButton.disabled = true;
			return fs.exec_direct(CTL, [ 'dnslog', on ? 'on' : 'off' ]).then(function() {
				dnsState.textContent = on ? _('on') : _('off');
				dnsButton.textContent = on ? _('Turn off') : _('Turn on');
			}).catch(function(e) {
				ui.addNotification(null, E('p', e.message), 'error');
			}).finally(function() {
				dnsButton.disabled = false;
			});
		});

		poll.add(L.bind(this.refresh, this), 5);

		return E([], [
			E('h2', {}, _('System Log without addresses')),
			E('div', { 'class': 'cbi-map-descr' },
				_('What the system log shows, filtered like system.log of the long-run logger: a device as an alias such as dev-1a2b (the same until the router restarts), an address as "IPv4"/"IPv6", and without the DNS queries. The tab "System Log" shows everything as it is.')),
			E('div', { 'class': 'cbi-section' }, [
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title', 'for': 'rejestrator-hide' }, _('Hide MAC and IP addresses')),
					E('div', { 'class': 'cbi-value-field' }, hideBox)
				]),
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title', 'for': 'rejestrator-dns' }, _('Show DNS queries')),
					E('div', { 'class': 'cbi-value-field' }, dnsBox)
				]),
				E('div', { 'class': 'cbi-value' }, [
					E('label', { 'class': 'cbi-value-title' }, _('dnsmasq logs every DNS query')),
					E('div', { 'class': 'cbi-value-field' }, [ dnsState, ' ', dnsButton,
						E('div', { 'class': 'cbi-value-description' },
							_('The same switch as "Log queries" in Network → DHCP and DNS. Off: no queries in the system log at all.')) ])
				])
			]),
			E('textarea', {
				'id': 'rejestrator-syslog',
				'style': 'width:100%; font-family:monospace; font-size:12px',
				'readonly': 'readonly',
				'wrap': 'off',
				'rows': 20
			}, [ _('Loading…') ])
		]);
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
