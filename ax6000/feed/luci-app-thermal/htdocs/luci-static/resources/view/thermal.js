// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require fs';
'require poll';

function fmt(c) {
	return (c === null || c === undefined) ? '—' : (c + ' °C');
}

function tempColor(c, max, crit) {
	if (c === null || c === undefined) return 'inherit';
	if (crit != null && c >= crit) return '#e00000';
	if (max  != null && c >= max)  return '#e88000';
	if (c >= 80)                   return '#ffaa00';
	return '#22aa22';
}

function renderCpu(d) {
	var c = (d && d.cpu) ? d.cpu : {};
	var color = tempColor(c.c, c.max, c.crit);
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, _('CPU / SoC (BCM4908)')),
		E('table', { 'class': 'table' }, [
			E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left', 'width': '40%' }, _('Temperature')),
				E('td', { 'class': 'td', 'style': 'font-size:1.5em;font-weight:bold;color:' + color },
					fmt(c.c))
			]),
			E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left' }, _('Warning threshold')),
				E('td', { 'class': 'td' }, fmt(c.max))
			]),
			E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left' }, _('Critical threshold (reset)')),
				E('td', { 'class': 'td' }, fmt(c.crit))
			])
		])
	]);
}

function renderWifi(d) {
	var list = (d && d.wifi) ? d.wifi : [];
	var body;
	if (!list.length) {
		body = E('p', { 'class': 'cbi-value-description' },
			_('No readings: the WiFi radios (BCM43684) do not answer right now.'));
	} else {
		body = [
			E('table', { 'class': 'table' }, list.map(function(r) {
				return E('tr', { 'class': 'tr' }, [
					E('td', { 'class': 'td left', 'width': '40%' }, r.name || _('radio')),
					E('td', { 'class': 'td', 'style': 'font-weight:bold' }, fmt(r.c))
				]);
			})),
			list.some(function(r) { return r.asleep; }) ?
				E('p', { 'class': 'cbi-value-description' },
					_('A radio with no WiFi on it sleeps, so while this page is open it is woken for about a second once a minute to read it. Its chip is cooler than in use.')) : ''
		];
	}
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, _('WiFi radios'))
	].concat(body));
}

/* WAN PHY (BCM54991E 2.5G), read through its firmware's command handler
 * (kernel patch 743, task #122). Absent while the PHY firmware is not running. */
function renderWan(d) {
	var w = d && d.wan;
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, _('WAN PHY (BCM54991E 2.5G)')),
		w ? E('table', { 'class': 'table' }, [
			E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left', 'width': '40%' }, _('Temperature')),
				E('td', { 'class': 'td', 'style': 'font-weight:bold;color:' + tempColor(w.c) }, fmt(w.c))
			])
		]) : E('p', { 'class': 'cbi-value-description' },
			_('No reading - the WAN PHY firmware is not running yet.'))
	]);
}

function fetchTemps() {
	return fs.exec('/usr/bin/temp-info').then(function(r) {
		try { return JSON.parse((r && r.stdout) || '{}'); }
		catch (e) { return {}; }
	}).catch(function() { return {}; });
}

return view.extend({
	load: function() {
		return fetchTemps();
	},

	render: function(data) {
		var cpu = E('div', {}, renderCpu(data));
		var wifi = E('div', {}, renderWifi(data));
		var wan = E('div', {}, renderWan(data));

		poll.add(function() {
			return fetchTemps().then(function(d) {
				cpu.replaceChild(renderCpu(d), cpu.firstChild);
				wifi.replaceChild(renderWifi(d), wifi.firstChild);
				wan.replaceChild(renderWan(d), wan.firstChild);
			});
		}, 5);

		return E('div', {}, [
			E('h2', {}, _('Temperature')),
			E('p', {}, _('Router temperature sensors, refreshed every 5 s.')),
			cpu,
			wifi,
			wan
		]);
	},

	handleSave: null,
	handleSaveApply: null,
	handleReset: null
});
