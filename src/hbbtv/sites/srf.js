/* Play SRF: names what its page offers, for a remote client. The app keeps
 * what its keys can reach in one list, each with the address it leads to, and
 * it follows its address. */
(function () {
	if (location.host != 'hbb.swisstxt.ch' || window.top !== window)
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var LANE = 12;

	/* what React keeps of an element */
	function fiber(el) {
		for (var k in el)
			if (k.indexOf('__reactFiber$') == 0)
				return el[k];
		return null;
	}

	/* the navigation of the app, which any of its items knows */
	function navigation() {
		var f = fiber(document.querySelector('[focus-id]'));
		for (var n = 0; f && n < 6; f = f.return, n++) {
			var value = f.memoizedProps && f.memoizedProps.value;
			if (value && value.root && value.root.focusables)
				return value.root;
		}
		return null;
	}

	/* a tile shows its name among labels */
	function name(el) {
		var f = fiber(el);
		for (var n = 0; f && n < 6; f = f.return, n++)
			if (f.memoizedProps && typeof f.memoizedProps.title == 'string')
				return f.memoizedProps.title;
		return el.innerText;
	}

	function playing() {
		return location.hash.indexOf('#/player/') == 0;
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], nav = navigation();
			if (!nav || playing())
				return out;
			var list = document.querySelectorAll('.top-nav__item[focus-id], .sub-nav__item[focus-id], .lane__item[focus-id]');
			var lane, inLane = 0;
			for (var i = 0; i < list.length; i++) {
				var el = list[i], id = el.getAttribute('focus-id'), item = nav.focusables[id];
				if (!item || !item.to || item.disabled)
					continue;
				var tile = el.closest('.lane'), head = tile && tile.previousElementSibling;
				if (tile) {
					inLane = tile === lane ? inLane + 1 : 1;
					lane = tile;
					if (inLane > LANE)
						continue;
				}
				var title = String(tile ? name(el) : el.innerText).replace(/\s+/g, ' ').trim().substr(0, 100);
				if (!title)
					continue;
				out.push({ title: title, to: item.to, group: !tile ? 'Menu' : head ? head.innerText.trim().split('\n')[0] : '',
					kind: item.to.indexOf('/player/') < 0 ? tile ? 'series' : '' : /livestream/.test(item.to) ? 'live' : 'video' });
			}
			return out;
		},
		open: function (e) {
			if ((e.kind == 'video' || e.kind == 'live') && bridge)
				bridge.postMessage({ cmd: 'media', line: 'title ' + e.title });
			/* a choice within a page takes the place of the one before */
			if (e.to.indexOf('replace:') == 0)
				location.replace('#' + e.to.substr(8));
			else
				location.hash = '#/' + e.to.replace(/^\//, '');
		},
		busy: function () {
			/* a page that loads has a text for it, in a frame of its own or bare */
			return !playing() && (!!document.querySelector('.loading-page, .loading-route') ||
				!document.querySelector('.top-nav__item, .lane__item'));
		}
	};
})();
