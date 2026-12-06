/* Joyn: its player needs Media Source and EME, which the browser lacks. The
 * playlist the app fetches names the manifest and, for a protected stream, the
 * license address; Neutrino plays that, and the app is hidden meanwhile. Back,
 * exit or the end of the video ends it, and the app gets a back of its own to
 * leave its player, which has given up by then. */
(function () {
	if (location.host != 'live.prd.ott.s.joyn.de')
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var playing = false, paused = false, position = 0, duration = 0;
	var BACK = [8, 27, 413, 461];
	var BACKWARD = [37, 412], FORWARD = [39, 417], PAUSE = 19, PLAY = 415, TOGGLE = [13, 179, 402];

	function post(line) {
		if (bridge)
			bridge.postMessage({ cmd: 'media', line: line });
	}

	function show(on) {
		document.documentElement.style.visibility = on ? '' : 'hidden';
	}

	/* the HbbTV back key, which the app takes as leaving the player */
	function backToApp() {
		['keydown', 'keyup'].forEach(function (type) {
			var e = new KeyboardEvent(type, { bubbles: true, cancelable: true });
			Object.defineProperty(e, 'keyCode', { get: function () { return 461; } });
			Object.defineProperty(e, 'which', { get: function () { return 461; } });
			(document.activeElement || document.body || document).dispatchEvent(e);
		});
	}

	/* hidden until the app has left its player and the error it shows there */
	function leave() {
		playing = false;
		setTimeout(backToApp, 0);
		setTimeout(function () { show(true); }, 750);
	}

	function start(p) {
		playing = true;
		paused = false;
		position = duration = 0;
		show(false);
		var title = titles[(/future-player\/(?:live\/)?([^\/?]+)/.exec(location.hash) || [])[1]];
		if (title)
			post('title ' + title);
		if (p.licenseUrl)
			post('drm ' + p.licenseUrl + (p.certificateUrl ? ' ' + p.certificateUrl : ''));
		post('window full');
		post('play ' + p.manifestUrl);
	}

	/* the names of what the lists of the app hold, by id: its tiles show
	 * pictures */
	var titles = {}, types = {};
	function learn(o, depth) {
		if (!o || typeof o != 'object' || depth > 14)
			return;
		if (typeof o.id == 'string' && typeof o.title == 'string' && o.__typename) {
			titles[o.id] = (o.series && o.series.title ? o.series.title + ': ' : '') + o.title;
			types[o.id] = o.__typename;
		}
		for (var k in o)
			learn(o[k], depth + 1);
	}

	var fetch0 = window.fetch, asking = 0;
	window.fetch = function (input) {
		var url = String(input && input.url ? input.url : input);
		var answer = fetch0.apply(this, arguments);
		var playlist = /\/playlist(\?|$)/.test(url);
		if (!playlist && !/\/graphql(\?|$)/.test(url))
			return answer;
		if (!playlist)
			asking++;
		return answer.then(function (r) {
			r.clone().json().then(function (p) {
				if (!playlist)
					learn(p, 0);
				/* protected is played as DASH only */
				else if (p && p.manifestUrl && (p.streamingFormat == 'dash' || !p.licenseUrl))
					start(p);
			}, function () {}).then(function () {
				if (!playlist)
					asking--;
			});
			return r;
		}, function (e) {
			if (!playlist)
				asking--;
			throw e;
		});
	};

	/* For a remote client: what the page offers to go to. The app takes a
	 * click on anything its keys can reach, and a search by its address. */
	var LANE = 12;
	var KINDS = { Series: 'series', Movie: 'movie', Episode: 'episode', Brand: 'live', Livestream: 'live', Compilation: 'series' };

	function lines(el) {
		return (el.innerText || '').split('\n').map(function (l) { return l.trim(); }).filter(Boolean);
	}

	function entry(el) {
		var id = decodeURIComponent(el.getAttribute('data-focus-id') || '');
		var type = el.getAttribute('data-asset-type');
		var text = lines(el);
		if (el.getAttribute('data-skeleton') == 'true' || /^\$\$|^bookmark-button|^search-input$/.test(id))
			return null;
		if (/^(top-)?navigation-item-/.test(id))
			return { title: text.join(' '), group: 'Sections' };
		if (id == 'play-button')
			return { title: text.join(' '), kind: 'play', group: 'This title' };
		var asset = el.getAttribute('data-test-assetid') || id.substr(id.lastIndexOf('-') + 1);
		var name = titles[asset];
		if (!type && !name)
			return { title: text.join(' '), group: /^tab-/.test(id) ? 'This title' : /^Staffel \d/.test(text[0]) ? 'Seasons' : 'More' };
		type = type || types[asset];
		var lane = el.closest('[data-lane-type]');
		var head = lane && lane.firstElementChild;
		if (type == 'Episode')
			name = text.filter(function (l) { return /^\d+: /.test(l); })[0] || name;
		return { title: name || text.join(', '), kind: KINDS[type], lane: lane,
			group: type == 'Episode' ? 'Episodes' : head && !head.querySelector('[data-focus-id]') && lines(head)[0] ||
				(lane ? 'Highlights' : 'Found') };
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], seen = {}, lane, inLane = 0;
			if (playing)
				return out;
			var list = document.querySelectorAll('[data-focus-focusable-item]');
			for (var i = 0; i < list.length; i++) {
				var e = entry(list[i]);
				/* a tile in two lanes is one entry */
				var key = e && (e.lane ? e.kind : e.group) + '\n' + e.title;
				if (!e || !e.title || seen[key])
					continue;
				if (e.lane) {
					inLane = e.lane === lane ? inLane + 1 : 1;
					lane = e.lane;
					if (inLane > LANE)
						continue;
				}
				seen[key] = true;
				e.title = e.title.substr(0, 100);
				e.element = list[i];
				out.push(e);
			}
			return out;
		},
		open: function (e) {
			if (!document.contains(e.element))
				throw 'the page has changed, look again';
			e.element.click();
		},
		busy: function () {
			return !playing && (asking > 0 || !document.querySelector('[data-focus-focusable-item]') ||
				!!document.querySelector('[data-lane-type][data-loading="true"]'));
		},
		search: function (text) {
			location.hash = '#/search/' + encodeURIComponent(btoa(unescape(encodeURIComponent(text))));
		}
	};

	var media = window.__neutrinoMedia;
	window.__neutrinoMedia = function (line) {
		if (playing) {
			var p = line.split(' ');
			if (p[0] == 'position') {
				position = Number(p[1]);
				duration = Number(p[2]);
			} else if (p[0] == 'ended') {
				leave();
			} else if (p[0] == 'error') {
				playing = false;
				show(true);
			}
		}
		if (media)
			media(line);
	};

	/* what was taken while playing stays away from the app when released */
	var held = {};
	window.addEventListener('keyup', function (e) {
		if (!held[e.keyCode])
			return;
		delete held[e.keyCode];
		e.stopImmediatePropagation();
		e.preventDefault();
	}, true);

	window.addEventListener('keydown', function (e) {
		if (!playing)
			return;
		var k = e.keyCode;
		held[k] = true;
		e.stopImmediatePropagation();
		e.preventDefault();
		if (BACK.indexOf(k) >= 0) {
			post('stop');
			leave();
			return;
		}
		if ((BACKWARD.indexOf(k) >= 0 || FORWARD.indexOf(k) >= 0) && duration > 0) {
			position = Math.max(0, Math.min(duration - 1000, position + (FORWARD.indexOf(k) >= 0 ? 30000 : -10000)));
			post('seek ' + position);
		} else if (k == PAUSE || k == PLAY || TOGGLE.indexOf(k) >= 0) {
			paused = k == PAUSE ? true : k == PLAY ? false : !paused;
			post(paused ? 'pause' : 'resume');
		}
	}, true);
})();
