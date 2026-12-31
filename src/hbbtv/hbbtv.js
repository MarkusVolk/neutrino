/*
 * OIPF/HbbTV objects for neutrino-hbbtv. Injected at document start into
 * every frame. The methods live on the element prototypes so they work no
 * matter when an application inserts its <object> or <video> elements.
 *
 * Video is played by the box: WebKit never gets the source, and its state
 * comes from Neutrino through the launcher ("position", "ended", "error").
 * Where a video object or element sits, WebKit's hole punch player clears
 * the graphics down to the picture, as an HbbTV browser does.
 *
 * License: GPL-2.0-or-later
 */
(function () {
	'use strict';
	if (window.__neutrinoHbbtv)
		return;
	window.__neutrinoHbbtv = true;

	/* shown only when the launcher runs with NEUTRINO_HBBTV_DEBUG */
	function trace(name, args) {
		console.log('oipf: ' + name + '(' + Array.prototype.map.call(args, function (a) {
			try { return JSON.stringify(a); } catch (e) { return String(a); }
		}).join(', ') + ')');
	}

	function traced(obj) {
		for (var k in obj) {
			if (typeof obj[k] === 'function')
				obj[k] = (function (name, fn) {
					return function () { trace(name, arguments); return fn.apply(this, arguments); };
				})(k, obj[k]);
		}
		return obj;
	}

	var bridge = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.neutrino;

	function post(line) {
		if (bridge)
			bridge.postMessage({ cmd: 'media', line: line });
	}

	/* a page's own script may take over what would go to the player */
	function send(line) {
		if (!window.__neutrinoPage || !window.__neutrinoPage.command(line, post))
			post(line);
	}
	window.__neutrinoCurrent = function () { return current; };

	/* dvb://current.ait/<organisation>.<application>, both in hex, is an
	 * application the channel signals; what follows goes to its address */
	function applicationUrl(uri) {
		var m = /^dvb:\/\/current\.ait\/([0-9a-f]+)\.([0-9a-f]+)([?#].*)?$/i.exec(uri);
		if (!m)
			return new URL(uri, document.baseURI).href;
		var url = (window.__neutrinoApps || {})[parseInt(m[1], 16) + '.' + parseInt(m[2], 16)];
		var rest = m[3] || '';
		if (!url)
			return null;
		if (rest.charAt(0) == '?' && url.indexOf('?') >= 0)
			rest = '&' + rest.substr(1);
		return url + rest;
	}

	var channel = window.__neutrinoChannel || {
		ccid: 'ccid:0', name: '', onid: 0, tsid: 0, sid: 0,
		channelType: 0, idType: 15, dsd: '', majorChannel: 0
	};

	var keys = {
		VK_LEFT: 37, VK_UP: 38, VK_RIGHT: 39, VK_DOWN: 40, VK_ENTER: 13,
		VK_BACK: 461, VK_RED: 403, VK_GREEN: 404, VK_YELLOW: 405, VK_BLUE: 406,
		VK_PLAY: 415, VK_PAUSE: 19, VK_PLAY_PAUSE: 402, VK_STOP: 413,
		VK_FAST_FWD: 417, VK_REWIND: 412, VK_TRACK_NEXT: 425, VK_TRACK_PREV: 424,
		VK_INFO: 457, VK_TELETEXT: 459,
		VK_0: 48, VK_1: 49, VK_2: 50, VK_3: 51, VK_4: 52,
		VK_5: 53, VK_6: 54, VK_7: 55, VK_8: 56, VK_9: 57
	};
	window.KeyEvent = window.KeyEvent || {};
	for (var k in keys) {
		window[k] = keys[k];
		window.KeyEvent[k] = keys[k];
	}

	var keyset = traced({
		RED: 0x1, GREEN: 0x2, YELLOW: 0x4, BLUE: 0x8, NAVIGATION: 0x10,
		VCR: 0x20, SCROLL: 0x40, INFO: 0x80, NUMERIC: 0x100, ALPHA: 0x200, OTHER: 0x400,
		value: 0x1f,
		setValue: function (v) {
			this.value = v;
			if (bridge)
				bridge.postMessage({ cmd: 'keyset', value: v });
			return v;
		},
		getMaximumValue: function () { return 0x1ff; }
	});

	var successor = false;
	var application = traced({
		privateData: { keyset: keyset, currentChannel: channel },
		visible: true,
		show: function () { this.visible = true; document.documentElement.style.visibility = ''; return true; },
		hide: function () { this.visible = false; document.documentElement.style.visibility = 'hidden'; return true; },
		activate: function () {},
		deactivate: function () {},
		/* an application hands over to another with createApplication() and then
		 * calls destroyApplication(); only one without a successor ends HbbTV */
		createApplication: function (uri) {
			var url = applicationUrl(uri);
			if (!url)
				return null;
			successor = true;
			window.location.href = url;
			return application;
		},
		destroyApplication: function () {
			if (!successor && bridge)
				bridge.postMessage({ cmd: 'exit' });
		},
		getOwnerApplication: function () { return application; }
	});

	/* WebKit closes only a window that a script opened and that has not
	 * moved on; an application that ends itself with close() ends HbbTV */
	if (window === window.top)
		window.close = function () {
			if (bridge)
				bridge.postMessage({ cmd: 'exit' });
		};

	var configuration = {
		preferredAudioLanguage: 'deu,eng',
		preferredSubtitleLanguage: 'deu,eng',
		preferredUILanguage: 'deu,eng',
		countryId: 'DEU',
		regionId: 0
	};

	var localSystem = { deviceID: 'neutrino', modelName: 'Neutrino', vendorName: 'Neutrino' };

	/* the live picture; Neutrino stops and resumes it around the videos itself */
	var broadcast = traced({
		playState: 2,
		fullScreen: true,
		bindToCurrentChannel: function () { this.playState = 2; return channel; },
		setChannel: function () {},
		prevChannel: function () {},
		nextChannel: function () {},
		release: function () {},
		stop: function () {},
		setFullScreen: function (f) { this.fullScreen = !!f; },
		getChannelConfig: function () {
			return { channelList: { length: 1, item: function () { return channel; },
				getChannelByTriplet: function () { return channel; } } };
		}
	});

	/* --- holes onto the picture --- */

	var nativeLoad = HTMLMediaElement.prototype.load;
	var nativeAppend = Node.prototype.appendChild;
	function nativeGetter(name) {
		return Object.getOwnPropertyDescriptor(HTMLMediaElement.prototype, name).get;
	}
	var nativeReadyState = nativeGetter('readyState');
	var nativeNetworkState = nativeGetter('networkState');
	var nativeError = nativeGetter('error');

	function holeSource() {
		var source = document.createElement('source');
		source.setAttribute('type', 'video/holepunch');
		source.setAttribute('src', 'data:,');
		source.setAttribute('data-neutrino-hole', '');
		return source;
	}

	/* a video object cannot load in WebKit, so its children are shown in its place */
	function punchObject(el) {
		if (el.__neutrinoHole)
			return;
		var video = document.createElement('video');
		video.setAttribute('style', 'position:absolute;left:0;top:0;width:100%;height:100%;');
		nativeAppend.call(video, holeSource());
		nativeAppend.call(el, video);
		el.__neutrinoHole = video;
		nativeLoad.call(video);
	}

	function punchMedia(el) {
		if (el.__neutrinoHole)
			return;
		el.removeAttribute('src');
		/* it would stay, WebKit does not know of the playback */
		el.removeAttribute('poster');
		el.__neutrinoHole = holeSource();
		nativeAppend.call(el, el.__neutrinoHole);
		nativeLoad.call(el);
	}

	/* --- playback through Neutrino --- */

	var states = new WeakMap();
	var current = null;
	/* the video/broadcast object whose size the live picture follows */
	var broadcastElement = null;

	/* An application may have its player in a frame. There is one picture, so
	 * all frames that reach the page share who plays, whose video/broadcast
	 * object counts and the window last sent. A frame may reach the page only
	 * once both have set the same document.domain. */
	Object.defineProperty(window, '__neutrinoShared', { value: { player: null, live: null, window: '' } });

	function shared() {
		try {
			return window.top.__neutrinoShared || window.__neutrinoShared;
		} catch (e) {
			return window.__neutrinoShared;
		}
	}

	/* another frame, unless it is gone */
	function other(frame) {
		return frame && frame !== window && !frame.closed ? frame : null;
	}

	function follow(el) {
		broadcastElement = el;
		shared().live = window;
	}

	function state(el) {
		var s = states.get(el);
		if (!s) {
			s = { src: '', started: false, paused: true, ended: false, time: 0, duration: NaN,
			      readyState: 0, playState: 0, speed: 0, fullScreen: false };
			states.set(el, s);
		}
		return s;
	}

	function windowOf(el) {
		/* an object shown through its fallback content has no box of its own */
		var hole = el instanceof HTMLObjectElement ? el.__neutrinoHole : null;
		var box = (hole || el).getBoundingClientRect();
		var r = { left: box.left, top: box.top, width: box.width, height: box.height };
		var page = window;
		try {
			for (; page.frameElement; page = page.parent) {
				var frame = page.frameElement, outer = frame.getBoundingClientRect();
				r.left += outer.left + frame.clientLeft;
				r.top += outer.top + frame.clientTop;
			}
		} catch (e) {
		}
		var w = page.innerWidth, h = page.innerHeight;
		var full = isBroadcast(el) ? broadcast.fullScreen : state(el).fullScreen;
		if (r.width <= 2 || r.height <= 2 || full ||
		    (r.left <= 0 && r.top <= 0 && r.left + r.width >= w && r.top + r.height >= h))
			return 'full';
		return Math.round(r.left) + ' ' + Math.round(r.top) + ' ' + Math.round(r.width) + ' ' + Math.round(r.height);
	}

	function followWindow() {
		var el = current || (broadcastElement && broadcastElement.isConnected ? broadcastElement : null);
		if (!el || other(shared().player) || (!current && other(shared().live)))
			return;
		var win = windowOf(el);
		if (win !== shared().window) {
			shared().window = win;
			send('window ' + win);
		}
	}
	setInterval(followWindow, 500);

	function start(el, url) {
		if (current && current !== el)
			stopCurrent();
		if (other(shared().player))
			shared().player.__neutrinoStop();
		var s = state(el);
		current = el;
		shared().player = window;
		if (el instanceof HTMLMediaElement)
			punchMedia(el);
		else
			punchObject(el);
		s.started = true;
		s.paused = false;
		if (s.ended)
			s.time = 0;
		s.ended = false;
		s.readyState = 0;
		shared().window = windowOf(el);
		send('window ' + shared().window);
		send('play ' + url);
		if (s.time > 0)
			send('seek ' + Math.round(s.time * 1000));
	}

	function release() {
		current = null;
		shared().player = null;
		shared().window = '';
	}

	function stopCurrent() {
		var el = current;
		if (!el)
			return;
		var s = state(el);
		s.started = false;
		s.paused = true;
		release();
		send('stop');
		if (el instanceof HTMLObjectElement)
			avState(el, 0);
	}
	window.__neutrinoStop = stopCurrent;

	/* OIPF A/V control object: <object type="video/mp4" data="..."> */

	function avState(el, st) {
		var s = state(el);
		if (s.playState === st)
			return;
		s.playState = st;
		trace('PlayStateChange', [st]);
		if (typeof el.onPlayStateChange === 'function') {
			try { el.onPlayStateChange(st); } catch (e) { console.log(e); }
		}
		var ev = new Event('PlayStateChange');
		ev.state = st;
		el.dispatchEvent(ev);
	}

	function isBroadcast(el) {
		return /^video\/broadcast/i.test(el.getAttribute('type') || '');
	}

	var av = traced({
		play: function (speed) {
			var s = state(this);
			speed = speed === undefined ? 1 : Number(speed);
			s.speed = speed;
			if (this === current && s.started) {
				if (speed === 0 && !s.paused) {
					send('pause');
					s.paused = true;
					avState(this, 2);
				} else if (speed !== 0 && s.paused) {
					send('resume');
					s.paused = false;
					avState(this, 1);
				}
				return true;
			}
			if (speed === 0)
				return true;
			var url = this.getAttribute('data');
			if (!url)
				return false;
			start(this, new URL(url, document.baseURI).href);
			avState(this, 3);
			return true;
		},
		stop: function () {
			if (this === current)
				stopCurrent();
			else
				avState(this, 0);
			state(this).time = 0;
			return true;
		},
		seek: function (ms) {
			var s = state(this);
			s.time = Number(ms) / 1000;
			s.ended = false;
			if (this === current && s.started)
				send('seek ' + Math.round(Number(ms)));
			return true;
		}
	});

	var objectMethods = {
		getOwnerApplication: function () { return application; },
		play: function (speed) { return isBroadcast(this) ? false : av.play.call(this, speed); },
		stop: function () { return isBroadcast(this) ? broadcast.stop() : av.stop.call(this); },
		seek: function (ms) { return isBroadcast(this) ? false : av.seek.call(this, ms); },
		setFullScreen: function (f) {
			if (isBroadcast(this)) {
				broadcast.setFullScreen(f);
				follow(this);
				punchObject(this);
			} else
				state(this).fullScreen = !!f;
			followWindow();
		},
		bindToCurrentChannel: function () {
			follow(this);
			punchObject(this);
			followWindow();
			return broadcast.bindToCurrentChannel();
		},
		setChannel: function (c) { return broadcast.setChannel(c); },
		prevChannel: function () { return broadcast.prevChannel(); },
		nextChannel: function () { return broadcast.nextChannel(); },
		release: function () { return isBroadcast(this) ? broadcast.release() : av.stop.call(this); },
		getChannelConfig: function () { return broadcast.getChannelConfig(); },
		selectComponent: function () {},
		unselectComponent: function () {},
		getComponents: function () { return []; }
	};
	var objectProperties = {
		configuration: function () { return configuration; },
		localSystem: function () { return localSystem; },
		currentChannel: function () { return channel; },
		playState: function () { return isBroadcast(this) ? broadcast.playState : state(this).playState; },
		fullScreen: function () { return isBroadcast(this) ? broadcast.fullScreen : state(this).fullScreen; },
		playPosition: function () { return Math.round(state(this).time * 1000); },
		playTime: function () { var d = state(this).duration; return isNaN(d) ? 0 : Math.round(d * 1000); },
		speed: function () { return state(this).speed; },
		error: function () { return state(this).playState === 6 ? 0 : undefined; }
	};
	var op = HTMLObjectElement.prototype;
	for (var m in objectMethods)
		Object.defineProperty(op, m, { value: objectMethods[m], configurable: true, writable: true });
	for (var p in objectProperties)
		Object.defineProperty(op, p, { get: objectProperties[p], configurable: true });

	window.oipfObjectFactory = {
		isObjectSupported: function (t) {
			return /^(application\/oipf|video\/broadcast|video\/mp4|video\/mpeg|application\/dash\+xml)/i.test(t);
		},
		createApplicationManagerObject: function () { return { getOwnerApplication: function () { return application; } }; },
		createConfigurationObject: function () { return { configuration: configuration, localSystem: localSystem }; },
		createVideoBroadcastObject: function () {
			var o = document.createElement('object');
			o.setAttribute('type', 'video/broadcast');
			return o;
		},
		createVideoMpegObject: function () {
			var o = document.createElement('object');
			o.setAttribute('type', 'video/mp4');
			return o;
		}
	};

	/* HTML5 <video> and <audio> */

	function fire(el, type) {
		el.dispatchEvent(new Event(type));
	}

	function tellReady(el) {
		['durationchange', 'loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough']
			.forEach(function (t) { fire(el, t); });
	}

	function sourceOf(el) {
		var s = state(el);
		if (s.src)
			return s.src;
		var source = el.querySelector('source[src]:not([data-neutrino-hole])');
		return source ? source.src : '';
	}

	/* WebKit's own media events would tell of a load that never happens */
	['loadstart', 'progress', 'suspend', 'abort', 'error', 'emptied', 'stalled', 'loadedmetadata',
	 'loadeddata', 'canplay', 'canplaythrough', 'playing', 'waiting', 'seeking', 'seeked', 'ended',
	 'durationchange', 'timeupdate', 'play', 'pause', 'ratechange'].forEach(function (type) {
		window.addEventListener(type, function (e) {
			if (e.isTrusted && e.target instanceof HTMLMediaElement)
				e.stopImmediatePropagation();
		}, true);
	});

	var mp = HTMLMediaElement.prototype;
	var mediaMethods = {
		play: function () {
			var s = state(this), src = sourceOf(this);
			if (!src)
				return Promise.reject(new DOMException('no source', 'NotSupportedError'));
			var resumed = this === current && s.started && s.paused;
			if (resumed)
				send('resume');
			else if (this !== current || !s.started)
				start(this, src);
			s.paused = false;
			fire(this, 'play');
			/* the first report tells of a start, nothing else ends the wait after a pause */
			if (resumed && s.readyState === 4)
				fire(this, 'playing');
			return Promise.resolve();
		},
		pause: function () {
			var s = state(this);
			if (this === current && !s.paused)
				send('pause');
			s.paused = true;
			fire(this, 'pause');
		},
		load: function () {
			if (this === current)
				stopCurrent();
			var s = state(this);
			s.readyState = 0;
			s.time = 0;
			s.duration = NaN;
			s.ended = false;
			if (this.autoplay && sourceOf(this))
				this.play();
		},
		canPlayType: function (t) {
			return /mp4|mpegurl|dash|mp2t|mpeg/i.test(t) ? 'probably' : '';
		}
	};
	for (var mm in mediaMethods)
		Object.defineProperty(mp, mm, { value: mediaMethods[mm], configurable: true, writable: true });

	Object.defineProperty(mp, 'src', {
		get: function () { return state(this).src; },
		set: function (v) {
			var s = state(this);
			if (this === current)
				stopCurrent();
			s.src = v ? new URL(v, document.baseURI).href : '';
			s.announced = false;
			s.time = 0;
			s.duration = NaN;
			s.readyState = 0;
			if (s.src && this.autoplay)
				this.play();
		},
		configurable: true
	});
	Object.defineProperty(mp, 'currentTime', {
		get: function () { return state(this).time; },
		set: function (v) {
			var s = state(this);
			s.time = Number(v) || 0;
			s.ended = false;
			if (this === current && s.started) {
				fire(this, 'seeking');
				send('seek ' + Math.round(s.time * 1000));
				fire(this, 'seeked');
			}
		},
		configurable: true
	});
	var mediaProperties = {
		currentSrc: function () { return sourceOf(this); },
		duration: function () { return state(this).duration; },
		paused: function () { return state(this).paused; },
		ended: function () { return state(this).ended; },
		readyState: function () { return state(this).readyState; },
		networkState: function () { return state(this).started ? 2 : 1; },
		error: function () { return null; }
	};
	for (var mq in mediaProperties)
		Object.defineProperty(mp, mq, { get: mediaProperties[mq], configurable: true });

	var setAttribute = Element.prototype.setAttribute;
	Element.prototype.setAttribute = function (name, value) {
		if (this instanceof HTMLMediaElement && String(name).toLowerCase() === 'src') {
			this.src = value;
			return;
		}
		return setAttribute.call(this, name, value);
	};

	/* --- dash.js --- */

	/* dash.js needs media source extensions, which this WebKit is built without: pages get this
	 * stand-in, which hands the manifest to Neutrino through their video element */
	var dashEvents = {
		CAN_PLAY: 'canPlay', ERROR: 'error', PLAYBACK_ENDED: 'playbackEnded', PLAYBACK_ERROR: 'playbackError',
		PLAYBACK_NOT_ALLOWED: 'playbackNotAllowed', PLAYBACK_PAUSED: 'playbackPaused',
		PLAYBACK_PLAYING: 'playbackPlaying', PLAYBACK_SEEKED: 'playbackSeeked',
		PLAYBACK_SEEKING: 'playbackSeeking', PLAYBACK_TIME_UPDATED: 'playbackTimeUpdated',
		PLAYBACK_WAITING: 'playbackWaiting', TEXT_TRACKS_ADDED: 'allTextTracksAdded'
	};
	var dashRelay = {
		canplay: dashEvents.CAN_PLAY, ended: dashEvents.PLAYBACK_ENDED, error: dashEvents.ERROR,
		pause: dashEvents.PLAYBACK_PAUSED, playing: dashEvents.PLAYBACK_PLAYING,
		seeked: dashEvents.PLAYBACK_SEEKED, seeking: dashEvents.PLAYBACK_SEEKING,
		timeupdate: dashEvents.PLAYBACK_TIME_UPDATED, waiting: dashEvents.PLAYBACK_WAITING
	};

	function dashPlayer() {
		var video = null, handlers = {}, autoplay = true;

		function emit(type, e) {
			e.type = type;
			(handlers[type] || []).slice().forEach(function (h) { h(e); });
		}
		function relay(e) {
			emit(dashRelay[e.type], e.type === 'error' ? { error: { code: 0, message: 'playback failed' } } : {});
		}
		function nothing() {}

		var player = {
			initialize: function (view, url, auto, start) {
				autoplay = auto !== false;
				if (view)
					player.attachView(view);
				if (url)
					player.attachSource(url, start);
			},
			attachView: function (view) {
				video = view;
				video.autoplay = false;
				for (var t in dashRelay)
					video.addEventListener(t, relay);
			},
			attachSource: function (url, start) {
				video.src = url || '';
				if (start)
					video.currentTime = start;
				if (url && autoplay)
					video.play();
			},
			destroy: function () {
				if (!video)
					return;
				video.src = '';
				for (var t in dashRelay)
					video.removeEventListener(t, relay);
				video = null;
			},
			on: function (type, h) { (handlers[type] = handlers[type] || []).push(h); },
			off: function (type, h) {
				var list = handlers[type] || [], i = list.indexOf(h);
				if (i >= 0)
					list.splice(i, 1);
			},
			play: function () { video.play(); },
			pause: function () { video.pause(); },
			seek: function (t) { video.currentTime = t; },
			time: function () { return video ? video.currentTime : 0; },
			duration: function () { return video ? video.duration : NaN; },
			isPaused: function () { return !video || video.paused; },
			getDVRWindowSize: function () { return Infinity; },
			getTracksFor: function () { return []; },
			getCurrentTrackFor: function () { return null; },
			updateSettings: nothing,
			attachVttRenderingDiv: nothing,
			setCurrentTrack: nothing,
			setTextTrack: nothing
		};
		return player;
	}

	var dashjs = { MediaPlayer: function () { return { create: dashPlayer }; } };
	dashjs.MediaPlayer.events = dashEvents;
	dashjs.MediaPlayer.errors = {};
	/* a page that loads the real library anyway keeps the stand-in */
	Object.defineProperty(window, 'dashjs', { get: function () { return dashjs; }, set: function () {}, configurable: true });

	/* --- hls.js --- */

	/* the same for hls.js: the playlist goes to Neutrino, which chooses among its levels */
	var hlsEvents = {
		MEDIA_ATTACHING: 'hlsMediaAttaching', MEDIA_ATTACHED: 'hlsMediaAttached',
		MEDIA_DETACHING: 'hlsMediaDetaching', MEDIA_DETACHED: 'hlsMediaDetached',
		MANIFEST_LOADING: 'hlsManifestLoading', MANIFEST_LOADED: 'hlsManifestLoaded',
		MANIFEST_PARSED: 'hlsManifestParsed', LEVEL_SWITCHED: 'hlsLevelSwitched',
		LEVEL_LOADED: 'hlsLevelLoaded', AUDIO_TRACKS_UPDATED: 'hlsAudioTracksUpdated',
		AUDIO_TRACK_SWITCHED: 'hlsAudioTrackSwitched', SUBTITLE_TRACKS_UPDATED: 'hlsSubtitleTracksUpdated',
		FRAG_LOADED: 'hlsFragLoaded', FRAG_BUFFERED: 'hlsFragBuffered', FRAG_CHANGED: 'hlsFragChanged',
		ERROR: 'hlsError', DESTROYING: 'hlsDestroying'
	};

	function Hls(config) {
		var hls = this;
		this.config = Object.assign({ startPosition: -1 }, config);
		this.url = null;
		this.media = null;
		this.levels = [];
		this.audioTracks = [];
		this.subtitleTracks = [];
		this.audioTrackController = { audioTracks: this.audioTracks, audioTrack: -1 };
		this.currentLevel = this.audioTrack = this.subtitleTrack = -1;
		/* a page puts its own members on the object and lists them */
		Object.defineProperty(this, '_handlers', { value: {}, writable: true });
		Object.defineProperty(this, '_failed', { value: function () {
			hls.trigger(hlsEvents.ERROR, { type: Hls.ErrorTypes.NETWORK_ERROR,
				details: Hls.ErrorDetails.MANIFEST_LOAD_ERROR, fatal: true, url: hls.url });
		} });
	}
	Hls.version = '1.5.0';
	Hls.Events = hlsEvents;
	Hls.ErrorTypes = { NETWORK_ERROR: 'networkError', MEDIA_ERROR: 'mediaError', KEY_SYSTEM_ERROR: 'keySystemError',
		MUX_ERROR: 'muxError', OTHER_ERROR: 'otherError' };
	Hls.ErrorDetails = { MANIFEST_LOAD_ERROR: 'manifestLoadError' };
	Hls.DefaultConfig = {};
	Hls.isSupported = function () { return true; };

	Hls.prototype = {
		constructor: Hls,
		on: function (type, handler, context) {
			(this._handlers[type] = this._handlers[type] || []).push({ call: handler, context: context || this });
			return this;
		},
		once: function (type, handler, context) {
			this.on(type, handler, context);
			this._handlers[type].slice(-1)[0].once = true;
			return this;
		},
		off: function (type, handler) {
			this._handlers[type] = (this._handlers[type] || []).filter(function (h) {
				return handler && h.call !== handler;
			});
			return this;
		},
		emit: function (type) {
			var args = Array.prototype.slice.call(arguments, 1), list = this._handlers[type] || [];
			this._handlers[type] = list.filter(function (h) { return !h.once; });
			list.forEach(function (h) { h.call.apply(h.context, args); });
			return list.length > 0;
		},
		trigger: function (type, data) { return this.emit(type, type, data); },
		loadSource: function (url) {
			var hls = this;
			this.url = url = new URL(url, document.baseURI).href;
			this.levels = [{ url: [url], bitrate: 0, width: 0, height: 0, name: '' }];
			this.trigger(hlsEvents.MANIFEST_LOADING, { url: url });
			this._open();
			/* the page adds its handlers after this call */
			setTimeout(function () {
				if (hls.url !== url)
					return;
				var data = { levels: hls.levels, audioTracks: [], subtitleTracks: [], subtitles: [], url: url,
					firstLevel: 0, audio: true, video: true, altAudio: false };
				hls.trigger(hlsEvents.MANIFEST_LOADED, data);
				hls.trigger(hlsEvents.MANIFEST_PARSED, data);
			}, 0);
		},
		attachMedia: function (view) {
			var hls = this;
			this.detachMedia();
			this.media = view;
			view.addEventListener('error', this._failed);
			this.trigger(hlsEvents.MEDIA_ATTACHING, { media: view });
			this._open();
			setTimeout(function () {
				if (hls.media === view)
					hls.trigger(hlsEvents.MEDIA_ATTACHED, { media: view });
			}, 0);
		},
		detachMedia: function () {
			if (!this.media)
				return;
			this.trigger(hlsEvents.MEDIA_DETACHING, {});
			this.media.removeEventListener('error', this._failed);
			this.media.src = '';
			this.media = null;
			this.trigger(hlsEvents.MEDIA_DETACHED, {});
		},
		destroy: function () {
			this.trigger(hlsEvents.DESTROYING, {});
			this.detachMedia();
			this.url = null;
			this._handlers = {};
		}
	};
	['startLoad', 'stopLoad', 'swapAudioCodec', 'recoverMediaError'].forEach(function (name) {
		Hls.prototype[name] = function () {};
	});
	/* a page waits for the length before it plays: that of the playlist, or
	 * of the first level it lists */
	function playlist(url, listed) {
		return fetch(url).then(function (r) {
			return r.ok ? r.text() : Promise.reject(new Error('HTTP ' + r.status));
		}).then(function (text) {
			var level = /^#EXT-X-STREAM-INF:.*\s+(?:#.*\s+)*([^#\s].*)$/m.exec(text);
			if (level && !listed)
				return playlist(new URL(level[1].trim(), url).href, true);
			var total = 0;
			text.replace(/^#EXTINF:([\d.]+)/gm, function (line, seconds) { total += Number(seconds); });
			return /^#EXT-X-ENDLIST/m.test(text) ? total : Infinity;
		});
	}

	/* tells of a source that can play, before Neutrino opens it */
	function announce(el, url, duration) {
		var s = state(el);
		if (s.src !== url || s.started || s.announced)
			return;
		s.announced = true;
		s.duration = duration;
		s.readyState = 4;
		tellReady(el);
	}

	Object.defineProperty(Hls.prototype, '_open', { value: function () {
		var video = this.media, auto = video && video.autoplay;
		if (!video || !this.url)
			return;
		/* the position to start from comes before the start */
		video.autoplay = false;
		video.src = this.url;
		if (this.config.startPosition > 0)
			video.currentTime = this.config.startPosition;
		video.autoplay = auto;
		if (auto)
			video.play();
		var url = this.url, tell = announce.bind(null, video, url);
		playlist(url).then(tell, function () { tell(NaN); });
	} });
	Object.defineProperty(window, 'Hls', { get: function () { return Hls; }, set: function () {}, configurable: true });

	/* --- what Neutrino reports back --- */

	window.__neutrinoMedia = function (line) {
		if (other(shared().player)) {
			shared().player.__neutrinoMedia(line);
			return;
		}
		var el = current;
		if (!el)
			return;
		var s = state(el);
		var p = line.split(' ');
		var object = el instanceof HTMLObjectElement;
		if (p[0] === 'position') {
			var duration = Number(p[2]) / 1000;
			var first = s.readyState < 4;
			s.time = Number(p[1]) / 1000;
			if (first || (duration && duration !== s.duration))
				s.duration = duration || NaN;
			s.readyState = 4;
			if (object) {
				/* a report sent before a pause arrived must not undo it */
				if (p[3] === 'playing' && !s.paused && s.playState !== 1)
					avState(el, 1);
				return;
			}
			if (first) {
				if (!s.announced)
					tellReady(el);
				fire(el, 'playing');
			}
			fire(el, 'timeupdate');
		} else if (p[0] === 'ended' || p[0] === 'error') {
			s.started = false;
			s.paused = true;
			s.ended = p[0] === 'ended';
			release();
			if (object)
				avState(el, s.ended ? 5 : 6);
			else if (s.ended) {
				fire(el, 'pause');
				fire(el, 'ended');
			} else
				fire(el, 'error');
		}
	};

	/* what the video objects look like, for NEUTRINO_HBBTV_DEBUG */
	window.__neutrinoDump = function () {
		var list = document.querySelectorAll('object, video');
		for (var i = 0; i < list.length; i++) {
			var el = list[i], r = el.getBoundingClientRect(), hole = el.__neutrinoHole;
			var parent = el.parentElement;
			console.log('dump: ' + el.tagName + ' type=' + el.getAttribute('type') +
				' rect=' + Math.round(r.left) + ',' + Math.round(r.top) + ',' + Math.round(r.width) + 'x' + Math.round(r.height) +
				' display=' + getComputedStyle(el).display + ' parent=' + (parent ? parent.tagName + '.' + parent.className : '-') +
				' hole=' + (hole ? hole.tagName : 'none') +
				(hole && hole.tagName === 'VIDEO' ? ' hole-rect=' + JSON.stringify(hole.getBoundingClientRect()) +
					' ready=' + nativeReadyState.call(hole) + ' network=' + nativeNetworkState.call(hole) +
					' error=' + (nativeError.call(hole) ? nativeError.call(hole).code : 'none') : '') +
				(el === broadcastElement ? ' [broadcast]' : '') + (el === current ? ' [current]' : ''));
		}
	};

	/* A site's script may name what its page offers, for a remote client to
	 * choose from without keys: window.__neutrinoSite = { entries: function ()
	 * giving [{ title, kind, group }], open: function (entry), and where the
	 * site can, search: function (text) and busy: function () telling that
	 * entries are on their way. */
	var ENTRIES = 150;
	var entries = [];

	function entryName(e, n) {
		return n + '. ' + e.title + (e.kind ? ' (' + e.kind + ')' : '');
	}

	function listEntries(out) {
		var site = window.__neutrinoSite, all = [];
		try {
			all = site.entries() || [];
			if (out && site.busy && site.busy())
				out.push('Entries are loading.');
		} catch (e) {
		}
		entries = all;
		if (!out || !entries.length)
			return;
		out.push('Entries, to open with tv_select by number or name' + (site.search ? '; tv_input searches' : '') + ':');
		var group;
		entries.slice(0, ENTRIES).forEach(function (e, i) {
			if (e.group !== group) {
				group = e.group;
				if (group)
					out.push(group + ':');
			}
			out.push(' ' + entryName(e, i + 1));
		});
		if (all.length > ENTRIES)
			out.push(' ... and ' + (all.length - ENTRIES) + ' more, to open by name');
	}

	/* the answers are for the client: nothing when done, else why not */
	window.__neutrinoSelect = function (answer) {
		var site = window.__neutrinoSite;
		/* the numbers are those of the list the client read */
		if (site && !entries.length)
			listEntries(null);
		if (!site || !entries.length)
			return 'this page names no entries; it takes ok, back and the keys of tv_key';
		var want = String(answer).trim().toLowerCase(), found = [];
		entries.forEach(function (e, i) {
			if (e.title.toLowerCase() == want)
				found.push(i);
		});
		if (!found.length && /^\d+$/.test(want) && want >= 1 && want <= entries.length)
			found.push(want - 1);
		if (!found.length)
			entries.forEach(function (e, i) {
				if (e.title.toLowerCase().indexOf(want) >= 0)
					found.push(i);
			});
		if (!found.length)
			return 'no entry "' + answer + '"; tv_screen lists them';
		if (found.length > 1)
			return '"' + answer + '" fits several, take a number: ' + found.slice(0, 10).map(function (i) {
				return entryName(entries[i], i + 1) + (entries[i].group ? ' in ' + entries[i].group : '');
			}).join(', ');
		try {
			site.open(entries[found[0]]);
		} catch (e) {
			return 'the page could not open it: ' + e;
		}
		return '';
	};

	window.__neutrinoInput = function (text) {
		var site = window.__neutrinoSite;
		if (!site || !site.search)
			return 'this page takes no text; its own search works with the keys of tv_key';
		try {
			site.search(String(text));
		} catch (e) {
			return 'the page could not search: ' + e;
		}
		return '';
	};

	/* what a remote client reads with tv_screen: the page, what the
	 * application highlights, the entries a site's script names and the text
	 * on screen */
	window.__neutrinoScreen = function () {
		function text(el) {
			return (el.innerText || '').replace(/\s+/g, ' ').trim();
		}
		var out = [];
		if (document.title)
			out.push('Page: ' + document.title);
		var marked = [];
		var a = document.activeElement;
		if (a && a !== document.body && text(a))
			marked.push(text(a));
		var mark = /(^|[\s_-])(focus|focused|selected|active|current|highlight)($|[\s_-])/i;
		var list = document.querySelectorAll('[class]');
		for (var i = 0; i < list.length && marked.length < 5; i++) {
			var el = list[i];
			if (typeof el.className !== 'string' || !mark.test(el.className) || !el.getClientRects().length)
				continue;
			var t = text(el);
			if (t && t.length < 200 && marked.indexOf(t) < 0)
				marked.push(t);
		}
		if (marked.length)
			out.push('Highlighted: ' + marked.join(' | '));
		/* the largest heading names what a detail page is about */
		var heading = '', size = 0;
		var heads = document.querySelectorAll('h1, h2, h3, [class*="title"], [class*="Title"], [class*="headline"], [class*="Headline"]');
		for (var h = 0; h < heads.length; h++) {
			var e = heads[h], t2 = text(e);
			if (t2.length < 3 || t2.length > 120 || !e.getClientRects().length)
				continue;
			var fs = parseFloat(getComputedStyle(e).fontSize) || 0;
			if (fs > size) {
				size = fs;
				heading = t2;
			}
		}
		if (heading)
			out.push('Heading: ' + heading);
		entries = [];
		if (window.__neutrinoSite)
			listEntries(out);
		/* with entries the text is what describes them */
		var most = entries.length ? 600 : 2000;
		var body = document.body ? document.body.innerText.replace(/[ \t]+/g, ' ').replace(/\s*\n\s*/g, '\n').trim() : '';
		if (body.length > most)
			body = body.substr(0, most) + ' ...';
		if (body)
			out.push('Text:\n' + body);
		/* and what the application shows in frames */
		for (var f = 0; f < window.frames.length; f++) {
			try {
				if (window.frames[f].innerWidth && window.frames[f].innerHeight)
					out.push(window.frames[f].__neutrinoScreen());
			} catch (e) {
			}
		}
		return out.join('\n');
	};

	/* an application that ends or removes its player stops the video */
	window.addEventListener('pagehide', stopCurrent);
	new MutationObserver(function () {
		if (current && !current.isConnected)
			stopCurrent();
		if (shared().player && shared().player.closed) {
			release();
			send('stop');
		}
	}).observe(document, { childList: true, subtree: true });

	/* a keyboard's backspace deletes while text is typed and is the back
	 * key everywhere else */
	if (bridge) {
		var typing = function (el) {
			return !!el && (el.isContentEditable || el.tagName == 'TEXTAREA' ||
				(el.tagName == 'INPUT' && !/^(button|checkbox|color|file|hidden|image|radio|range|reset|submit)$/.test(el.type)));
		};
		document.addEventListener('focusin', function (e) {
			bridge.postMessage({ cmd: 'typing', value: typing(e.target) });
		}, true);
		document.addEventListener('focusout', function () {
			bridge.postMessage({ cmd: 'typing', value: false });
		}, true);
	}
})();
