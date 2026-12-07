/* ORF ON: names what its page offers, for a remote client. The app builds a
 * page from the parts of a scene; the lists among them hold the entries, each
 * with what OK does on it, and one is opened the way its list would. */
(function () {
	if (location.host != 'orfhbbtv.orf.at' || window.top !== window)
		return;

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;
	var LANE = 12;

	function app() {
		return window.TVthek && window.TVthek.app;
	}

	function shown(el) {
		return !!el && el.getClientRects().length > 0;
	}

	/* names come with markup and entities */
	function plain(text) {
		text = String(text || '');
		if (/[<&]/.test(text))
			text = new DOMParser().parseFromString(text, 'text/html').documentElement.textContent;
		return text.replace(/\s+/g, ' ').trim();
	}

	/* a list of a channel has its sign for a heading */
	function heading(list) {
		var raw = list.headlineRaw && list.headlineRaw.title || '';
		var channel = /ChannelWithBg(\w+)/.exec(raw);
		return channel ? app().Channels.nameToDisplayName(channel[1].toLowerCase()) : plain(raw.split('<div')[0]) ||
			(list.id == 'header-menu' ? 'Menu' : /MainHero/.test(list.className) ? 'Highlights' : '');
	}

	function kind(action) {
		if (!action || typeof action != 'object' || !action.data)
			return '';
		if (typeof action.isTypeLivestream == 'function' && action.isTypeLivestream())
			return 'live';
		return action.data.duration_seconds ? 'video' : typeof action.getId == 'function' ? 'series' : '';
	}

	/* A grid loads its next page from the control below it, once its last row
	 * is on screen; what that control does is among the parts the keys reach. */
	function more(scene) {
		var grid = null, trigger = null;
		(scene.components || []).forEach(function (c) {
			if (c && typeof c.set2DIndex == 'function' && shown(c.element))
				grid = c;
		});
		(function look(o, depth) {
			if (trigger || !o || depth > 3)
				return;
			if (typeof o == 'function')
				trigger = o;
			else if (Array.isArray(o))
				o.forEach(function (x) { look(x, depth + 1); });
		})(scene.part && scene.part.navOrderVer, 0);
		return grid && trigger && [].some.call(document.querySelectorAll('.cC-loadMore'), shown) ? { grid: grid, trigger: trigger } : null;
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], a = app(), scene = a && a.scene;
			if (!scene || scene.modalPart || a.videoFullscreen)
				return out;
			var lists = scene.components || [], m = more(scene);
			for (var i = 0; i < lists.length; i++) {
				var list = lists[i], items = list && list.listitems || [], n = 0;
				if (!items.length || !shown(list.element))
					continue;
				var group = heading(list);
				for (var j = 0; j < items.length; j++) {
					var it = items[j], action = it && it.actionOnEnter;
					/* a list to choose a day or a letter from has no more than the choice */
					var choice = action == null && list.selectOnEnter === true;
					if (!it || it.disabled || !it.element || (action == null && !choice) ||
					    (!choice && n >= LANE && typeof list.set2DIndex != 'function'))
						continue;
					var d = action && action.data || {};
					var title = plain(d.title || d.headline || it.element.innerText).substr(0, 100);
					if (!title)
						continue;
					n++;
					out.push({ title: title, group: group, kind: kind(action), list: list, action: action, index: j });
				}
				if (m && m.grid === list)
					out.push({ title: 'More', group: group, more: m });
				/* the menu has the live page only on a set that gets the channels
				 * with restart; the events that are streamed are on it as well */
				if (list.id == 'header-menu' && !out.some(function (e) { return e.list === list && e.title == 'Live'; }))
					out.push({ title: 'Live', group: group, live: true });
			}
			return out;
		},
		open: function (e) {
			if (e.live) {
				app().showLiveOverviewScene();
			} else if (e.more) {
				var grid = e.more.grid;
				grid.set2DIndex(Math.ceil(grid.listitems.length / grid.cols) - 1, 0);
				grid.callActionOnMove(true);
				e.more.trigger();
			} else if (e.action == null) {
				e.list.setIndex(e.index);
				e.list.select(e.index);
			} else {
				if ((e.kind == 'video' || e.kind == 'live') && bridge)
					bridge.postMessage({ cmd: 'media', line: 'title ' + e.title });
				e.list.callFunc(e.list.doActionOnEnter, e.action);
			}
		},
		busy: function () {
			var a = app();
			/* a list that loads shows blank items, some a moment later */
			return !a || !a.applicationReady || !a.scene ||
				(a.scene.components || []).some(function (list) { return list && list.loadingTimer != null; }) ||
				[].some.call(document.querySelectorAll('.cC-spinner, .cC-skeleton'), shown);
		},
		search: function (text) {
			var a = app();
			a.showSearchScene();
			/* a scene that opens puts up what is searched often, after this */
			setTimeout(function () {
				if (a.scene.id == 'scene-search')
					a.scene.rerender(text.trim());
			}, 0);
		}
	};
})();
