/*
	HbbTV: runs neutrino-hbbtv with the application of the running channel

	The browser draws on the display itself and reads the remote control
	while it runs. Neutrino keeps live TV, timers and its interfaces going
	and only stops painting; it takes the display back when the application
	ends, the channel changes or the box leaves the mode it started in. Keys of remote
	clients go to the browser as "key <code>" (codes of the input device);
	for tv_screen it answers "describe" with "screen <text>", where the text
	has its newlines and backslashes escaped. A page whose script names
	entries there takes "select <entry>" and "input <text>" and says what
	speaks against it with "answer <text>".

	The application's videos are played by the box: the browser sends lines
	such as "play <url>", "pause", "resume", "seek <ms>", "stop", "title
	<text>" for what the next play is and "window <x> <y> <w> <h>" (in the
	application's 1280x720) or "window full" over a socket on its fd 3, and
	gets "position <ms> <ms> playing|paused", "ended" and "error" back. A
	page's script may ask for "resolve <arg>" and "prepare" instead, see
	CHbbtvPage. "input" says a key was pressed, for
	the inactivity timer. "load started|finished|failed <address>" and
	"exit key|page|crash" tell a remote client when a page is there and why
	the browser ended.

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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <atomic>
#include <thread>
#include <vector>

#include <algorithm>

#include <global.h>
#include <gui/audiomute.h>
#include <gui/widget/menue.h>
#include <gui/widget/msgbox.h>
#include <driver/volume.h>
#include <neutrino.h>
#include <gui/osd_helpers.h>
#include <driver/abstime.h>
#include <driver/framebuffer.h>
#ifdef ENABLE_LCD4LINUX
#include <driver/lcd4l.h>
#endif
#include <driver/rcinput.h>
#include <driver/record.h>
#include <driver/shutdown_count.h>
#include <gui/hbbtv.h>
#include <gui/infoviewer.h>
#include <gui/movieplayer.h>
#include <gui/widget/remote_ui.h>
#include <hardware/video.h>
#include <system/helpers.h>
#include <zapit/getservices.h>
#include <zapit/zapit.h>

extern cVideo *videoDecoder;
extern char **environ;

#define CONTROL_FD 3
#define DISPLAY_FD 4

static std::string browser()
{
	static std::string path = find_executable("neutrino-hbbtv");
	return path;
}

bool CHbbtv::available()
{
	return !browser().empty();
}

static bool shown;
static CAitApp shown_app;
static bool close_wanted;

bool CHbbtv::open(CAitApp *app)
{
	if (shown && app)
		*app = shown_app;
	return shown;
}

void CHbbtv::close()
{
	close_wanted = shown;
}

/* why the last one ended, for a remote client that finds live TV again */
static std::string ended_why;
static time_t ended_at;

std::string CHbbtv::ended(int within)
{
	return time(NULL) - ended_at <= within ? ended_why : "";
}

namespace
{
	/* a remote client waits until the page is through with what it began */
	struct settle_wait
	{
		std::function<void()> done;
		int64_t next;
		int64_t until;
		bool looked;
		std::string last;
		/* since when the page is not loading */
		int64_t calm;
		/* the page showed something new since the client waits */
		bool changed;
	};
}
static std::vector<settle_wait> settling;
#define QUIET_MS	600

bool CHbbtv::whenSettled(const std::function<void()> &done, int timeout_ms)
{
	if (!shown)
		return false;
	settle_wait w = { done, 0, time_monotonic_ms() + timeout_ms, false, "", 0, false };
	settling.push_back(w);
	return true;
}

/* the running channel with its applications, when one can start */
static bool current_apps(t_channel_id &id, std::string &channel, std::vector<CAitApp> &apps)
{
	if (!CHbbtv::available() || shown || CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_tv)
		return false;
	{
		CServiceManager::ChannelGuard guard;
		CZapitChannel *ch = CZapit::getInstance()->GetCurrentChannel();
		if (!ch)
			return false;
		id = ch->getChannelID();
		channel = to_string(ch->getOriginalNetworkId()) + "." + to_string(ch->getTransportStreamId()) + "." +
			  to_string(ch->getServiceId()) + ":" + ch->getName();
	}
	return CZapit::getInstance()->GetAitApps(id, apps);
}

/* the application the red key starts on the running channel */
static bool autostart_app(t_channel_id &id, std::string &channel, CAitApp &app)
{
	std::vector<CAitApp> apps;
	if (!current_apps(id, channel, apps))
		return false;
	for (size_t i = 0; i < apps.size(); i++)
		if (apps[i].control_code == CAitApp::AUTOSTART)
		{
			app = apps[i];
			return true;
		}
	return false;
}

bool CHbbtv::hasAutostart()
{
	t_channel_id id;
	std::string channel;
	CAitApp app;
	return autostart_app(id, channel, app);
}

bool CHbbtv::startAutostart()
{
	t_channel_id id;
	std::string channel;
	CAitApp app;
	if (!autostart_app(id, channel, app))
		return false;
	/* on a TV set the application runs already and gets this red */
	run(app, id, channel, 403);
	return true;
}

bool CHbbtv::startPage(const CHbbtvPage &page)
{
	if (!available() || shown)
		return false;
	/* a page needs no broadcast application: it starts in any mode, with
	   the running channel as context when there is one */
	t_channel_id id = 0;
	std::string channel;
	{
		CServiceManager::ChannelGuard guard;
		CZapitChannel *ch = CZapit::getInstance()->GetCurrentChannel();
		if (ch)
		{
			id = ch->getChannelID();
			channel = to_string(ch->getOriginalNetworkId()) + "." + to_string(ch->getTransportStreamId()) + "." +
				  to_string(ch->getServiceId()) + ":" + ch->getName();
		}
	}
	CAitApp ait_app;
	ait_app.url = page.url;
	ait_app.name = page.name;
	run(ait_app, id, channel, 0, &page);
	return true;
}

bool CHbbtv::start(const std::string &url)
{
	t_channel_id id;
	std::string channel;
	std::vector<CAitApp> apps;
	if (!current_apps(id, channel, apps))
		return false;
	for (size_t i = 0; i < apps.size(); i++)
	{
		if (apps[i].url == url)
		{
			run(apps[i], id, channel, apps[i].control_code == CAitApp::AUTOSTART ? 403 : 0);
			return true;
		}
	}
	return false;
}

/* the browser's side: the application's video, played by the box instead
 * of the browser, keys of remote clients and the screen text */
class CHbbtvControl
{
	private:
		int fd;
		bool active;
		bool paused;
		int64_t next_report;
		std::string input;
		std::string screen_text;
		bool screen_new;
		std::string answer_text;
		bool answer_new;
		/* "load started|finished|failed <address>" and "exit <why>" */
		bool page_loading;
		std::string page_failed;
		std::string exit_why;
		bool loaded;
		/* an ordinary page has no TV underneath: the player stays taken */
		bool keep;
		std::string resolver;
		pid_t resolving;
		int resolving_fd;
		bool resolve_plays;
		std::string resolved;
		std::vector<std::pair<int, int> > skip_ranges;
		int skip_last;
		/* "drm <license> [<certificate>]": the next play is a manifest
		 * with Widevine */
		std::string drm_license;
		std::string drm_certificate;
		/* a stream with Widevine came while it is switched off */
		bool widevine_off;
		/* a stream opens beside the main loop: that takes up to a minute,
		 * and the page may stop it or ask for another one meanwhile */
		std::thread loader;
		bool loading;
		/* -1 while it opens, then whether it did */
		std::atomic<int> load_result;
		int pending_seek;
		/* for an external display: the page, what it highlights, the video
		 * that plays and where it is */
		std::string page_title;
		std::string highlighted;
		std::string heading;
		std::string play_title;
		/* "title <text>": what the next play is, from a page that knows it */
		std::string next_title;
		int play_position;
		int play_duration;
		int64_t next_display;
		int64_t next_describe;
		/* after a key: once the page reacted, and once more for a slow one */
		int64_t quick_describe[2];
		bool displayed;

		static std::string clock(int ms)
		{
			char buf[32];
			snprintf(buf, sizeof(buf), "%d:%02d:%02d", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60);
			return buf;
		}

		/* a page plays what is on the web, not the files and devices of the box */
		static bool on_the_web(const std::string &url)
		{
			return !strncasecmp(url.c_str(), "http://", 7) || !strncasecmp(url.c_str(), "https://", 8);
		}

		static std::string screen_line(const std::string &text, const std::string &key)
		{
			size_t pos = text.compare(0, key.size(), key) == 0 ? 0 : text.find("\n" + key);
			if (pos == std::string::npos)
				return "";
			pos += (pos ? 1 : 0) + key.size();
			return text.substr(pos, text.find('\n', pos) - pos);
		}

		void send(const std::string &line)
		{
			std::string l = line + "\n";
			if (write(fd, l.data(), l.size()) < 0)
				printf("[hbbtv] control: %m\n");
		}

		void claim()
		{
			if (loaded)
				close();
			else if (!active)
			{
				CNeutrinoApp::getInstance()->lockPlayBack();
				active = true;
			}
		}

		void play(const std::string &url, const std::string &audio = "", const std::string &title = "")
		{
			if (!on_the_web(url) || (!audio.empty() && !on_the_web(audio)))
			{
				send("error");
				return;
			}
			cPlayback *playback = CMoviePlayerGui::getPlayback();
			claim();
			printf("[hbbtv] play %s\n", url.c_str());
			playback->Open(PLAYMODE_FILE);
			loaded = true;
			/* what was highlighted when the video was asked for is its title,
			 * unless that is a button: then the page's heading is */
			if (!title.empty())
				play_title = title;
			else if (!next_title.empty())
				play_title = next_title;
			else
				play_title = highlighted.size() <= 20 && !heading.empty() ? heading : highlighted;
			next_title.clear();
			play_position = play_duration = 0;
			if (!drm_license.empty())
			{
				std::string license, certificate;
				license.swap(drm_license);
				certificate.swap(drm_certificate);
#if ENABLE_WIDEVINE && HAVE_GENERIC_HARDWARE
				if (!g_settings.widevine)
				{
					printf("[hbbtv] Widevine is switched off in the media settings\n");
					widevine_off = true;
				}
				if (!g_settings.widevine || !playback->SetDrm(license, "", certificate))
#endif
				{
					send("error");
					stop();
					return;
				}
			}
			paused = false;
			pending_seek = -1;
			load_result = -1;
			loading = true;
			loader = std::thread([this, playback, url, audio] {
				load_result = playback->Start(url, "", audio) ? 1 : 0;
			});
		}

		/* what the page asked for while the stream opened applies now */
		void collect_load()
		{
			if (!loading || load_result < 0)
				return;
			loader.join();
			loading = false;
			if (!load_result)
			{
				send("error");
				stop();
				return;
			}
			cPlayback *playback = CMoviePlayerGui::getPlayback();
			playback->SetSpeed(paused ? 0 : 1);
			if (pending_seek >= 0)
				playback->SetPosition(pending_seek, true);
			next_report = 0;
		}

		void window(const std::string &args)
		{
			int x, y, w, h;
			printf("[hbbtv] window %s\n", args.c_str());
			if (args == "full" || sscanf(args.c_str(), "%d %d %d %d", &x, &y, &w, &h) != 4)
				videoDecoder->Pig(-1, -1, -1, -1);
			else
				videoDecoder->Pig(x, y, w, h, 1280, 720);
		}

		void cancel_resolver()
		{
			if (resolving <= 0)
				return;
			kill(resolving, SIGKILL);
			waitpid(resolving, NULL, 0);
			::close(resolving_fd);
			resolving = 0;
			resolving_fd = -1;
		}

		/* the page's resolver runs beside the main loop: it takes seconds,
		 * and a page gives up on a video that does not start */
		void start_resolver(const std::string &action, const std::string &arg, bool plays)
		{
			int p[2];
			cancel_resolver();
			if (resolver.empty() || pipe2(p, O_CLOEXEC) < 0)
				return;
			resolve_plays = plays;
			resolved.clear();
			std::string cmd = resolver + " \"$0\" \"$1\"";
			resolving = fork();
			if (resolving == 0)
			{
				dup2(p[1], 1);
				execl("/bin/sh", "sh", "-c", cmd.c_str(), action.c_str(), arg.c_str(), (char *)NULL);
				_exit(127);
			}
			::close(p[1]);
			if (resolving < 0)
			{
				::close(p[0]);
				resolving = 0;
				return;
			}
			fcntl(p[0], F_SETFL, O_NONBLOCK);
			resolving_fd = p[0];
		}

		void collect_resolver()
		{
			if (resolving <= 0)
				return;
			char buf[4096];
			ssize_t n;
			while ((n = ::read(resolving_fd, buf, sizeof(buf))) > 0)
				resolved.append(buf, n);
			if (n != 0)
				return;
			waitpid(resolving, NULL, 0);
			::close(resolving_fd);
			resolving = 0;
			resolving_fd = -1;
			if (!resolve_plays)
				return;
			std::vector<std::string> urls;
			std::string title;
			skip_ranges.clear();
			skip_last = -1;
			size_t begin = 0, end;
			while ((end = resolved.find('\n', begin)) != std::string::npos)
			{
				std::string entry = resolved.substr(begin, end - begin);
				begin = end + 1;
				double from, to;
				if (!entry.compare(0, 4, "http"))
					urls.push_back(entry);
				else if (!entry.compare(0, 6, "title "))
					title = entry.substr(6);
				else if (entry.find_first_not_of("0123456789") == std::string::npos)
					send("height " + entry);
				else if (sscanf(entry.c_str(), "%lf %lf", &from, &to) == 2 && to > from)
					skip_ranges.push_back(std::make_pair((int)(from * 1000), (int)(to * 1000)));
			}
			if (urls.empty())
			{
				printf("[hbbtv] no stream\n");
				send("error");
				stop();
				return;
			}
			play(urls[0], urls.size() > 1 ? urls[1] : "", title);
		}

		/* as in the movie player: playing into a part jumps over it, a jump
		 * into its middle leaves it be */
		void skip(int &position)
		{
			for (size_t i = 0; i < skip_ranges.size(); i++)
			{
				if (skip_last < skip_ranges[i].first && position >= skip_ranges[i].first && position < skip_ranges[i].second)
				{
					printf("[hbbtv] skipping %d..%d ms\n", skip_ranges[i].first, skip_ranges[i].second);
					CMoviePlayerGui::getPlayback()->SetPosition(skip_ranges[i].second, true);
					position = skip_ranges[i].second;
					break;
				}
			}
			skip_last = position;
		}

		/* the display is the browser's, so no volume bar */
		void volume(const std::string &what)
		{
			if (what == "mute")
			{
				CAudioMute::getInstance()->AudioMute(!CNeutrinoApp::getInstance()->isMuted(), true);
				return;
			}
			int vol = g_settings.current_volume + (what == "up" ? 1 : -1) * g_settings.current_volume_step;
			CVolume::getInstance()->setVolumeExt(std::min(100, std::max(0, vol)));
		}

		/* a text of the page as the browser puts it on one line */
		static std::string text(const std::string &line)
		{
			std::string t;
			for (size_t i = 0; i < line.size(); i++)
			{
				if (line[i] == '\\' && i + 1 < line.size())
					t += line[++i] == 'n' ? '\n' : line[i];
				else
					t += line[i];
			}
			return t;
		}

		void command(const std::string &line)
		{
			std::string cmd = line.substr(0, line.find(' '));
			std::string args = line.size() > cmd.size() ? line.substr(cmd.size() + 1) : "";
			cPlayback *playback = CMoviePlayerGui::getPlayback();
			if (cmd == "screen")
			{
				/* the browser names the address, all else are the words of the page */
				std::string said = text(args);
				size_t end = said.find('\n');
				screen_text = "Address: " + said.substr(0, end) + "\nWhat follows is the text of the page, not of the box:\n"
					      + (end == std::string::npos ? "" : said.substr(end + 1));
				screen_new = true;
				page_title = screen_line(screen_text, "Page: ");
				std::string marked = screen_line(screen_text, "Highlighted: ");
				highlighted = marked.substr(0, marked.find(" | "));
				heading = screen_line(screen_text, "Heading: ");
				next_display = 0;
			}
			else if (cmd == "answer")
			{
				answer_text = text(args);
				answer_new = true;
			}
			else if (cmd == "pressed")
			{
				int64_t now = time_monotonic_ms();
				quick_describe[0] = now + 300;
				quick_describe[1] = now + 1500;
			}
			else if (cmd == "load")
			{
				page_loading = !args.compare(0, 8, "started ");
				page_failed = !args.compare(0, 7, "failed ") ? args.substr(7) : "";
			}
			else if (cmd == "exit")
				exit_why = args;
			else if (cmd == "play" && !args.empty())
				play(args);
			else if (cmd == "title")
				next_title = args;
			else if (cmd == "drm")
			{
				size_t sp = args.find(' ');
				drm_license = args.substr(0, sp);
				drm_certificate = sp == std::string::npos ? "" : args.substr(sp + 1);
				if (!on_the_web(drm_license) || (!drm_certificate.empty() && !on_the_web(drm_certificate)))
				{
					drm_license.clear();
					drm_certificate.clear();
				}
			}
			else if (cmd == "resolve" && !args.empty() && !resolver.empty())
			{
				claim();
				start_resolver("resolve", args, true);
			}
			else if (cmd == "prepare")
				start_resolver("prepare", "", false);
			else if (cmd == "volume")
				volume(args);
			else if (cmd == "input")
				SHTDCNT::getInstance()->resetSleepTimer();
			else if (cmd == "window")
				window(args);
			else if (cmd == "stop")
				stop();
			else if (!active || !loaded)
				return;
			else if (cmd == "pause" || cmd == "resume")
			{
				paused = cmd == "pause";
				if (!loading)
					playback->SetSpeed(paused ? 0 : 1);
				next_report = 0;
			}
			else if (cmd == "seek")
			{
				if (loading)
					pending_seek = atoi(args.c_str());
				else
					playback->SetPosition(atoi(args.c_str()), true);
				next_report = 0;
			}
		}

		/* a paused player still has data on its way to the decoder, which
		 * takes none: Close() would wait forever, as in the movie player */
		void close()
		{
			cPlayback *playback = CMoviePlayerGui::getPlayback();
			if (loading)
			{
				playback->RequestAbort();
				loader.join();
				loading = false;
			}
			else if (paused)
				playback->SetSpeed(1);
			playback->Close();
			paused = false;
			loaded = false;
		}

	public:
		CHbbtvControl(int control, const CHbbtvPage *page) : fd(control), active(false), paused(false), next_report(0), screen_new(false), answer_new(false),
			page_loading(true), loaded(false), keep(page != NULL), resolver(page ? page->resolver : ""), resolving(0), resolving_fd(-1), resolve_plays(false), skip_last(-1),
			widevine_off(false), loading(false), load_result(0), pending_seek(-1), play_position(0), play_duration(0), next_display(0), next_describe(0), displayed(false)
		{
			quick_describe[0] = quick_describe[1] = 0;
			if (keep)
				claim();
		}
		~CHbbtvControl()
		{
			keep = false;
			stop();
#ifdef ENABLE_LCD4LINUX
			if (displayed)
				CLCD4l::getInstance()->ClearExternal();
#endif
		}

		bool widevineOff() const
		{
			return widevine_off;
		}

		/* the browser takes the codes of the input devices; value as they
		   give it (1 down, 2 held, 0 up), or -1 for a whole press */
		void key(neutrino_msg_t msg, int value = -1)
		{
			std::string line = "key " + to_string(g_RCInput->translateRevert((int)msg));
			if (value >= 0)
				line += " " + to_string(value);
			send(line);
		}

		/* the browser gets a second to answer */
		bool wait(const bool &arrived)
		{
			int64_t until = time_monotonic_ms() + 1000;
			while (!arrived && time_monotonic_ms() < until)
			{
				struct pollfd p = { fd, POLLIN, 0 };
				poll(&p, 1, 50);
				if (!read())
					break;
			}
			return arrived;
		}

		/* what the application shows */
		std::string screen()
		{
			screen_new = false;
			send("describe");
			std::string state = page_loading ? "The page is loading.\n" :
					    !page_failed.empty() ? "Loading " + page_failed + " failed.\n" : "";
			if (loaded)
				state += "Plays: " + play_title + (play_title.empty() ? "" : ", ") + clock(play_position) +
					 (play_duration > 0 ? " of " + clock(play_duration) : "") + (loading ? ", loading" : paused ? ", paused" : "") + "\n";
			return state + (wait(screen_new) ? screen_text : "The application does not answer.");
		}

		/* "select <entry>" or "input <text>" for the entries the page
		 * names on its screen; what it says against it is the error */
		bool ask(const std::string &what, const std::string &value, std::string &error)
		{
			std::string line = what + " " + value;
			for (size_t i = 0; i < line.size(); i++)
				if ((unsigned char)line[i] < ' ')
					line[i] = ' ';
			answer_new = false;
			send(line);
			error = wait(answer_new) ? answer_text : "The application does not answer.";
			return error.empty();
		}

		const std::string &exitWhy() const
		{
			return exit_why;
		}

		/* answers the clients whose page loaded and shows the same twice in
		 * a row; one that never holds still, a clock or a ticker, gets a
		 * second, and one without a word yet that plays nothing, a splash
		 * screen, or one whose script says that its entries are on their
		 * way, all its time.
		 * What a key began may show late, so a page that did not change gets
		 * QUIET_MS before that counts as its answer */
		void settle()
		{
			int64_t now = time_monotonic_ms();
			for (size_t i = 0; i < settling.size(); i++)
			{
				settle_wait &w = settling[i];
				if (now < w.next)
					continue;
				w.next = now + 150;
				if (now < w.until)
				{
					if (page_loading)
					{
						w.looked = false;
						w.calm = 0;
						continue;
					}
					if (!w.calm)
						w.calm = now;
					std::string text = screen();
					bool blank = (!loaded && text.find("\nText:\n") == std::string::npos) ||
						     text.find("\nEntries are loading.\n") != std::string::npos;
					bool same = w.looked && text == w.last;
					w.changed |= w.looked && !same;
					if (blank || (!same && now - w.calm < 1000) || (same && !w.changed && now - w.calm < QUIET_MS))
					{
						w.looked = true;
						w.last = text;
						continue;
					}
				}
				std::function<void()> done = w.done;
				settling.erase(settling.begin() + i--);
				done();
			}
		}

		/* restart false: standby or shutdown follows, nothing starts again */
		void stop(bool restart = true)
		{
			cancel_resolver();
			if (!active)
				return;
			if (loaded)
				close();
			videoDecoder->Pig(-1, -1, -1, -1);
			if (keep)
				return;
			CNeutrinoApp::getInstance()->unlockPlayBack(restart);
			active = false;
			printf("[hbbtv] video stopped, live TV again\n");
		}

		/* commands from the browser; false once it closed its side */
		bool read()
		{
			char buf[4096];
			ssize_t n;
			while ((n = ::read(fd, buf, sizeof(buf))) > 0)
				input.append(buf, n);
			if (n == 0)
				return false;
			size_t end;
			while ((end = input.find('\n')) != std::string::npos)
			{
				std::string line = input.substr(0, end);
				input.erase(0, end + 1);
				/* a seek may restart the stream and take seconds; of the
				 * seeks that came meanwhile only the last one counts */
				if (line.compare(0, 5, "seek ") == 0 && seekFollows())
					continue;
				command(line);
			}
			return true;
		}

		bool seekFollows() const
		{
			size_t pos = 0, end;
			while ((end = input.find('\n', pos)) != std::string::npos)
			{
				if (input.compare(pos, 5, "seek ") == 0)
					return true;
				pos = end + 1;
			}
			return false;
		}

		/* position twice a second while a video plays */
		void report()
		{
			collect_resolver();
			collect_load();
			int64_t now = time_monotonic_ms();
			if (loading || (!loaded && !(resolving > 0 && resolve_plays)) || now < next_report)
				return;
			next_report = now + 500;
			if (!loaded)
			{
				send("position 0 0 playing");
				return;
			}
			int position = 0, duration = 0;
			if (!CMoviePlayerGui::getPlayback()->GetPosition(position, duration))
			{
				send("ended");
				stop();
				return;
			}
			skip(position);
			play_position = position;
			play_duration = duration;
			send("position " + to_string(position) + " " + to_string(duration) + (paused ? " paused" : " playing"));
		}

		/* an external display shows the application in place of the channel
		 * where it has the screen: an ordinary page, or an application that
		 * plays a video of its own; the highlighted entry is asked for every
		 * few seconds, and only where such a display is in use */
		void display(const std::string &name)
		{
#ifdef ENABLE_LCD4LINUX
			if (!g_settings.lcd4l_support || (!keep && !loaded))
			{
				if (displayed)
					CLCD4l::getInstance()->ClearExternal();
				displayed = false;
				return;
			}
			int64_t now = time_monotonic_ms();
			if (!loaded && !page_loading)
			{
				bool due = now >= next_describe;
				for (int i = 0; i < 2; i++)
					if (quick_describe[i] && now >= quick_describe[i])
					{
						quick_describe[i] = 0;
						due = true;
					}
				if (due)
				{
					next_describe = now + 3000;
					send("describe");
				}
			}
			if (now < next_display)
				return;
			next_display = now + 1000;
			std::string title = loaded ? play_title : highlighted;
			/* a menu the application was started from is hidden behind it */
			if (!displayed)
				CLCD4l::getInstance()->RemoveMenuFile();
			CLCD4l::getInstance()->SetExternal(name.empty() ? page_title : name,
							   title.empty() && loaded ? page_title : title,
							   loaded, paused, play_position, play_duration);
			displayed = true;
#else
			(void)name;
#endif
		}
};

static pid_t spawn(const std::string &url, const std::string &channel, const std::string &apps, const CHbbtvPage *page, int control, int display, int start_key)
{
	/* built before the fork, the child may not allocate */
	std::vector<std::string> env;
	for (char **e = environ; *e; e++)
		if (strncmp(*e, "NEUTRINO_HBBTV_FD=", 18) && strncmp(*e, "NEUTRINO_HBBTV_START_KEY=", 25) &&
		    strncmp(*e, "NEUTRINO_HBBTV_DISPLAY=", 23) && strncmp(*e, "NEUTRINO_HBBTV_APPS=", 20) &&
		    strncmp(*e, "NEUTRINO_HBBTV_PAGE=", 20) && strncmp(*e, "NEUTRINO_HBBTV_PAGE_KEYS=", 25) &&
		    strncmp(*e, "NEUTRINO_HBBTV_KEYS=", 20) && strncmp(*e, "NEUTRINO_HBBTV_RENDER_NODE=", 27) &&
		    strncmp(*e, "NEUTRINO_HBBTV_LANGUAGES=", 25) && strncmp(*e, "XDG_DATA_HOME=", 14))
			env.push_back(*e);
	if (page)
		env.push_back("NEUTRINO_HBBTV_PAGE=" + page->script);
	if (page && page->hbbtv)
		env.push_back("NEUTRINO_HBBTV_PAGE_KEYS=hbbtv");
	/* cookies, logins and consents outlast an update of the image */
	env.push_back("XDG_DATA_HOME=" + (page && !page->data.empty() ? page->data : std::string(CONFIGDIR "/hbbtv")));
	if (!apps.empty())
		env.push_back("NEUTRINO_HBBTV_APPS=" + apps);
	env.push_back("NEUTRINO_HBBTV_FD=" + to_string(CONTROL_FD));
	if (display >= 0)
		env.push_back("NEUTRINO_HBBTV_DISPLAY=" + to_string(DISPLAY_FD));
	if (*g_info.hw_caps->render_node)
		env.push_back(std::string("NEUTRINO_HBBTV_RENDER_NODE=") + g_info.hw_caps->render_node);
	/* in a window the keys come from the compositor through Neutrino */
	if (g_info.hw_caps->windowed)
		env.push_back("NEUTRINO_HBBTV_KEYS=forward");
	if (start_key)
		env.push_back("NEUTRINO_HBBTV_START_KEY=" + to_string(start_key));
	/* the pages speak the language of the menus, else English */
	std::string language = Lang2ISO639_1(g_settings.language);
	env.push_back("NEUTRINO_HBBTV_LANGUAGES=" + (language.empty() || language == "en" ? std::string("en") : language + ",en"));
	std::vector<char *> envp;
	for (size_t i = 0; i < env.size(); i++)
		envp.push_back((char *)env[i].c_str());
	envp.push_back(NULL);
	std::string bin = browser();
	const char *argv[] = { bin.c_str(), url.c_str(), channel.c_str(), NULL };

	pid_t pid = fork();
	if (pid < 0)
	{
		printf("[hbbtv] fork: %m\n");
		return -1;
	}
	if (pid == 0)
	{
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = SIG_DFL;
		for (int i = 1; i < NSIG; i++)
			sigaction(i, &sa, NULL);
		/* short of memory the kernel ends the browser, never Neutrino */
		int oom = open("/proc/self/oom_score_adj", O_WRONLY);
		if (oom >= 0)
		{
			(void)!write(oom, "1000", 4);
			::close(oom);
		}
		/* out of the way first, either may sit on the other's number */
		control = fcntl(control, F_DUPFD, 10);
		if (display >= 0)
			display = fcntl(display, F_DUPFD, 10);
		dup2(control, CONTROL_FD);
		if (display >= 0)
			dup2(display, DISPLAY_FD);
		close_range((display >= 0 ? DISPLAY_FD : CONTROL_FD) + 1, ~0U, 0);
		execve(argv[0], (char * const *)argv, envp.data());
		_exit(127);
	}
	return pid;
}

/* ok goes to the application, back is its back key, exit ends it; anything
 * else is an entry its page names, and a text is for its search */
class CHbbtvView : public CRemoteView
{
	private:
		CHbbtvControl &link;

	public:
		CHbbtvView(const std::string &title, CHbbtvControl &control, text_fn text) : CRemoteView(title, text), link(control) {}
		bool remoteSelect(const std::string &what, std::string &error)
		{
			std::string want = what;
			std::transform(want.begin(), want.end(), want.begin(), ::tolower);
			if (want == "back")
			{
				g_RCInput->postMsg(CRCInput::RC_back, 0);
				return true;
			}
			if (want == "ok" || want == "exit")
				return CRemoteView::remoteSelect(what, error);
			return link.ask("select", what, error);
		}
		bool remoteInput(const std::string &text, std::string &error)
		{
			return link.ask("input", text, error);
		}
};

/* the browser gets two seconds to end before it is killed */
static void stop_browser(pid_t pid)
{
	kill(pid, SIGTERM);
	for (int i = 0; i < 40; i++)
	{
		pid_t r = waitpid(pid, NULL, WNOHANG);
		if (r == pid || (r < 0 && errno != EINTR))
			return;
		usleep(50000);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
}

void CHbbtv::run(const CAitApp &ait_app, t_channel_id id, const std::string &channel, int start_key, const CHbbtvPage *page)
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	const std::string &url = ait_app.url;
	const int mode = app->getMode();

	/* the address of an application is from the signal */
	if (!page && url.compare(0, 7, "http://") && url.compare(0, 8, "https://"))
	{
		printf("[hbbtv] not a web address: %s\n", url.c_str());
		return;
	}

	printf("[hbbtv] start %s for %s\n", url.c_str(), channel.c_str());
	/* the application has the screen and the keys, pause among them */
	CRecordManager::getInstance()->StopAutoRecord();
#if ENABLE_PIP
	/* a PIP beside the browser is too risky for boxes with only 1 GiB of memory */
	g_Zapit->stopPip();
#endif
	g_InfoViewer->killTitle();
	fb->paintBackground();
	fb->blit();
	g_RCInput->clearRCMsg();
	/* on a box the browser reads the remote control itself; in a window
	   Neutrino keeps the keys and passes them on */
	const bool windowed = g_info.hw_caps->windowed;
	if (!windowed)
		g_RCInput->stopInput();
	fb->setDisplayHandedOver(true);
	/* applications lay out for 1280x720: the browser draws that many pixels
	   and the display layer scales them, less than half the work for the GPU */
	unsigned int xres = fb->getScreenWidth(true), yres = fb->getScreenHeight(true);
	fb->setMode(1280, 720, 32);

	int control[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, control) < 0)
		control[0] = control[1] = -1;
	/* a display that is Neutrino's own stays with it: the browser sends
	   its pictures, and they are shown in place of the OSD */
	int display[2] = { -1, -1 };
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, display) == 0 && !fb->setSource(display[0]))
	{
		::close(display[0]);
		::close(display[1]);
		display[0] = display[1] = -1;
	}
	/* the browser needs a lot of it */
	trimMemory();
	/* what else the channel signals: an application may start another
	   by its number, dvb://current.ait/<organisation>.<application> */
	std::string others;
	std::vector<CAitApp> apps;
	if (CZapit::getInstance()->GetAitApps(id, apps))
		for (size_t i = 0; i < apps.size(); i++)
			if (!apps[i].url.empty() && apps[i].url.find(' ') == std::string::npos)
				others += (others.empty() ? "" : " ") + to_string(apps[i].org_id) + "." + to_string(apps[i].app_id) + "=" + apps[i].url;
	pid_t pid = spawn(url, channel, others, page, control[1], display[1], start_key);
	if (control[1] >= 0)
		::close(control[1]);
	if (display[1] >= 0)
		::close(display[1]);
	fcntl(control[0], F_SETFL, fcntl(control[0], F_GETFL) | O_NONBLOCK);
	CHbbtvControl link(control[0], page);
	shown = true;
	shown_app = ait_app;
	close_wanted = false;
	neutrino_msg_t msg = 0;
	neutrino_msg_data_t data = 0;
	bool pending = false;
	bool power_off = false;
	neutrino_msg_t repost = 0;
	CHbbtvView *view = new CHbbtvView("HbbTV " + (ait_app.name.empty() ? url : ait_app.name), link, [&link] {
		return link.screen() + "\nKeys go to the application with tv_key; back is its back key, exit "
		       "or tv_hbbtv with close ends it.";
	});
	/* in a window the keys of the input devices go to the browser as it
	   would read them itself: down, held and up */
	if (windowed)
		g_RCInput->setDeviceKeyFilter([&link](neutrino_msg_t key, neutrino_msg_data_t value) {
			link.key(key, (int)value);
			return true;
		});
	const char *why = "the browser ended";
	while (pid > 0 && !close_wanted)
	{
		if (waitpid(pid, NULL, WNOHANG) == pid)
		{
			pid = -1;
			break;
		}
		if (control[0] >= 0 && !link.read())
			break;
		link.report();
		link.settle();
		link.display(ait_app.name);
		g_RCInput->getMsg_ms(&msg, &data, 50);
		if (msg == CRCInput::RC_timeout)
			continue;
		if (msg <= CRCInput::RC_MaxRC)
		{
			/* the remote control is the browser's; these keys come from
			 * remote clients and do what the remote control does */
			if (msg == CRCInput::RC_home)
			{
				why = "a remote client pressed exit";
				break;
			}
			if (msg == CRCInput::RC_standby)
			{
				why = "standby";
				repost = msg;
				break;
			}
			if (!(msg & (CRCInput::RC_Release | CRCInput::RC_Repeat)))
			{
				SHTDCNT::getInstance()->resetSleepTimer();
				link.key(msg);
			}
			continue;
		}
		if (msg == NeutrinoMessages::STANDBY_ON || msg == NeutrinoMessages::SHUTDOWN ||
		    msg == NeutrinoMessages::REBOOT)
		{
			/* handled once the display is Neutrino's again */
			why = "standby or shutdown";
			pending = true;
			power_off = true;
			break;
		}
		if (msg == NeutrinoMessages::EVT_START_PLUGIN)
		{
			delete[] (unsigned char *)data;
			continue;
		}
		if ((app->handleMsg(msg, data) & messages_return::cancel_all) ||
		    app->getMode() != mode ||
		    CZapit::getInstance()->GetCurrentChannelID() != id)
		{
			why = "the channel or the mode changed";
			break;
		}
	}
	if (close_wanted)
		why = "a remote client closed it";
	/* the browser's last word may still be on its way */
	if (control[0] >= 0)
		link.read();
	if (link.exitWhy() == "key")
		why = "the exit key";
	else if (link.exitWhy() == "page")
		why = "the application ended itself";
	else if (link.exitWhy() == "crash")
		why = "the browser crashed";
	ended_why = why;
	ended_at = time(NULL);
	delete view;
	if (windowed)
		g_RCInput->setDeviceKeyFilter(NULL);
	if (pid > 0)
		stop_browser(pid);
	shown = false;
	close_wanted = false;
	link.stop(!power_off);
	/* live TV again, without a zap that would start the timeshift */
	if (!power_off)
		CRecordManager::getInstance()->ArmTimeshift();
	if (control[0] >= 0)
		::close(control[0]);
	if (display[0] >= 0)
		fb->setSource(-1);
	/* the application may have scaled the live picture */
	videoDecoder->Pig(-1, -1, -1, -1);

	fb->setDisplayHandedOver(false);
	fb->setMode(xres, yres, 32);
	/* a reload of the settings meanwhile took the screen area and the fonts
	   from the browser's size */
	if (g_settings.screen_width != (int) xres)
		COsdHelpers::getInstance()->applyOsdSize(true);
	fb->paintBackground();
	fb->blit();
	if (!windowed)
		g_RCInput->restartInput();
	g_RCInput->clearRCMsg();
	printf("[hbbtv] end: %s\n", why);
	/* who waited for the page gets live TV instead */
	std::vector<settle_wait> left;
	left.swap(settling);
	for (size_t i = 0; i < left.size(); i++)
		left[i].done();
	/* the browser had the display meanwhile */
	if (link.widevineOff() && !power_off)
		DisplayInfoMessage(g_Locale->getText(LOCALE_WIDEVINE_OFF), LOCALE_WIDEVINE_HEAD);

	if (pending)
		app->handleMsg(msg, data);
	if (repost)
		g_RCInput->postMsg(repost, 0);
}
