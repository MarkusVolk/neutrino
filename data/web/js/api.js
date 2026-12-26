// Calls of /api/v1. A session or a paired device signs the browser in by
// cookie; a request that changes something then carries the CSRF token
// that GET /api/v1/session hands out.

const state = { csrf: "", level: "public", authenticated: false, device: "", secure: false, httpsPort: 0, httpPort: 0 };

/* The texts come from the box, in the language its OSD is set to; a text
 * the box lacks shows as its name. Placeholders are written {name}. */
let texts = {};
let lang = "en";

export async function loadTexts() {
	try {
		const r = await api("texts");
		texts = r.texts || {};
		lang = r.language || "en";
	} catch { /* an older box: the names show */ }
	document.documentElement.lang = lang;
}

export const language = () => lang;

const fill = (s, vars) => vars ? s.replace(/\{(\w+)\}/g, (m, k) => (k in vars ? String(vars[k]) : m)) : s;

export function tr(key, vars) {
	return fill(texts[key] ?? key, vars);
}

/* a count: key.one, key.few, key.many or key.other, as the language has them */
export function trn(key, n, vars = {}) {
	const form = new Intl.PluralRules(lang).select(n);
	const s = texts[`${key}.${form}`] ?? texts[`${key}.other`] ?? key;
	return fill(s, { n, ...vars });
}

/* a text with nodes in it, such as a link: the pieces for h() */
export function trx(key, nodes) {
	return (texts[key] ?? key).split(/(\{\w+\})/).filter(Boolean)
		.map((part) => { const m = part.match(/^\{(\w+)\}$/); return m && m[1] in nodes ? nodes[m[1]] : part; });
}

/* an error of the API in the language of the box where it has words for
 * the code, else as the API put it */
export class ApiError extends Error {
	constructor(status, problem) {
		const code = (problem.type || "").replace("/errors/", "");
		const own = texts[`error.${code.replace(/-/g, "_")}`];
		super(own || problem.detail || problem.title || `HTTP ${status}`);
		this.status = status;
		this.code = code;
		this.problem = problem;
	}
}

export async function api(path, { method = "GET", body } = {}) {
	const init = { method, headers: {}, credentials: "same-origin" };
	if (body !== undefined) {
		init.headers["Content-Type"] = "application/json";
		init.body = JSON.stringify(body);
	}
	if (method !== "GET" && state.csrf)
		init.headers["X-CSRF-Token"] = state.csrf;
	const r = await fetch(`/api/v1/${path}`, init);
	if (r.status === 202 || r.status === 204)
		return null;
	if (!r.ok) {
		let problem = {};
		try { problem = await r.json(); } catch { /* not JSON */ }
		throw new ApiError(r.status, problem);
	}
	return r.json();
}

/* Sends a file to an extension in pieces, one of a chosen folder with its path
 * in there. The answer says where to go on, so what arrived before a lost
 * connection, or in an earlier try, is not sent again. */
export async function upload(id, file, { progress = () => {}, signal } = {}) {
	const piece = 4 << 20, name = encodeURIComponent(file.webkitRelativePath || file.name);
	for (let at = 0, misses = 0; ;) {
		const query = `name=${name}&offset=${at}&size=${file.size}&modified=${file.lastModified}`;
		const init = { method: "PUT", headers: { "Content-Type": "application/octet-stream" }, credentials: "same-origin",
			body: file.slice(at, at + piece), signal };
		if (state.csrf)
			init.headers["X-CSRF-Token"] = state.csrf;
		let r;
		try {
			r = await fetch(`/api/v1/ext/${id}/upload?${query}`, init);
		} catch (e) {
			if (signal?.aborted || ++misses > 5)
				throw e;
			await new Promise((done) => setTimeout(done, misses * 2000));
			continue;
		}
		const answer = await r.json().catch(() => ({}));
		if (!r.ok && !(r.status === 409 && answer.received !== undefined && answer.received !== at))
			throw new ApiError(r.status, answer);
		misses = 0;
		at = answer.received;
		progress(at);
		if (answer.complete)
			return;
	}
}

// every page of a paged list
export async function all(path) {
	const items = [];
	let cursor = "";
	for (let i = 0; i < 50; i++) {
		const sep = path.includes("?") ? "&" : "?";
		const page = await api(cursor ? `${path}${sep}cursor=${encodeURIComponent(cursor)}` : path);
		items.push(...(page.items || []));
		if (!page.next_cursor)
			break;
		cursor = page.next_cursor;
	}
	return items;
}

export async function session() {
	const s = await api("session");
	state.csrf = s.csrf || "";
	state.level = s.level || "public";
	state.authenticated = !!s.authenticated;
	state.device = s.device || "";
	state.secure = !!s.secure;
	state.httpsPort = s.https_port || 0;
	state.httpPort = s.http_port || 0;
	return s;
}

/* a box at home answers HTTPS with a certificate of its own, which a player
   such as mpv refuses; there it gets the plain address, which needs no
   sign-in at home either */
export function playerUrl(url) {
	const u = new URL(url);
	const home = /^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|127\.|169\.254\.)/.test(u.hostname)
		|| /^\[(f[cd]|fe80|::1)/i.test(u.hostname) || u.hostname === "localhost"
		|| /\.(local|lan|home|home\.arpa|fritz\.box)$/i.test(u.hostname);
	if (u.protocol !== "https:" || !state.httpPort || !home)
		return url;
	u.protocol = "http:";
	u.port = state.httpPort === 80 ? "" : String(state.httpPort);
	return u.toString();
}

// the same page over HTTPS, where a phone can be paired; empty without HTTPS
export function httpsUrl(path = location.pathname + location.search + location.hash) {
	if (location.protocol === "https:" || !state.httpsPort)
		return "";
	const port = state.httpsPort === 443 ? "" : `:${state.httpsPort}`;
	return `https://${location.hostname.includes(":") ? `[${location.hostname}]` : location.hostname}${port}${path}`;
}

// a name for this device on the TV and in the list of paired devices
export function deviceName() {
	const ua = navigator.userAgent;
	const android = ua.match(/Android [^;)]*;\s*([^;)]+?)(?: Build|\))/);
	if (android && android[1] !== "K")
		return android[1].trim().slice(0, 64);
	if (/iPhone/.test(ua)) return "iPhone";
	if (/iPad/.test(ua)) return "iPad";
	if (/Android/.test(ua)) return "Android device";
	const browser = /Firefox\//.test(ua) ? "Firefox" : /Edg\//.test(ua) ? "Edge" : /Chrome\//.test(ua) ? "Chrome" : /Safari\//.test(ua) ? "Safari" : "Browser";
	const os = /Windows/.test(ua) ? "Windows" : /Mac OS/.test(ua) ? "macOS" : /Linux/.test(ua) ? "Linux" : "";
	return os ? `${browser} on ${os}` : browser;
}

export async function pairWithCode(code) {
	await api("pair", { method: "POST", body: { code, name: deviceName() } });
	return session();
}

/* asks the TV; onDigits(digits) once the question is shown, resolves once
 * someone said yes there */
export async function pairOnTv(onDigits) {
	const ask = await fetch("/api/v1/pair/request", {
		method: "POST", credentials: "same-origin",
		headers: { "Content-Type": "application/json" },
		body: JSON.stringify({ name: deviceName() }),
	});
	const first = await ask.json().catch(() => ({}));
	if (ask.status !== 202)
		throw new ApiError(ask.status, first);
	onDigits(first.digits);
	for (;;) {
		await new Promise((r) => setTimeout(r, 1500));
		const r = await fetch(`/api/v1/pair/wait/${first.id}`, { credentials: "same-origin" });
		if (r.status === 202)
			continue;
		const body = await r.json().catch(() => ({}));
		if (!r.ok)
			throw new ApiError(r.status, body);
		return session();
	}
}

export function level() {
	return state.level;
}

const order = ["public", "read", "write", "system"];

export function may(needed) {
	return order.indexOf(state.level) >= order.indexOf(needed);
}

export function key(name) {
	return api("osd/remote/key", { method: "POST", body: { name } });
}

export function osdUrl() {
	return `/api/v1/osd/screenshot?osd=true&video=false&crop=true&format=png&at=${Date.now() % 4294967296}`;
}

/* The selection colour of the box's OSD theme becomes the accent of the page,
 * lighter or darker where it would not stand out enough against the page's own
 * background (contrast 3:1 for controls). Backgrounds and text stay the
 * page's, light or dark as the browser asks. */
function luminance(hex) {
	const c = [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16) / 255)
		.map((v) => v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4);
	return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
}

function contrast(a, b) {
	const [x, y] = [luminance(a), luminance(b)].sort((p, q) => q - p);
	return (x + 0.05) / (y + 0.05);
}

/* the colour in its own hue, changed as little as the contrast allows */
function standOut(hex, grounds) {
	const fits = (c) => grounds.every((ground) => contrast(c, ground) >= 3);
	if (fits(hex))
		return hex;
	const rgb = [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16) / 255);
	const max = Math.max(...rgb), min = Math.min(...rgb), d = max - min, sum = max + min;
	const at = rgb.indexOf(max);
	const hue = d ? (at * 4 + 12 + 2 * (rgb[(at + 1) % 3] - rgb[(at + 2) % 3]) / d) % 12 : 0;
	const saturation = d ? d / (1 - Math.abs(sum - 1)) : 0;
	const step = luminance(grounds[0]) < 0.18 ? 0.01 : -0.01;
	for (let l = sum / 2 + step; l > 0 && l < 1; l += step) {
		const a = saturation * Math.min(l, 1 - l);
		const c = "#" + [0, 8, 4].map((n) => {
			const k = (n + hue) % 12;
			return Math.round(255 * (l - a * Math.max(-1, Math.min(k - 3, 9 - k, 1)))).toString(16).padStart(2, "0");
		}).join("");
		if (fits(c))
			return c;
	}
	return null;
}

function cssHex(name) {
	const v = getComputedStyle(document.documentElement).getPropertyValue(name).trim();
	return /^#[0-9a-f]{6}$/i.test(v) ? v : null;
}

export async function applyTheme() {
	const root = document.documentElement.style;
	let theme = null;
	const apply = () => {
		root.removeProperty("--accent");
		root.removeProperty("--accent-fg");
		root.removeProperty("--radius");
		if (!theme)
			return;
		if (!theme.rounded)
			root.setProperty("--radius", "3px");
		const panel = cssHex("--panel"), bg = cssHex("--bg");
		if (!panel || !bg || !/^#[0-9a-f]{6}$/i.test(theme.accent))
			return;
		const accent = standOut(theme.accent, [panel, bg]);
		if (!accent)
			return;
		let text = theme.accent_text;
		if (!/^#[0-9a-f]{6}$/i.test(text) || contrast(accent, text) < 4.5)
			text = contrast(accent, "#ffffff") >= contrast(accent, "#000000") ? "#ffffff" : "#000000";
		root.setProperty("--accent", accent);
		root.setProperty("--accent-fg", text);
	};
	/* a theme chosen on the box shows without reloading the page */
	const load = async () => {
		try {
			const t = await api("theme");
			/* the language changed on the box: the page in the new one */
			if (t.language && t.language !== lang && Object.keys(texts).length) {
				location.reload();
				return;
			}
			if (JSON.stringify(t) === JSON.stringify(theme))
				return;
			theme = t;
		} catch {
			return;
		}
		apply();
	};
	await load();
	matchMedia("(prefers-color-scheme: dark)").addEventListener("change", apply);
	document.addEventListener("visibilitychange", () => { if (!document.hidden) load(); });
	setInterval(() => { if (!document.hidden) load(); }, 30000);
}
