// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com>
'use strict';
'require view';
'require dom';
'require fs';
'require poll';
'require ui';
'require form';

/*
 * Long-run logger (ax6000-rejestrator, task #107): status with the load now, a
 * live view of its events and log in a terminal-like box, sharing the logs on the
 * LAN for 5 minutes, the summary of the day, start/stop, safe removal of the USB
 * stick and the settings.
 *
 * Text that comes from the logs (WiFi names, host names ...) is always handed
 * to E()/dom as an array element: LuCI puts a lone string in as HTML, array
 * elements as text.
 */

var HELPER = '/usr/libexec/luci-rejestrator';
var CTL = '/usr/libexec/luci-rejestrator-ctl';

/* categories in zdarzenia.log, as the logger writes them */
var CATEGORIES = [
	[ 'JADRO',     '#f44747', _('kernel') ],
	[ 'NIECZYSTY', '#f44747', _('unclean shutdown') ],
	[ 'PAMIEC',    '#f44747', _('low memory') ],
	[ 'CIEPLO',    '#ff8c42', _('heat') ],
	[ 'SIEC',      '#e5c07b', _('network') ],
	[ 'WIFI',      '#dcdcaa', _('WiFi') ],
	[ 'USB',       '#d7ba7d', _('USB') ],
	[ 'LAG',       '#c586c0', _('lag') ],
	[ 'USLUGA',    '#4ec9b0', _('service') ],
	[ 'KLIENT',    '#9cdcfe', _('WiFi client') ],
	[ 'START',     '#6a9955', _('start') ],
	[ 'STOP',      '#6a9955', _('stop') ]
];

var TERM_STYLE = 'background:#1e1e1e;color:#d4d4d4;padding:.6em .8em;height:24em;overflow:auto;' +
	'white-space:pre-wrap;word-break:break-all;font-family:monospace;font-size:12px;line-height:1.35;border-radius:4px;margin:0';

function categoryColor(cat) {
	for (var i = 0; i < CATEGORIES.length; i++)
		if (CATEGORIES[i][0] === cat)
			return CATEGORIES[i][1];
	return null;
}

function helper(args) {
	return fs.exec(HELPER, args).then(function(r) {
		return (r && r.stdout) || '';
	}).catch(function() {
		return '';
	});
}

function getStatus() {
	return helper([ 'status' ]).then(function(out) {
		try { return JSON.parse(out); }
		catch (e) { return null; }
	});
}

function fmtMB(mb) {
	return (mb >= 1024) ? '%.1f GB'.format(mb / 1024) : '%d MB'.format(mb);
}

function row(label, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '30%' }, [ label ]),
		E('td', { 'class': 'td left', 'style': 'overflow-wrap:anywhere' }, Array.isArray(value) ? value : [ value ])
	]);
}

function colored(color, text) {
	return E('strong', { 'style': 'color:' + color }, [ text ]);
}

function renderStorage(st) {
	var sticks = (st.sticks || []).map(function(s) {
		var note;

		if (st.on_usb && s.mountpoint === st.mountpoint)
			note = colored('#2a2', _('in use'));
		else if (!s.writable)
			note = _('read-only, not used');
		else if (s.free_mb < st.min_free_mb)
			note = _('less than %d MB free, not used').format(st.min_free_mb);
		else
			note = _('not used');

		return E('div', {}, [
			E('code', {}, [ s.device ]), ' → ', E('code', {}, [ s.mountpoint ]), ' ',
			'(%s, %s free of %s) — '.format(s.fstype, fmtMB(s.free_mb), fmtMB(s.total_mb)), note
		]);
	});

	if (sticks.length)
		return sticks;

	if ((st.disks || []).length)
		return [ E('div', { 'style': 'color:#d22' }, [
			_('A USB stick is connected (%s) but not mounted.').format(st.disks.join(', ')), ' ',
			_('In System → Mount Points, "Mount filesystems not specifically configured" has to be on (now: %s).')
				.format(st.anon_mount || '—')
		]) ];

	return [ E('div', {}, [
		_('No USB stick. Plug one in (exFAT, ext4 or FAT32, at least %d MB free): it is mounted and used within 10 s.')
			.format(st.min_free_mb)
	]) ];
}

function renderStatus(st) {
	if (!st)
		return E('p', { 'class': 'alert-message warning' }, [ _('Could not read the logger status.') ]);
	if (!st.installed)
		return E('p', { 'class': 'alert-message warning' }, [ _('The logger (ax6000-rejestrator) is not part of this firmware.') ]);

	var service = st.running ? colored('#2a2', _('running'))
		: !st.enabled ? colored('#888', _('disabled (see the settings below)'))
		: colored('#d22', _('stopped'));

	var where = st.on_usb
		? [ colored('#2a2', _('USB stick')), ' — ', E('code', {}, [ st.dir ]) ]
		: [ colored('#e80', _('RAM only')), ' — ', E('code', {}, [ st.dir || '—' ]), E('br'),
			E('small', {}, [ _('Without a USB stick the files are kept small and are lost on reboot.') ]) ];

	// the elements have no space between them: without the flex box the whole row is one line
	var files = (st.files || []).map(function(f) {
		return E('span', { 'style': 'white-space:nowrap' }, [
			E('code', {}, [ f.name ]), ' ', '%1024.1mB'.format(f.size)
		]);
	});

	var session = [ st.session || '—' ];
	if (st.life)
		session.push(E('small', {}, [ ' — ' + _('last sign of life:') + ' ' + st.life ]));

	return E('table', { 'class': 'table' }, [
		row(_('Service'), service),
		row(_('Writing to'), where),
		row(_('USB storage'), renderStorage(st)),
		row(_('Clock'), st.time_ok
			? _('synchronised (NTP): one directory per day')
			: _('not synchronised yet: one directory per session')),
		row(_('Session'), session),
		row(_('Load now'), st.load_now ? E('code', { 'style': 'white-space:normal' }, [ st.load_now ]) : '—'),
		row(_('Files'), files.length ? E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:.2em 1.5em' }, files) : '—')
	]);
}

function renderShare(st, act) {
	if (st && st.share_url && st.share_left > 0)
		return [
			E('p', {}, [
				colored('#2a2', _('Shared now:')), ' ',
				E('a', { 'href': st.share_url, 'target': '_blank', 'rel': 'noopener' }, [ st.share_url ]), ' — ',
				_('%d:%02d left.').format(Math.floor(st.share_left / 60), st.share_left % 60)
			]),
			E('button', { 'class': 'cbi-button cbi-button-reset', 'click': ui.createHandlerFn(this, act, 'unshare') }, [ _('Stop sharing') ])
		];

	return [
		E('p', {}, [
			_('Starts a small web server on the LAN for 5 minutes, under a link with a random key: a page with the files of the current directory to read in the browser, and archives (.tar.gz) of this directory or of all days, packed while they download. After 5 minutes the server and the link are gone. Only devices on the LAN can reach it.')
		]),
		E('button', { 'class': 'cbi-button cbi-button-action', 'click': ui.createHandlerFn(this, act, 'share') }, [ _('Share for 5 minutes') ])
	];
}

/* the box keeps following the newest lines unless the user scrolled up (pre._follow, set on scroll) */
function renderLines(pre, text, kind) {
	var lines = (text || '').replace(/\n+$/, '');
	var follow = (pre._follow !== false);
	var nodes;

	if (!lines.length) {
		nodes = [ E('span', { 'style': 'color:#888' }, [
			(kind === 'events') ? _('No events in the current directory - good news.') : _('The log is empty.')
		]) ];
	}
	else {
		nodes = lines.split('\n').map(function(l) {
			var color = null, m;

			if (kind === 'events') {
				m = l.match(/\[([A-Z]+)\]/);
				color = m ? categoryColor(m[1]) : null;
			}
			else if (/error|fail|warn|oops|panic|call trace|timeout/i.test(l)) {
				color = '#f48771';
			}

			return E('div', color ? { 'style': 'color:' + color } : {}, [ l ]);
		});
	}

	dom.content(pre, nodes);

	if (follow)
		pre.scrollTop = pre.scrollHeight;
}

return view.extend({
	load: function() {
		return Promise.all([ getStatus(), helper([ 'events', '100' ]) ]);
	},

	render: function(data) {
		var st = data[0];
		var mode = 'events', count = '100', paused = false;

		var statusBox = E('div', {}, [ renderStatus(st) ]);
		var temps = E('pre', { 'style': 'margin:0' }, [ (st && st.temperatures) || _('No readings yet.') ]);
		var term = E('pre', {
			'style': TERM_STYLE,
			'scroll': function() {
				term._follow = (term.scrollTop + term.clientHeight >= term.scrollHeight - 40);
			}
		});
		var summary = E('pre', { 'style': TERM_STYLE + ';height:auto;max-height:36em;display:none' });
		var shareBox = E('div', {});

		var refresh = function() {
			return Promise.all([
				getStatus(),
				paused ? null : helper([ mode, count ])
			]).then(function(r) {
				st = r[0];
				dom.content(statusBox, [ renderStatus(st) ]);
				dom.content(shareBox, renderShare(st, action));
				dom.content(temps, [ (st && st.temperatures) || _('No readings yet.') ]);
				ejectBtn.disabled = !(st && st.on_usb);
				if (!paused)
					renderLines(term, r[1], mode);
			});
		};

		var action = function(name) {
			return fs.exec(CTL, [ name ]).then(function(r) {
				var msg = ((r.stdout || '') + (r.stderr || '')).trim() || _('Done.');
				ui.addNotification(null, E('p', {}, [ msg ]), r.code === 0 ? 'info' : 'danger');
			}).catch(function(e) {
				ui.addNotification(null, E('p', {}, [ e.message ]), 'danger');
			}).then(refresh);
		};

		var ejectBtn = E('button', {
			'class': 'cbi-button cbi-button-negative',
			'disabled': (st && st.on_usb) ? null : '',
			'click': function() {
				ui.showModal(_('Safely remove the USB stick'), [
					E('p', {}, [ _('The logger stops (and writes its STOP record), the stick is unmounted and the logger starts again. It writes to RAM until a stick is plugged in again.') ]),
					E('div', { 'class': 'right' }, [
						E('button', { 'class': 'cbi-button', 'click': ui.hideModal }, [ _('Cancel') ]), ' ',
						E('button', {
							'class': 'cbi-button cbi-button-negative',
							'click': ui.createHandlerFn(this, function() {
								ui.hideModal();
								return action('eject');
							})
						}, [ _('Unmount the stick') ])
					])
				]);
			}
		}, [ _('Safely remove the USB stick') ]);

		var buttons = E('div', { 'style': 'margin-top:.8em' }, [
			E('button', { 'class': 'cbi-button cbi-button-action', 'click': ui.createHandlerFn(this, action, 'start') }, [ _('Start') ]), ' ',
			E('button', { 'class': 'cbi-button cbi-button-reset', 'click': ui.createHandlerFn(this, action, 'stop') }, [ _('Stop') ]), ' ',
			E('button', { 'class': 'cbi-button cbi-button-action', 'click': ui.createHandlerFn(this, action, 'restart') }, [ _('Restart') ]), ' ',
			ejectBtn
		]);

		var pauseBtn = E('button', {
			'class': 'cbi-button',
			'click': function(ev) {
				paused = !paused;
				ev.target.firstChild.data = paused ? _('Resume') : _('Pause');
				if (!paused)
					return refresh();
			}
		}, [ _('Pause') ]);

		var controls = E('div', { 'style': 'margin-bottom:.5em;display:flex;gap:.6em;align-items:center;flex-wrap:wrap' }, [
			E('select', {
				'class': 'cbi-input-select',
				'change': function(ev) {
					mode = ev.target.value;
					return helper([ mode, count ]).then(function(t) { renderLines(term, t, mode); term.scrollTop = term.scrollHeight; });
				}
			}, [
				E('option', { 'value': 'events' }, [ _('Events (zdarzenia.log)') ]),
				E('option', { 'value': 'log' }, [ _('Full system log (system.log)') ])
			]),
			E('select', {
				'class': 'cbi-input-select',
				'change': function(ev) {
					count = ev.target.value;
					return helper([ mode, count ]).then(function(t) { renderLines(term, t, mode); });
				}
			}, [ '100', '300', '1000' ].map(function(n) {
				return E('option', { 'value': n }, [ _('last %s lines').format(n) ]);
			})),
			pauseBtn,
			E('span', { 'class': 'cbi-value-description' }, [ _('refreshed every 5 s') ])
		]);

		var legend = E('div', { 'style': 'margin-top:.4em;font-size:90%;display:flex;flex-wrap:wrap;gap:.2em 1.2em' }, CATEGORIES.map(function(c) {
			return E('span', { 'style': 'white-space:nowrap' }, [
				E('span', { 'style': 'color:' + c[1] + ';font-family:monospace' }, [ '[' + c[0] + ']' ]), ' ', c[2]
			]);
		}));

		var summaryBtn = E('button', {
			'class': 'cbi-button cbi-button-action',
			'click': ui.createHandlerFn(this, function() {
				return helper([ 'summary' ]).then(function(t) {
					dom.content(summary, [ t || _('No data for a summary yet.') ]);
					summary.style.display = '';
				});
			})
		}, [ _('Make the summary now') ]);

		renderLines(term, data[1], mode);
		dom.content(shareBox, renderShare(st, action));
		poll.add(refresh, 5);
		/* the view is in the page only after render() returns: scroll to the newest line then */
		window.setTimeout(function() { term.scrollTop = term.scrollHeight; }, 100);

		var m = new form.Map('ax6000-rejestrator', _('Settings'),
			_('Saving the settings restarts the logger.'));
		var s = m.section(form.NamedSection, 'main', 'rejestrator');
		var o;

		o = s.option(form.Flag, 'enabled', _('Enabled'));
		o.rmempty = false;

		o = s.option(form.Value, 'interval', _('Sampling interval (s)'),
			_('CPU, memory, temperatures and traffic are written to stat.csv this often.'));
		o.datatype = 'range(2,3600)';
		o.placeholder = '10';

		o = s.option(form.Value, 'ping_interval', _('Ping interval (s)'));
		o.datatype = 'range(1,600)';
		o.placeholder = '5';

		o = s.option(form.Value, 'ping_targets', _('Ping targets'),
			_('Separated by spaces; "gateway" is the gateway of the default route.'));
		o.placeholder = 'gateway 1.1.1.1';

		o = s.option(form.Value, 'rtt_alarm_ms', _('Lag threshold (ms)'),
			_('A ping slower than this is logged as LAG.'));
		o.datatype = 'uinteger';
		o.placeholder = '100';

		o = s.option(form.Value, 'temp_alarm_c', _('Heat alarm (°C)'));
		o.datatype = 'range(40,130)';
		o.placeholder = '85';

		o = s.option(form.Value, 'min_free_mb', _('Minimum free space on the stick (MB)'),
			_('A stick with less free space is not used.'));
		o.datatype = 'uinteger';
		o.placeholder = '1024';

		o = s.option(form.Value, 'ram_max_kb', _('Size cap without a stick (kB)'));
		o.datatype = 'uinteger';
		o.placeholder = '4096';

		o = s.option(form.Flag, 'anonymize', _('Hide MAC and IP addresses'),
			_('A device is written as an alias such as dev-1a2b (the same until the router restarts), an address as "IPv4"/"IPv6"; DHCP lines lose the device name.'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'dns_queries', _('Keep DNS queries'),
			_('When dnsmasq logs every query (Network → DHCP and DNS), each site a device asks for would go to system.log. Off: those lines are left out.'));
		o.default = '0';
		o.rmempty = false;

		o = s.option(form.Value, 'weak_dbm', _('Weak WiFi signal (dBm)'),
			_('A client below this counts as weak in load.csv.'));
		o.datatype = 'range(-100,-40)';
		o.placeholder = '-75';

		o = s.option(form.Value, 'dirname', _('Directory on the stick'));
		o.placeholder = 'ax6000-logi';
		o.validate = function(section_id, value) {
			return (value === '' || /^[A-Za-z0-9._-]+$/.test(value))
				? true : _('Letters, digits, ".", "_" and "-" only');
		};

		if (st.runner) {
			s = m.section(form.NamedSection, 'runner', 'runner', _('Guard of the Runner'),
				_('Counts the memory taken since the start of the router and says who has it.'));

			o = s.option(form.Value, 'mem_warn_mb', _('Report at (MB)'),
				_('Writes who has the memory to the events and to a pamiec-*.txt file.'));
			o.datatype = 'range(1,1024)';
			o.placeholder = '256';

			o = s.option(form.Value, 'mem_limit_mb', _('Limit (MB)'),
				_('Gives back the caches, and resets the Runner if it holds the frames.'));
			o.datatype = 'range(1,1024)';
			o.placeholder = '512';

			o = s.option(form.Flag, 'mem_reset', _('Reset the Runner at the limit'),
				_('A break of about one second. Connections survive it.'));
			o.default = '1';
			o.rmempty = false;

			o = s.option(form.Flag, 'mem_reboot', _('Restart the router at the limit'),
				_('Off by default: the router stays up and the report stays.'));
			o.default = '0';
			o.rmempty = false;

			o = s.option(form.Value, 'watchdog', _('Check of the Runner (s)'),
				_('How often to check that the Runner still runs, with a reset if it stopped. 0 turns the checks off.'));
			o.datatype = 'range(0,3600)';
			o.placeholder = '1';
		}

		return m.render().then(function(formEl) {
			return E('div', {}, [
				E('h2', {}, [ _('Long-run logger') ]),
				E('div', { 'class': 'cbi-map-descr' }, [
					_('Writes everything that happens on the router to a USB stick, one directory per day: the full log, events that should not happen (each with the load at that moment), CPU, memory, temperatures, traffic, connections, ping and WiFi - numbers only, without MAC or IP addresses. The summary of the day sets every problem against the load in the 5 minutes before it.')
				]),
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Status') ]), statusBox, buttons ]),
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Live view') ]), controls, term, legend ]),
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Download and browse the logs') ]), shareBox ]),
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Temperatures') ]), temps ]),
				E('div', { 'class': 'cbi-section' }, [ E('h3', {}, [ _('Summary of the day') ]), summaryBtn, E('br'), summary ]),
				formEl
			]);
		});
	}
});
