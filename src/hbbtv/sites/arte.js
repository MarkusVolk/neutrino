/* arte: names what its page offers, for a remote client. The app holds the
 * rows of a page with their cards and follows a card by what it says about
 * itself; the rows come as the viewer gets near them. */
(function () {
	if (!/(^|\.)arte\.tv$/.test(location.host) || location.pathname.indexOf('/hbbtv') < 0 || window.top !== window)
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var LANE = 12, ASKING = 4;
	var MENU = ['search', 'custom-search', 'home', 'ARS', 'categories', 'tv-guide'];
	var fetched = {}, asking = 0, of = null, missing = false;
	var SEARCH_MS = 8000, searching = 0;

	function config() {
		return window.MyConfig && window.MyConfig.navigation && window.MyConfig.menuController ? window.MyConfig : null;
	}

	/* the page under the menu */
	function current() {
		var stack = config().stackNav;
		return stack[stack.length - 1].controller;
	}

	function playing() {
		return config().playerController && config().navigation.currentNavInstance === config().playerController;
	}

	/* the cards of a row; those the app has not asked for yet are asked for
	 * here, a few rows at a time */
	function cards(row) {
		var link = row._link;
		if (row._medias && row._medias.length)
			return row._medias;
		if (!link || row._authenticatedContent)
			return [];
		if (!fetched[link] && asking < ASKING) {
			var answer = fetched[link] = { cards: [], pending: true };
			var done = function (json) {
				asking--;
				answer.pending = false;
				answer.cards = (json && json.cards || []).map(window.Media.convertJSONToObject);
			};
			asking++;
			config().requete.requeteGetAsync(link + '?size=' + LANE + '&next=0', done, done);
		}
		if (!fetched[link] || fetched[link].pending)
			missing = true;
		return fetched[link] ? fetched[link].cards : [];
	}

	/* what the app does with a card on OK */
	function follow(m, from) {
		var magazine = m._collection_code == 'MAGAZINE', nav = window.Navigation;
		if (m._deeplink && !m._playable && !(m._deeplink == 'arte://live' && m._video_url))
			nav.checkDeeplink(m._deeplink, magazine, !!m._video_url);
		else if (m._type == 'seeAll')
			nav.goToSeeAll(true, m._link);
		else if (m._isCollection)
			nav.goToProgram(m._link, 'collection', null, magazine, !!m._video_url);
		else if (!m._playable && m._link)
			nav.goToProgram(m._link, m._link.indexOf('categories') > -1 ? 'categories' : null, from);
		else {
			if (bridge)
				bridge.postMessage({ cmd: 'media', line: 'title ' + m._title + (m._subtitle ? ': ' + m._subtitle : '') });
			nav.goToPlayer(m);
		}
	}

	function text(t) {
		return String(t || '').replace(/\s+/g, ' ').trim();
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], seen = {}, c = config();
			if (!c || playing())
				return out;
			var menu = c.menuController.menus || [];
			for (var i = 0; i < menu.length; i++)
				if (MENU.indexOf(menu[i]._slug) >= 0)
					out.push({ title: text(menu[i]._label || menu[i]._title), group: 'Menu', menu: i });
			var page = current(), rows = page && page.composite && page.composite._collections || [];
			if (page !== of) {
				of = page;
				fetched = {};
			}
			missing = false;
			if (page && page.handleWatch && document.querySelector('#contentItemContainer .btnWatch'))
				out.push({ title: text(document.querySelector('#contentItemContainer .btnWatch').textContent) || 'Play',
					kind: 'play', group: text(page.composite._title) || 'This title', watch: page });
			for (i = 0; i < rows.length; i++) {
				var row = cards(rows[i]);
				for (var j = 0, n = 0; j < row.length && n < LANE; j++) {
					var m = row[j], title = text(m._title) + (m._subtitle ? ': ' + text(m._subtitle) : '');
					/* a page may show the same in two rows */
					var key = m._program_id || m._deeplink || title;
					if (!m._title || seen[key])
						continue;
					seen[key] = true;
					n++;
					out.push({ title: title.substr(0, 100), group: text(rows[i]._title) || 'Highlights', card: m, from: page,
						kind: m._deeplink == 'arte://live' ? 'live' : m._isCollection ? 'series' : m._playable ? 'video' : '' });
				}
			}
			return out;
		},
		open: function (e) {
			var menu = config().menuController;
			if (e.card)
				follow(e.card, e.from);
			else if (e.watch)
				e.watch.handleWatch();
			else {
				menu.focused = e.menu;
				menu.navigationEnter();
			}
		},
		busy: function () {
			var page = config() && current();
			return !page || (!playing() && (missing || Date.now() < searching || !(page.composite && page.composite._collections)));
		},
		search: function (text) {
			var menu = config().menuController.menus, tries = 40, old;
			/* the answer is there when the first row is a new one with what
			 * was found */
			function type() {
				var page = current(), field = page && page.searchController;
				var rows = page && page.composite && page.composite._collections;
				if (!field || !rows || !document.getElementById('blocSearch'))
					return true;
				if (!old) {
					old = rows[0];
					field.setTerm(text);
				}
				return rows[0] === old || !/result/.test(rows[0]._id);
			}
			function wait() {
				if (type() && tries--)
					setTimeout(wait, 250);
				else
					searching = 0;
			}
			searching = Date.now() + SEARCH_MS;
			if (!(current() && current().searchController))
				for (var i = 0; i < menu.length; i++)
					if (/search/.test(menu[i]._slug))
						this.open({ menu: i });
			wait();
		}
	};
})();
