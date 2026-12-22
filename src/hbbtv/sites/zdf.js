/* ZDF and 3sat media library: names what its page offers, for a remote
 * client. The app builds a page from a document it fetches, whose tiles
 * carry the link they follow, and its search fills its page from an answer
 * of the same kind. */
(function () {
	if (location.host != 'hbbtv.zdf.de' || window.top !== window)
		return;
	/* the bar the red key opens is another app, with nothing to name */
	if (!location.pathname.indexOf('/zdfstart/'))
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var LANE = 10;
	var SEARCH = 'special:srch';
	var SETTINGS = /^special:(sett|pers)/;
	var pages = {}, latest = [], found = [];

	function loader() {
		return window.GLOBALS && window.GLOBALS.sceneloader;
	}

	function object(name) {
		return window.GLOBALS.focusmgr.getObject(name);
	}

	/* the documents of the pages that are open, and the latest for those
	 * that are about to; a page goes by one of two ids */
	function keep(p) {
		var stack = loader() ? loader().sceneStack : [], open = {};
		for (var i = 0; i < stack.length; i++)
			open[stack[i].pageId] = open[stack[i].externalId] = true;
		latest = latest.filter(function (l) { return l !== p; }).concat(p).slice(-4);
		for (var k in pages)
			if (!open[k] && latest.indexOf(pages[k]) < 0)
				delete pages[k];
		if (p.id)
			pages[p.id] = p;
		if (p.externalId)
			pages[p.externalId] = p;
	}

	var open0 = XMLHttpRequest.prototype.open;
	XMLHttpRequest.prototype.open = function (method, url) {
		var x = this;
		if (/(legacy-al|dyn)\/[\w.-]+\?/.test(url))
			x.addEventListener('load', function () {
				try {
					var p = JSON.parse(x.responseText);
					if (p && p.elems && (p.externalId || p.id))
						keep(p);
					else if (p && p.result)
						found = p.result;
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

	function row(items, group, show, out, seen) {
		for (var j = 0, n = 0; j < items.length; j++) {
			var it = items[j], link = it.link;
			var name = plain(it.titletxt || (link && link.title)), over = plain(it.headtxt);
			/* a page may show the same in two rows; of a long row the first,
			 * but everything that is live */
			if (!link || !link.id || !name || seen[link.id] || (n >= LANE && !link.live))
				continue;
			seen[link.id] = true;
			n++;
			out.push({ title: (over && over != show ? over + ': ' + name : name).substr(0, 100), group: group, item: it,
				plays: over ? over + ': ' + name : name,
				kind: link.type == 'video' ? link.live ? 'live' : 'video' :
					/Series/.test(it.__typename) ? 'series' : /Movie/.test(it.__typename) ? 'movie' : '' });
		}
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], seen = {}, l = loader();
			if (!l || !l.getCurrentScene() || l.isPlayingVideo())
				return out;
			var menu = object('mainmenu').data || [];
			for (var i = 0; i < menu.length; i++)
				if (!SETTINGS.test(menu[i].pageId))
					out.push({ title: plain(menu[i].text), group: 'Menu', menu: i });
			var scene = l.getCurrentScene(), p = pages[scene.pageId] || pages[scene.externalId], show = '';
			for (i = 0; p && i < p.elems.length; i++) {
				if (p.elems[i].type == 'header')
					show = plain(p.elems[i].title);
				if (p.elems[i].elems)
					row(p.elems[i].elems, plain(p.elems[i].title) || show || 'Highlights', show, out, seen);
			}
			if (scene.pageId == SEARCH)
				row(found, 'Found', '', out, seen);
			return out;
		},
		open: function (e) {
			if (e.item) {
				if (e.item.link.type == 'video' && bridge)
					bridge.postMessage({ cmd: 'media', line: 'title ' + e.plays });
				window.MxpItemList.prototype.openLink.call({}, e.item);
			} else {
				object('mainmenu').setFocusIdx(e.menu);
				object('mainmenu').confirmSelection(true);
			}
		},
		busy: function () {
			return !loader() || !loader().getCurrentScene() || !!loader().req;
		},
		search: function (text) {
			var menu = object('mainmenu');
			if (loader().getCurrentScene().pageId == SEARCH) {
				object('srchtxt').setText(text, { suggestion: true });
				object('srchtxt').confirm();
				return;
			}
			window.GLOBALS.srchopt.txt = text;
			for (var i = 0; i < menu.data.length; i++)
				if (menu.data[i].pageId == SEARCH)
					this.open({ menu: i });
		}
	};
})();
