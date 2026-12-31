/* SPORT1: names what its media library offers, for a remote client. The
 * topics are pages of the application, each with the videos in a frame. */
(function () {
	if (location.host != 'hbbtv.sport1.de')
		return;

	/* in the frame: one video follows the other, each with its name */
	if (location.pathname.indexOf('/mediathek/') == 0) {
		window.__neutrinoPage = {
			command: function (line, post) {
				var name = line.indexOf('play ') == 0 && window.mainApp && window.mainApp.getVideoTitle();
				if (name)
					post('title ' + name);
				return false;
			}
		};
		return;
	}
	if (window.top !== window)
		return;

	var LANE = 25;

	/* the media library in the frame, once it is there */
	function library() {
		for (var i = 0; i < window.frames.length; i++) {
			try {
				if (window.frames[i].jsObj && window.frames[i].mainApp)
					return window.frames[i];
			} catch (e) {
			}
		}
		return null;
	}

	function playing(frame) {
		var list = frame.document.getElementById('listWrapper');
		return !!list && list.classList.contains('invisible');
	}

	window.__neutrinoSite = {
		entries: function () {
			var out = [], frame = library();
			if (frame && playing(frame))
				return out;
			(frame ? frame.jsObj : []).forEach(function (row, r) {
				row.ITEMS.slice(0, LANE).forEach(function (item, i) {
					out.push({ title: item.NAME.DATA, group: row.TOPIC.NAME.DATA, kind: 'video', row: r, item: i });
				});
			});
			for (var id in window.page_list || {}) {
				var page = window.page_list[id].page_data;
				if (!page.areas.some(function (a) { return /\/mediathek\//.test(a.obj && a.obj.url); }))
					continue;
				var name = page.page_name.replace(/\[.*/, '').replace(/_/g, ' ').trim();
				if (!out.some(function (e) { return e.page && e.title == name; }))
					out.push({ title: name, group: 'Menu', kind: 'page', page: id });
			}
			return out;
		},
		open: function (e) {
			if (e.page) {
				window.showPFPage(e.page);
				return;
			}
			/* it asks for the highlighted tile, which not every video has */
			var frame = library(), app = frame.mainApp, highlighted = app.setVirtParams;
			app.setVirtParams = function () {
				app.curRow = app.virtRow = e.row;
				app.virtCol[e.row] = e.item;
			};
			app.setVirtParams();
			frame.playContent();
			app.setVirtParams = highlighted;
		},
		busy: function () {
			return !window.page_list;
		}
	};
})();
