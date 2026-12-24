/*
	neutrino-hbbtv: shows an HbbTV application full screen with a transparent
	background over the picture of the box and passes the remote control keys
	to it. Started by Neutrino (gui/hbbtv.cpp), which plays its videos.

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public
	License as published by the Free Software Foundation; either
	version 2 of the License, or (at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
	General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wpe/webkit.h>
#ifdef HBBTV_XKB
#include <xkbcommon/xkbcommon.h>
#endif

#ifndef BACKEND_LIBRARY
#define BACKEND_LIBRARY "libWPEBackend-neutrino.so"
#endif
#ifndef HBBTV_SCRIPT
#define HBBTV_SCRIPT "/usr/share/neutrino-hbbtv/hbbtv.js"
#endif
#ifndef HBBTV_SITES
#define HBBTV_SITES "/usr/share/neutrino-hbbtv/sites"
#endif

/* the longest line for Neutrino, and the longest text of a page in one */
#define LINE_MAX_LENGTH 65536
#define TEXT_MAX_LENGTH 16384

#define USER_AGENT "Mozilla/5.0 (Linux armv7l) AppleWebKit/605.1.15 (KHTML, like Gecko) " \
	"HbbTV/1.5.1 (+DRM; Neutrino; Neutrino; 1.0; 1.0;) FVC/5.0"

static GMainLoop *loop;
static WebKitWebView *view;
static gboolean debug;
/* Neutrino plays the application's videos; lines over this socket */
static int control_fd = -1;
static GString *control_in;

/* keyCode values of the HbbTV key set (OIPF DAE, KeyEvent VK_*); keys that
 * a keyboard has as well go in as real key events (sym), the others are
 * made up in the page */
static struct {
	unsigned short key;
	int code;
	uint32_t sym;
} keymap[] = {
	{ KEY_UP, 38, WPE_KEY_Up }, { KEY_DOWN, 40, WPE_KEY_Down },
	{ KEY_LEFT, 37, WPE_KEY_Left }, { KEY_RIGHT, 39, WPE_KEY_Right },
	{ KEY_OK, 13, WPE_KEY_Return }, { KEY_ENTER, 13, WPE_KEY_Return }, { KEY_SELECT, 13, WPE_KEY_Return },
	{ KEY_BACK, 461, 0 }, { KEY_BACKSPACE, 461, 0 },
	{ KEY_RED, 403, 0 }, { KEY_GREEN, 404, 0 }, { KEY_YELLOW, 405, 0 }, { KEY_BLUE, 406, 0 },
	{ KEY_PLAY, 415, 0 }, { KEY_PAUSE, 19, 0 }, { KEY_PLAYPAUSE, 402, 0 }, { KEY_STOP, 413, 0 },
	{ KEY_FASTFORWARD, 417, 0 }, { KEY_FORWARD, 417, 0 }, { KEY_REWIND, 412, 0 },
	{ KEY_NEXT, 425, 0 }, { KEY_PREVIOUS, 424, 0 },
	{ KEY_0, 48, WPE_KEY_0 }, { KEY_1, 49, WPE_KEY_1 }, { KEY_2, 50, WPE_KEY_2 }, { KEY_3, 51, WPE_KEY_3 },
	{ KEY_4, 52, WPE_KEY_4 }, { KEY_5, 53, WPE_KEY_5 }, { KEY_6, 54, WPE_KEY_6 }, { KEY_7, 55, WPE_KEY_7 },
	{ KEY_8, 56, WPE_KEY_8 }, { KEY_9, 57, WPE_KEY_9 },
	{ KEY_INFO, 457, 0 }, { KEY_TEXT, 459, 0 },
};

/* exit is the back key of the page, held it ends the browser */
static gboolean exit_is_back;

/* the page has a text field in focus */
static gboolean typing;

/* an ordinary page wants real key events: exit is its back key, there are
 * remote controls with no other, and the page has its own way to end. An
 * HbbTV application opened from a menu keeps its own keys, exit included
 * as its back. */
static void use_page_keys(gboolean hbbtv)
{
	exit_is_back = TRUE;
	if (hbbtv)
		return;
	for (size_t i = 0; i < G_N_ELEMENTS(keymap); i++) {
		if (keymap[i].key == KEY_BACK || keymap[i].key == KEY_BACKSPACE) {
			keymap[i].code = 27;
			keymap[i].sym = WPE_KEY_Escape;
		} else if (keymap[i].key == KEY_PLAY || keymap[i].key == KEY_PAUSE || keymap[i].key == KEY_PLAYPAUSE) {
			keymap[i].code = 179;
			keymap[i].sym = WPE_KEY_AudioPlay;
		}
	}
}

static struct wpe_view_backend *wpe_backend;

/* the colour key that started HbbTV, for the application once it listens */
static int start_key;

/* leave: an HbbTV application that does not take the key is at its start,
 * and the browser ends */
static void send_key(size_t i, gboolean pressed, gboolean leave)
{
	char script[512];
	int code = keymap[i].code;

	if (keymap[i].sym) {
		struct wpe_input_keyboard_event event = {
			.time = g_get_monotonic_time() / 1000,
			.key_code = keymap[i].sym,
			.hardware_key_code = keymap[i].key + 8,
			.pressed = pressed,
		};
		wpe_view_backend_dispatch_keyboard_event(wpe_backend, &event);
		return;
	}
	/* KeyboardEvent cannot be constructed with a keyCode, HbbTV apps read only that */
	snprintf(script, sizeof(script),
		"(function(){var t=document.activeElement||document.body||document;"
		"var e=new KeyboardEvent('%s',{bubbles:true,cancelable:true});"
		"Object.defineProperty(e,'keyCode',{get:function(){return %d;}});"
		"Object.defineProperty(e,'which',{get:function(){return %d;}});"
		"if(t.dispatchEvent(e)&&%d)window.webkit.messageHandlers.neutrino.postMessage({cmd:'exit'});})();",
		pressed ? "keydown" : "keyup", code, code, leave && pressed);
	webkit_web_view_evaluate_javascript(view, script, -1, NULL, NULL, NULL, NULL, NULL);
}

static size_t key_index(int code)
{
	for (size_t i = 0; i < G_N_ELEMENTS(keymap); i++)
		if (keymap[i].code == code)
			return i;
	return G_N_ELEMENTS(keymap);
}

/* presses and releases the key with the HbbTV code in data */
static gboolean press_key(gpointer data)
{
	size_t i = key_index(GPOINTER_TO_INT(data));

	if (i < G_N_ELEMENTS(keymap)) {
		send_key(i, TRUE, FALSE);
		send_key(i, FALSE, FALSE);
	}
	return G_SOURCE_REMOVE;
}

static size_t key_of_device(unsigned code)
{
	for (size_t i = 0; i < G_N_ELEMENTS(keymap); i++)
		if (keymap[i].key == code)
			return i;
	return G_N_ELEMENTS(keymap);
}

#ifdef HBBTV_XKB
static struct xkb_state *xkb;

static char *vconsole(const char *key)
{
	char *text = NULL, *value = NULL;

	if (!g_file_get_contents("/etc/vconsole.conf", &text, NULL, NULL))
		return NULL;
	gchar **lines = g_strsplit(text, "\n", -1);
	size_t len = strlen(key);
	for (gchar **l = lines; *l; l++)
		if (!strncmp(*l, key, len) && (*l)[len] == '=') {
			g_free(value);
			value = g_strdup(g_strstrip(*l + len + 1));
			g_strdelimit(value, "\"'", ' ');
			g_strstrip(value);
		}
	g_strfreev(lines);
	g_free(text);
	if (value && !*value) {
		g_free(value);
		value = NULL;
	}
	return value;
}

/* the layout of the console, as systemd keeps it in vconsole.conf */
static void open_layout(void)
{
	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);

	if (!context)
		return;
	char *layout = vconsole("XKBLAYOUT"), *variant = vconsole("XKBVARIANT");
	char *model = vconsole("XKBMODEL"), *options = vconsole("XKBOPTIONS");
	if (!layout && (layout = vconsole("KEYMAP")))
		layout[strcspn(layout, "-")] = '\0';
	struct xkb_rule_names names = { .layout = layout, .variant = variant, .model = model, .options = options };
	struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!keymap) {
		struct xkb_rule_names none = { 0 };
		keymap = xkb_keymap_new_from_names(context, &none, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	if (keymap) {
		xkb = xkb_state_new(keymap);
		xkb_keymap_unref(keymap);
	}
	xkb_context_unref(context);
	g_free(layout);
	g_free(variant);
	g_free(model);
	g_free(options);
}

/* the other keys of a keyboard reach the page as they are labelled, so text
 * can be typed into a search field */
static void send_typed_key(unsigned code, gboolean pressed)
{
	static const struct {
		const char *name;
		uint32_t modifier;
	} modifiers[] = {
		{ XKB_MOD_NAME_SHIFT, wpe_input_keyboard_modifier_shift },
		{ XKB_MOD_NAME_CTRL, wpe_input_keyboard_modifier_control },
		{ XKB_MOD_NAME_ALT, wpe_input_keyboard_modifier_alt },
	};

	if (!xkb)
		return;
	xkb_keycode_t keycode = code + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb, keycode);
	xkb_state_update_key(xkb, keycode, pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
	if (sym == XKB_KEY_NoSymbol)
		return;
	uint32_t active = 0;
	for (size_t i = 0; i < G_N_ELEMENTS(modifiers); i++)
		if (xkb_state_mod_name_is_active(xkb, modifiers[i].name, XKB_STATE_MODS_EFFECTIVE) > 0)
			active |= modifiers[i].modifier;
	struct wpe_input_keyboard_event event = {
		.time = g_get_monotonic_time() / 1000,
		.key_code = sym,
		.hardware_key_code = keycode,
		.pressed = pressed,
		.modifiers = active,
	};
	wpe_view_backend_dispatch_keyboard_event(wpe_backend, &event);
}
#endif

static void control_send(const char *line);

/* ends the browser; Neutrino tells a remote client why */
static void quit(const char *why)
{
	char line[32];

	snprintf(line, sizeof(line), "exit %s", why);
	control_send(line);
	g_main_loop_quit(loop);
}

/* Neutrino's inactivity timer sees none of the keys read here: a key press
 * tells it, once a minute at most, that somebody is there */
static void report_input(void)
{
	static gint64 last;
	gint64 now = g_get_monotonic_time();

	if (last && now - last < 60 * G_USEC_PER_SEC)
		return;
	last = now;
	control_send("input");
}

/* a key of the remote control, from the input devices or from Neutrino:
 * value 1 down, 2 held, 0 up, as the input devices give it */
static void device_key(unsigned code, int value)
{
	if (value == 1) {
		report_input();
		/* Neutrino looks at what the page highlights after a key */
		control_send("pressed");
	}
	/* keyboards and PC remote controls have Esc and a home page key */
	if (code == KEY_ESC)
		code = KEY_EXIT;
	else if (code == KEY_HOMEPAGE)
		code = KEY_HOME;
	if (code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) {
		if (value)
			control_send(code == KEY_VOLUMEUP ? "volume up" : "volume down");
		return;
	}
	if (code == KEY_MUTE) {
		if (value == 1)
			control_send("volume mute");
		return;
	}
	gboolean leave = FALSE;
	if (code == KEY_EXIT && exit_is_back) {
		/* held, it leaves whatever the page does */
		if (value == 2)
			quit("key");
		code = KEY_BACK;
		leave = TRUE;
	}
	if (value == 2)
		return;
	if (code == KEY_EXIT || code == KEY_HOME || code == KEY_POWER) {
		if (value)
			quit("key");
		return;
	}
	size_t i = key_of_device(code);
#ifdef HBBTV_XKB
	/* in a text field backspace deletes, it is the back key only elsewhere */
	if (code == KEY_BACKSPACE && typing)
		i = G_N_ELEMENTS(keymap);
#endif
	if (i == G_N_ELEMENTS(keymap)) {
#ifdef HBBTV_XKB
		send_typed_key(code, value != 0);
#endif
		return;
	}
	if (debug)
		fprintf(stderr, "neutrino-hbbtv: key %u %s -> %d%s\n", code, value ? "down" : "up",
			keymap[i].code, keymap[i].sym ? " (key event)" : "");
	send_key(i, value != 0, leave);
}

static gboolean input_cb(GIOChannel *channel, GIOCondition cond, gpointer data)
{
	struct input_event ev;
	int fd = g_io_channel_unix_get_fd(channel);

	(void)data;
	if (cond & (G_IO_HUP | G_IO_ERR))
		return G_SOURCE_REMOVE;
	while (read(fd, &ev, sizeof(ev)) == sizeof(ev))
		if (ev.type == EV_KEY)
			device_key(ev.code, ev.value);
	return G_SOURCE_CONTINUE;
}

static int has_key(const unsigned long *keys, unsigned key)
{
	return (keys[key / (8 * sizeof(long))] >> (key % (8 * sizeof(long)))) & 1;
}

static gboolean dump(gpointer data)
{
	(void)data;
	webkit_web_view_evaluate_javascript(view, "window.__neutrinoDump && window.__neutrinoDump();",
		-1, NULL, NULL, NULL, NULL, NULL);
	return G_SOURCE_CONTINUE;
}

/* every input device with an OK or Enter key is a remote control or keyboard */
static void open_inputs(void)
{
	DIR *dir = opendir("/dev/input");
	struct dirent *de;

	if (!dir)
		return;
	while ((de = readdir(dir))) {
		char path[300];
		unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = { 0 };

		if (strncmp(de->d_name, "event", 5))
			continue;
		snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) < 0 ||
		    (!has_key(keys, KEY_OK) && !has_key(keys, KEY_ENTER))) {
			close(fd);
			continue;
		}
		/* while the browser runs the keys are its alone; Neutrino must not
		 * replay them when it continues */
		ioctl(fd, EVIOCGRAB, 1);
		GIOChannel *channel = g_io_channel_unix_new(fd);
		g_io_channel_set_close_on_unref(channel, TRUE);
		g_io_add_watch(channel, G_IO_IN | G_IO_HUP | G_IO_ERR, input_cb, NULL);
		g_io_channel_unref(channel);
	}
	closedir(dir);
}

/* an application asks for the colour keys through its keyset (red 0x1 to
 * blue 0x8); the first one that takes the start key gets it */
static void control_send(const char *line);

/* what the start key brings belongs to the page a remote client waits for */
static gboolean press_start_key(gpointer data)
{
	press_key(data);
	control_send("load finished key");
	return G_SOURCE_REMOVE;
}

static void keyset_changed(int value)
{
	if (start_key < 403 || start_key > 406 || !(value & (1 << (start_key - 403))))
		return;
	control_send("load started key");
	g_timeout_add(300, press_start_key, GINT_TO_POINTER(start_key));
	start_key = 0;
}

/* a text as a string of a script, whatever it holds */
static void append_js_string(GString *script, const char *text)
{
	char *valid = g_utf8_make_valid(text, -1);

	g_string_append_c(script, '"');
	for (const char *p = valid; *p; p = g_utf8_next_char(p)) {
		gunichar c = g_utf8_get_char(p);
		if (c < ' ' || c == '"' || c == '\'' || c == '\\' || c == '<' || c == 0x2028 || c == 0x2029)
			g_string_append_printf(script, "\\u%04x", c);
		else
			g_string_append_unichar(script, c);
	}
	g_string_append_c(script, '"');
	g_free(valid);
}

static void control_send(const char *line)
{
	if (control_fd < 0 || strchr(line, '\n') || strlen(line) > LINE_MAX_LENGTH)
		return;
	if (debug)
		fprintf(stderr, "neutrino-hbbtv: -> %s\n", line);
	char *l = g_strconcat(line, "\n", NULL);
	if (write(control_fd, l, strlen(l)) < 0)
		fprintf(stderr, "neutrino-hbbtv: control: %s\n", g_strerror(errno));
	g_free(l);
}

/* a text on one line, as Neutrino reads it */
static void append_line_text(GString *line, const char *text)
{
	for (const char *p = text; *p && line->len < TEXT_MAX_LENGTH; p++) {
		if (*p == '\n')
			g_string_append(line, "\\n");
		else if (*p == '\\')
			g_string_append(line, "\\\\");
		else if ((unsigned char)*p >= ' ')
			g_string_append_c(line, *p);
	}
}

/* a text of the page for Neutrino; a screen starts with the address, which
 * the page does not get to name */
static void reply(const char *what, const char *address, JSCValue *value)
{
	char *text = value && jsc_value_is_string(value) ? jsc_value_to_string(value) : g_strdup("");
	GString *line = g_string_new(what);

	if (address) {
		append_line_text(line, address);
		g_string_append(line, "\\n");
	}
	append_line_text(line, text);
	control_send(line->str);
	g_string_free(line, TRUE);
	g_free(text);
	if (value)
		g_object_unref(value);
}

static void screen_ready(GObject *object, GAsyncResult *result, gpointer data)
{
	WebKitWebView *v = WEBKIT_WEB_VIEW(object);
	const char *uri = webkit_web_view_get_uri(v);

	(void)data;
	reply("screen ", uri ? uri : "", webkit_web_view_evaluate_javascript_finish(v, result, NULL));
}

static void answer_ready(GObject *object, GAsyncResult *result, gpointer data)
{
	JSCValue *value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(object), result, NULL);

	(void)data;
	if (value)
		reply("answer ", NULL, value);
	else
		control_send("answer the page did not take it");
}

/* what a remote client chose or typed, for the script of the page */
static void ask_page(const char *function, const char *text)
{
	GVariantDict arguments;

	g_variant_dict_init(&arguments, NULL);
	g_variant_dict_insert(&arguments, "text", "s", text);
	webkit_web_view_call_async_javascript_function(view, function, -1, g_variant_dict_end(&arguments),
		NULL, NULL, NULL, answer_ready, NULL);
}

/* "key <code>" is a key Neutrino got from a remote client, a whole press;
 * "key <code> <value>" one event of the keyboard of a window, as an input
 * device gives it. Codes are those of the input devices. "describe" asks
 * for the screen text, "select <entry>" and "input <text>" are for the
 * entries a page names there and get an "answer" */
static void control_line(const char *line)
{
	if (g_str_has_prefix(line, "key ")) {
		unsigned code;
		int value;
		int n = sscanf(line + 4, "%u %d", &code, &value);
		if (n == 2) {
			device_key(code, value);
		} else if (n == 1) {
			device_key(code, 1);
			device_key(code, 0);
		}
	} else if (g_strcmp0(line, "describe") == 0) {
		webkit_web_view_evaluate_javascript(view, "window.__neutrinoScreen ? window.__neutrinoScreen() : document.title",
			-1, NULL, NULL, NULL, screen_ready, NULL);
	} else if (g_str_has_prefix(line, "select ")) {
		ask_page("return window.__neutrinoSelect(text);", line + 7);
	} else if (g_str_has_prefix(line, "input ")) {
		ask_page("return window.__neutrinoInput(text);", line + 6);
	} else {
		GString *script = g_string_new("window.__neutrinoMedia && window.__neutrinoMedia(");
		append_js_string(script, line);
		g_string_append(script, ");");
		webkit_web_view_evaluate_javascript(view, script->str, -1, NULL, NULL, NULL, NULL, NULL);
		g_string_free(script, TRUE);
	}
}

static gboolean control_cb(GIOChannel *channel, GIOCondition cond, gpointer data)
{
	char buf[1024];
	ssize_t n;

	(void)channel;
	(void)data;
	if (cond & (G_IO_HUP | G_IO_ERR)) {
		g_main_loop_quit(loop);
		return G_SOURCE_REMOVE;
	}
	while ((n = read(control_fd, buf, sizeof(buf))) > 0)
		g_string_append_len(control_in, buf, n);
	if (n == 0) {
		g_main_loop_quit(loop);
		return G_SOURCE_REMOVE;
	}
	char *end;
	while ((end = strchr(control_in->str, '\n'))) {
		*end = 0;
		control_line(control_in->str);
		g_string_erase(control_in, 0, end - control_in->str + 1);
	}
	return G_SOURCE_CONTINUE;
}

static void open_control(void)
{
	const char *fd = g_getenv("NEUTRINO_HBBTV_FD");

	if (!fd)
		return;
	control_fd = atoi(fd);
	fcntl(control_fd, F_SETFD, FD_CLOEXEC);
	fcntl(control_fd, F_SETFL, fcntl(control_fd, F_GETFL) | O_NONBLOCK);
	control_in = g_string_new(NULL);
	GIOChannel *channel = g_io_channel_unix_new(control_fd);
	g_io_add_watch(channel, G_IO_IN | G_IO_HUP | G_IO_ERR, control_cb, NULL);
	g_io_channel_unref(channel);
}

/* A page asks for what its video needs; what the browser itself tells
 * Neutrino about the screen, the keys and the page is not for a page to say. */
static gboolean page_line(const char *line)
{
	static const char *const verbs[] = { "window", "play", "seek", "stop", "pause", "resume", "title", "drm",
		"resolve", "prepare" };
	size_t len = strcspn(line, " ");

	for (size_t i = 0; i < G_N_ELEMENTS(verbs); i++)
		if (strlen(verbs[i]) == len && !strncmp(line, verbs[i], len))
			return TRUE;
	return FALSE;
}

static void script_message(WebKitUserContentManager *manager, JSCValue *value, gpointer data)
{
	(void)manager;
	(void)data;
	if (!jsc_value_is_object(value))
		return;
	JSCValue *cmd = jsc_value_object_get_property(value, "cmd");
	char *s = jsc_value_to_string(cmd);
	if (g_strcmp0(s, "exit") == 0)
		quit("page");
	else if (g_strcmp0(s, "keyset") == 0) {
		JSCValue *v = jsc_value_object_get_property(value, "value");
		keyset_changed(jsc_value_to_int32(v));
		g_object_unref(v);
	}
	else if (g_strcmp0(s, "typing") == 0) {
		JSCValue *v = jsc_value_object_get_property(value, "value");
		typing = jsc_value_to_boolean(v);
		g_object_unref(v);
	}
	else if (g_strcmp0(s, "media") == 0) {
		JSCValue *line = jsc_value_object_get_property(value, "line");
		char *l = jsc_value_to_string(line);
		if (page_line(l))
			control_send(l);
		g_free(l);
		g_object_unref(line);
	}
	g_free(s);
	g_object_unref(cmd);
}

/* "onid.tsid.sid[:name]" of the channel the application belongs to */
static char *channel_script(const char *arg)
{
	unsigned onid = 0, tsid = 0, sid = 0;
	const char *name = strchr(arg, ':');

	sscanf(arg, "%u.%u.%u", &onid, &tsid, &sid);
	GString *script = g_string_new(NULL);
	g_string_printf(script, "window.__neutrinoChannel={ccid:'ccid:%u.%u.%u',name:", onid, tsid, sid);
	append_js_string(script, name ? name + 1 : "");
	g_string_append_printf(script, ",onid:%u,tsid:%u,sid:%u,channelType:0,idType:15,dsd:'',majorChannel:0};",
		onid, tsid, sid);
	return g_string_free(script, FALSE);
}

/* NEUTRINO_HBBTV_APPS: "<organisation>.<application>=<address>" of each
 * application the channel signals, separated by blanks */
static char *apps_script(const char *apps)
{
	GString *script = g_string_new("window.__neutrinoApps={");
	char **list = g_strsplit(apps, " ", -1);

	for (char **app = list; *app; app++) {
		char *url = strchr(*app, '=');

		if (!url)
			continue;
		*url++ = 0;
		append_js_string(script, *app);
		g_string_append_c(script, ':');
		append_js_string(script, url);
		g_string_append_c(script, ',');
	}
	g_strfreev(list);
	g_string_append(script, "};");
	return g_string_free(script, FALSE);
}

static void add_script(WebKitUserContentManager *manager, const char *source)
{
	WebKitUserScript *us = webkit_user_script_new(source, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
		WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, NULL, NULL);
	webkit_user_content_manager_add_script(manager, us);
	webkit_user_script_unref(us);
}

/* scripts for single services, after hbbtv.js; each looks at the address
 * itself and does nothing elsewhere */
static void add_site_scripts(WebKitUserContentManager *manager)
{
	struct dirent **names;
	int n = scandir(HBBTV_SITES, &names, NULL, alphasort);
	for (int i = 0; i < n; i++) {
		size_t len = strlen(names[i]->d_name);
		char *source = NULL;
		if (len > 3 && !strcmp(names[i]->d_name + len - 3, ".js")) {
			char *path = g_build_filename(HBBTV_SITES, names[i]->d_name, NULL);
			if (g_file_get_contents(path, &source, NULL, NULL))
				add_script(manager, source);
			g_free(source);
			g_free(path);
		}
		free(names[i]);
	}
	if (n >= 0)
		free(names);
}

static void add_scripts(WebKitUserContentManager *manager, const char *channel)
{
	char *source = NULL;
	const char *apps = g_getenv("NEUTRINO_HBBTV_APPS");

	if (apps) {
		char *script = apps_script(apps);
		add_script(manager, script);
		g_free(script);
	}
	if (channel) {
		char *script = channel_script(channel);
		add_script(manager, script);
		g_free(script);
	}
	if (!g_file_get_contents(HBBTV_SCRIPT, &source, NULL, NULL)) {
		fprintf(stderr, "neutrino-hbbtv: %s missing\n", HBBTV_SCRIPT);
		return;
	}
	add_script(manager, source);
	g_free(source);
	add_site_scripts(manager);
	const char *page = g_getenv("NEUTRINO_HBBTV_PAGE");
	if (page && *page && g_file_get_contents(page, &source, NULL, NULL)) {
		add_script(manager, source);
		g_free(source);
	}
}

static void load_changed(WebKitWebView *v, WebKitLoadEvent event, gpointer data)
{
	static char *first;

	(void)data;
	/* an application the red key brought that leaves its first page, the
	 * bar, for another: exit goes back there as in one opened from a menu */
	if (event == WEBKIT_LOAD_COMMITTED) {
		const char *uri = webkit_web_view_get_uri(v);
		size_t n = strcspn(uri, "?#");
		if (!first)
			first = g_strndup(uri, n);
		else if (strlen(first) != n || strncmp(first, uri, n))
			exit_is_back = TRUE;
		typing = FALSE;
	}
	if (event == WEBKIT_LOAD_COMMITTED || event == WEBKIT_LOAD_FINISHED)
		fprintf(stderr, "neutrino-hbbtv: %s %s\n",
			event == WEBKIT_LOAD_COMMITTED ? "committed" : "finished", webkit_web_view_get_uri(v));
	/* a remote client waits for the page a key brought */
	if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_FINISHED) {
		char *line = g_strdup_printf("load %s %s", event == WEBKIT_LOAD_STARTED ? "started" : "finished",
			webkit_web_view_get_uri(v));
		control_send(line);
		g_free(line);
	}
}

static gboolean load_failed(WebKitWebView *v, WebKitLoadEvent event, char *uri, GError *error, gpointer data)
{
	(void)v;
	(void)event;
	(void)data;
	fprintf(stderr, "neutrino-hbbtv: loading %s failed: %s\n", uri, error->message);
	char *line = g_strdup_printf("load failed %s", uri);
	control_send(line);
	g_free(line);
	return FALSE;
}

static gboolean web_process_terminated(WebKitWebView *v, WebKitWebProcessTerminationReason reason, gpointer data)
{
	(void)v;
	(void)data;
	fprintf(stderr, "neutrino-hbbtv: web process terminated (%d)\n", reason);
	quit("crash");
	return TRUE;
}
/* a box has little memory: past these the web processes give memory back
 * and are ended in the end, instead of starving Neutrino; a web app like
 * Joyn's takes 350 MB when it starts its player */
static void limit_memory(WebKitWebContext **context)
{
	WebKitMemoryPressureSettings *settings = webkit_memory_pressure_settings_new();
	webkit_memory_pressure_settings_set_memory_limit(settings, 100);
	webkit_memory_pressure_settings_set_kill_threshold(settings, 1.5);
	webkit_network_session_set_memory_pressure_settings(settings);
	webkit_memory_pressure_settings_set_memory_limit(settings, 400);
	webkit_memory_pressure_settings_set_kill_threshold(settings, 1.2);
	/* a large page is above the default thresholds all the time, and above
	 * them its compiled scripts are thrown away every 30 seconds; the
	 * strict one first, it has to stay above the other */
	webkit_memory_pressure_settings_set_strict_threshold(settings, 0.95);
	webkit_memory_pressure_settings_set_conservative_threshold(settings, 0.85);
	*context = g_object_new(WEBKIT_TYPE_WEB_CONTEXT, "memory-pressure-settings", settings, NULL);
	webkit_memory_pressure_settings_free(settings);
}

/* cookies beside the pages' other data, so that the consents and logins a
 * page keeps in them outlast the browser */
static void keep_cookies(void)
{
	WebKitNetworkSession *session = webkit_network_session_get_default();
	const char *dir = webkit_website_data_manager_get_base_data_directory(
		webkit_network_session_get_website_data_manager(session));
	if (!dir)
		return;
	char *file = g_build_filename(dir, "cookies.sqlite", NULL);
	webkit_cookie_manager_set_persistent_storage(webkit_network_session_get_cookie_manager(session),
		file, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
	g_free(file);
}

/* the languages the pages are asked for, most wanted first */
static void set_languages(WebKitWebContext *context)
{
	const char *languages = g_getenv("NEUTRINO_HBBTV_LANGUAGES");
	if (!languages || !*languages)
		return;
	char **list = g_strsplit(languages, ",", -1);
	webkit_web_context_set_preferred_languages(context, (const char * const *) list);
	g_strfreev(list);
}

int main(int argc, char **argv)
{
	if (g_getenv("NEUTRINO_HBBTV_PAGE"))
		use_page_keys(!g_strcmp0(g_getenv("NEUTRINO_HBBTV_PAGE_KEYS"), "hbbtv"));
	if (argc < 2) {
		fprintf(stderr, "usage: %s <url> [onid.tsid.sid[:name]]\n", argv[0]);
		return 1;
	}
	setenv("WPE_BACKEND_LIBRARY", BACKEND_LIBRARY, 0);
	/* the optimising compiler takes a box more time and memory than its code gives back */
	if ((int64_t)sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE) < 2LL << 30)
		setenv("JSC_useDFGJIT", "0", 0);
	debug = g_getenv("NEUTRINO_HBBTV_DEBUG") != NULL;
	if (g_getenv("NEUTRINO_HBBTV_START_KEY"))
		start_key = atoi(g_getenv("NEUTRINO_HBBTV_START_KEY"));

	loop = g_main_loop_new(NULL, FALSE);

	wpe_backend = wpe_view_backend_create();
	WebKitWebViewBackend *backend = webkit_web_view_backend_new(wpe_backend, NULL, NULL);
	WebKitSettings *settings = webkit_settings_new_with_settings(
		"user-agent", USER_AGENT,
		"enable-page-cache", FALSE,
		"enable-write-console-messages-to-stdout", debug,
		NULL);
	/* before anything creates the network session */
	WebKitWebContext *context;
	limit_memory(&context);
	keep_cookies();
	set_languages(context);

	const char *proxy = g_getenv("NEUTRINO_HBBTV_PROXY");
	if (proxy) {
		WebKitNetworkProxySettings *ps = webkit_network_proxy_settings_new(proxy, NULL);
		webkit_network_session_set_proxy_settings(webkit_network_session_get_default(),
			WEBKIT_NETWORK_PROXY_MODE_CUSTOM, ps);
		webkit_network_proxy_settings_free(ps);
	}

	WebKitUserContentManager *manager = webkit_user_content_manager_new();
	add_scripts(manager, argc > 2 ? argv[2] : NULL);
	webkit_user_content_manager_register_script_message_handler(manager, "neutrino", NULL);
	g_signal_connect(manager, "script-message-received::neutrino", G_CALLBACK(script_message), NULL);

	view = g_object_new(WEBKIT_TYPE_WEB_VIEW, "backend", backend, "settings", settings,
		"user-content-manager", manager, "web-context", context, NULL);
	g_object_unref(context);
	g_object_unref(settings);
	g_object_unref(manager);

	WebKitColor transparent = { 0, 0, 0, 0 };
	webkit_web_view_set_background_color(view, &transparent);
	g_signal_connect(view, "web-process-terminated", G_CALLBACK(web_process_terminated), NULL);
	g_signal_connect(view, "load-changed", G_CALLBACK(load_changed), NULL);
	g_signal_connect(view, "load-failed", G_CALLBACK(load_failed), NULL);

	/* in a window of a desktop the keys are the compositor's: Neutrino
	 * passes them on, and the input devices stay untouched */
	if (g_strcmp0(g_getenv("NEUTRINO_HBBTV_KEYS"), "forward")) {
#ifdef HBBTV_XKB
		open_layout();
#endif
		open_inputs();
	}
	open_control();
	if (debug)
		g_timeout_add_seconds(5, dump, NULL);
	webkit_web_view_load_uri(view, argv[1]);
	g_main_loop_run(loop);

	g_object_unref(view);
	g_main_loop_unref(loop);
	return 0;
}
