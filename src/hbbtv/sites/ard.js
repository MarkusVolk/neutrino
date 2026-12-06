/* ARD Mediathek: names what its page offers, for a remote client. The app
 * builds a page from a document it fetches, and its tiles are the entries of
 * that with the id of the document they lead to; it opens one by that id. */
(function () {
	if (!/(^|\.)ardmediathek\.de$/.test(location.host) || window.top !== window)
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var LANE = 10;
	var MENU = ['home', 'srch', 'live', 'epg'];
	var pages = {}, latest = [], found = null;

	function loader() {
		return window.GLOBALS && window.GLOBALS.sceneloader;
	}

	/* the documents of the pages that are open, and the latest for those
	 * that are about to; what a search finds is put into the page of the
	 * search */
	function keep(p) {
		var stack = loader() ? loader().sceneStack : [], open = {};
		for (var i = 0; i < stack.length; i++)
			open[stack[i].pageId] = true;
		latest = latest.filter(function (l) { return l != p.id; }).concat(p.id).slice(-4);
		for (var id in pages)
			if (!open[id] && latest.indexOf(id) < 0)
				delete pages[id];
		pages[p.id] = p;
		if (p.id.indexOf('srch:') == 0)
			found = p;
	}

	var open0 = XMLHttpRequest.prototype.open;
	XMLHttpRequest.prototype.open = function (method, url) {
		var x = this;
		if (/dyn\/get\?id=/.test(url))
			x.addEventListener('load', function () {
				try {
					var p = JSON.parse(x.responseText);
					if (p && typeof p.id == 'string' && p.elems)
						keep(p);
				} catch (e) {
				}
			});
		return open0.apply(this, arguments);
	};

	/* names come with markup and entities */
	function plain(text) {
		text = String(text || '');
		if (/[<&]/.test(text))
			text = new DOMParser().parseFromString(text, 'text/html').documentElement.textContent;
		return text.replace(/\s+/g, ' ').trim();
	}

	function playing() {
		var player = document.getElementById('player');
		return player && player.style.display != 'none';
	}

	function list(p, out, seen) {
		var head = '', show = '';
		for (var i = 0; p && i < p.elems.length; i++) {
			var el = p.elems[i], items = el.elems || [], n = 0;
			if (el.type == 'message')
				head = plain(el.title);
			if (el.type == 'showheader')
				show = plain(el.title);
			var group = plain(el.type == 'showheader' ? el.title : '') || head || plain(el.cpixTitle) ||
				(el.type == 'contentnavi' ? 'Sections' : 'Highlights');
			for (var j = 0; j < items.length; j++) {
				var it = items[j], link = it.link;
				var title = plain(it.title || it.cpixTitle || it.name || it.text).substr(0, 100);
				/* a page may show the same in two rows */
				var key = (el.type == 'showheader' ? 'play ' : '') + (link ? link.id : '');
				/* of a long row the first, but every channel */
				if (!link || !link.id || !title || seen[key] || (n >= LANE && !link.live))
					continue;
				seen[key] = true;
				n++;
				out.push({ title: title, group: group, link: link, plays: el.type == 'showheader' || !show ? show || title : show + ': ' + title,
					kind: el.type == 'showheader' ? 'play' : link.type != 'video' ? link.id.indexOf('grouping:') ? '' : 'series' :
						link.live ? 'live' : 'video' });
			}
			if (el.type != 'message')
				head = '';
		}
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], seen = {}, l = loader();
			if (!l || playing())
				return out;
			var menu = window.GLOBALS.burgermenu ? window.GLOBALS.burgermenu.mainopts : [];
			for (var i = 0; i < menu.length; i++)
				if (MENU.indexOf(menu[i].id) >= 0)
					out.push({ title: plain(menu[i].txt), group: 'Menu', menu: menu[i].id });
			var id = l.getCurrentPageId() || '';
			list(pages[id], out, seen);
			if (id.indexOf('srch') == 0 && found && found !== pages[id])
				list(found, out, seen);
			return out;
		},
		open: function (e) {
			var options = { allowBack: true }, menu = window.GLOBALS.burgermenu;
			if (e.menu) {
				if (menu.focusId(e.menu))
					menu.confirmSelection();
				return;
			}
			for (var k in e.link.options || {})
				options[k] = e.link.options[k];
			if (e.link.type == 'video' && bridge)
				bridge.postMessage({ cmd: 'media', line: 'title ' + e.plays });
			loader().loadDocument(e.link.id, options);
		},
		busy: function () {
			return !loader() || !!loader().req;
		},
		search: function (text) {
			var l = loader(), kids = window.GLOBALS.burgermenu && window.GLOBALS.burgermenu.kidsMode;
			l.loadDocument('srch:' + (kids ? 'kids' : 'ard') + ':0:' + text.replace(/:/g, ' ').trim(),
				{ allowBack: /^srch:[a-z]+:\d/.test(l.getCurrentPageId() || '') ? 'replace' : true });
		}
	};
})();
