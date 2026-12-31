/* DMAX and TELE 5 (Warner Bros. Discovery): opens the media library when the
 * address asks for it with #library, and names what the library offers, for a
 * remote client. Its tiles and keys carry what OK does on them. */
(function () {
	if (location.host != 'de.container.enhanced.live' || window.top !== window)
		return;

	var LANE = 12;
	var title = '';

	function press(code) {
		var e = new Event('keydown', { bubbles: true, cancelable: true });
		Object.defineProperty(e, 'keyCode', { value: code });
		(document.activeElement || document.body).dispatchEvent(e);
	}

	/* what the navigation of the library sends on OK */
	function enter(el) {
		el.dispatchEvent(new CustomEvent('sn:enter-down', { bubbles: true, cancelable: true }));
	}

	function text(el, selector) {
		var part = selector ? el.querySelector(selector) : el;
		return part ? part.textContent.replace(/\s+/g, ' ').trim() : '';
	}

	/* a long name is there twice, to run through; a poster has its name in
	 * the address only */
	function name(el) {
		var path = (el.getAttribute('data-path') || '').split('/').pop().replace(/-/g, ' ');
		return ([text(el, '.videoCard__show-title'), text(el, '.videoCard__title')].filter(Boolean).join(' - ') ||
			text(el, 'h1, h2, h3, p') || text(el) || path).substr(0, 100);
	}

	function shown(el) {
		return !!el && el.getClientRects().length > 0;
	}

	/* The launcher takes red and then leads to the library, or shows a bar
	 * that up leaves for it; what comes too early is lost. The launcher comes
	 * after the consent, which is the viewer's to give: no OK from here.
	 * A viewer who leaves the library gets the launcher back, which waits
	 * unseen over the programme; there is none here, so that is the end. */
	if (location.hash == '#library') {
		var ticks = 0, opened = false;
		var timer = setInterval(function () {
			if (document.getElementById('mainContainer'))
				opened = true;
			else if (document.getElementById('root-galaxy')) {
				if (opened) {
					clearInterval(timer);
					window.close();
				} else if (++ticks % 5 == 0)
					press(ticks % 10 ? 403 : 38);
			}
		}, 300);
	}

	function playing() {
		return !!document.getElementById('hyoga-videoplayer');
	}

	/* the player starts a video a second time after it has asked for
	 * advertising, so the name goes along with each start */
	document.addEventListener('sn:enter-down', function (e) {
		var card = e.target.closest && e.target.closest('[data-action="player"]');
		if (card)
			title = name(card);
	}, true);
	window.__neutrinoPage = {
		command: function (line, post) {
			if (title && line.indexOf('play ') == 0)
				post('title ' + title);
			return false;
		}
	};

	window.__neutrinoSite = {
		entries: function () {
			var out = [], count = 0, block = null;
			if (playing())
				return out;
			var list = document.querySelectorAll('.nav-item[data-action], #mainContainer .focusable[data-action]');
			for (var i = 0; i < list.length; i++) {
				var el = list[i], menu = el.classList.contains('nav-item'), action = el.getAttribute('data-action');
				if (action == 'search' || (menu && !shown(el)))
					continue;
				var lane = el.closest('[data-main-block]');
				if (lane) {
					count = lane === block ? count + 1 : 1;
					block = lane;
					if (count > LANE)
						continue;
				}
				var label = menu ? text(el, '.nav-label') : name(el);
				if (!label)
					continue;
				out.push({ title: label, el: el, kind: action == 'player' ? 'video' : menu ? '' : 'page',
					group: menu ? 'Menu' : lane ? text(lane, 'h2').replace(/:$/, '') : '' });
			}
			return out;
		},
		open: function (e) {
			window.SpatialNavigation.focus('#' + e.el.id);
			enter(e.el);
		},
		busy: function () {
			if (!document.getElementById('mainContainer'))
				return location.hash == '#library';
			return !playing() && !document.querySelector('#mainContainer .focusable:not(.nav-item)');
		},
		search: function (words) {
			var old = document.getElementById('search-input'), tries = 0;
			enter(document.querySelector('.nav-item[data-path="search"]'));
			/* the keys take one press in a while: the first gets the whole text */
			(function type() {
				var key = document.getElementById('key-a');
				if (key && (tries > 20 || document.getElementById('search-input') !== old)) {
					setTimeout(function () {
						var letter = key.getAttribute('data-query');
						key.setAttribute('data-query', words.trim().toLowerCase());
						window.SpatialNavigation.focus('#key-a');
						press(13);
						key.setAttribute('data-query', letter);
					}, 800);
				} else if (tries++ < 50)
					setTimeout(type, 100);
			})();
		}
	};
})();
