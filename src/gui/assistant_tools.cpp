/*
	What the assistant can do with the box: channels, programme guide,
	timers, volume, standby and plugins as tools for a language model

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
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include "assistant_tools.h"

#include <global.h>
#include <neutrino.h>
#include <driver/abstime.h>
#include <driver/rcinput.h>
#include <driver/record.h>
#include <driver/screenshot.h>
#include <eitd/sectionsd.h>
#include <gui/channellist.h>
#include <gui/hbbtv.h>
#include <gui/movieplayer.h>
#include <gui/widget/remote_path.h>
#include <gui/widget/remote_ui.h>
#include <gui/plugins.h>
#include <gui/rc_lock.h>
#include <gui/timerlist.h>
#include <gui/widget/progresswindow.h>
#include <system/helpers.h>
#include <system/main_call.h>
#include <system/recordings.h>
#include <system/series_timers.h>
#include <driver/framebuffer.h>
#include <driver/pictureviewer/pictureviewer.h>
#include <hardware/video.h>
#include <timerdclient/timerdclient.h>
#include <zapit/getservices.h>
#include <zapit/zapit.h>

#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

extern CPictureViewer *g_PicViewer;

#define MAX_CHANNELS	100
#define MAX_EVENTS	40
#define TIME_FORMAT	"%Y-%m-%d %H:%M"

static const struct
{
	const char *name;
	const char *description;
	const char *schema;
} tool_table[] =
{
	{
		"tv_status",
		"What the box is doing: mode, channel, the programme that is on and the next one, volume.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_channels",
		"List channels with number and name. Without a query the list is cut off, so search for a part of the name.",
		"{\"type\":\"object\",\"properties\":{"
		"\"query\":{\"type\":\"string\",\"description\":\"part of the channel name\"},"
		"\"radio\":{\"type\":\"boolean\",\"description\":\"radio instead of TV channels\"}}}"
	},
	{
		"tv_zap",
		"Switch to a channel of the mode the box is in.",
		"{\"type\":\"object\",\"properties\":{"
		"\"channel\":{\"type\":\"string\",\"description\":\"channel name or number\"}},"
		"\"required\":[\"channel\"]}"
	},
	{
		"tv_epg",
		"The programme guide of one channel, from now or from a time on.",
		"{\"type\":\"object\",\"properties\":{"
		"\"channel\":{\"type\":\"string\",\"description\":\"channel name or number, default is the channel that is on\"},"
		"\"from\":{\"type\":\"string\",\"description\":\"local time, YYYY-MM-DD HH:MM\"},"
		"\"limit\":{\"type\":\"integer\"},"
		"\"details\":{\"type\":\"boolean\",\"description\":\"with the description of each programme\"}}}"
	},
	{
		"tv_epg_search",
		"Search the programme guide of all channels for a word in title or description.",
		"{\"type\":\"object\",\"properties\":{"
		"\"query\":{\"type\":\"string\"},"
		"\"limit\":{\"type\":\"integer\"}},"
		"\"required\":[\"query\"]}"
	},
	{
		"tv_timers",
		"List the timers: recordings and channel switches that are planned.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_timer_add",
		"Plan a recording or a switch to a channel. Give channel and start from the programme guide, "
		"or a title to take the next programme with that title, or neither for the programme that is on now.",
		"{\"type\":\"object\",\"properties\":{"
		"\"kind\":{\"type\":\"string\",\"enum\":[\"record\",\"zap\"]},"
		"\"channel\":{\"type\":\"string\",\"description\":\"channel name or number, default is the channel that is on\"},"
		"\"start\":{\"type\":\"string\",\"description\":\"local time, YYYY-MM-DD HH:MM\"},"
		"\"stop\":{\"type\":\"string\",\"description\":\"local time, YYYY-MM-DD HH:MM, default is the end of the programme\"},"
		"\"title\":{\"type\":\"string\",\"description\":\"title of a programme, instead of channel and start\"}},"
		"\"required\":[\"kind\"]}"
	},
	{
		"tv_timer_remove",
		"Remove a timer by its id from tv_timers.",
		"{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"integer\"}},\"required\":[\"id\"]}"
	},
	{
		"tv_series_timers",
		"List the series timers: rules that record every coming broadcast of a title on a channel.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_series_timer_add",
		"Record every episode of a series: a rule that sets a record timer for each coming broadcast of the title on one channel, "
		"also for those the programme guide gets later, and skips repeats of episodes recorded or planned already. "
		"Without a channel it takes the channel of the next programme with that title.",
		"{\"type\":\"object\",\"properties\":{"
		"\"title\":{\"type\":\"string\",\"description\":\"the title of the series as the programme guide has it\"},"
		"\"channel\":{\"type\":\"string\",\"description\":\"channel name or number\"}},"
		"\"required\":[\"title\"]}"
	},
	{
		"tv_series_timer_remove",
		"Remove a series timer by its id from tv_series_timers, with the record timers it has set; a recording that runs goes on.",
		"{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}"
	},
	{
		"tv_volume",
		"Set the volume in percent, mute or unmute.",
		"{\"type\":\"object\",\"properties\":{"
		"\"percent\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},"
		"\"mute\":{\"type\":\"boolean\"}}}"
	},
	{
		"tv_standby",
		"Put the box into standby.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_plugins",
		"List the plugins of the box: games, tools and scripts, with their description.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_plugin_start",
		"Start a plugin by its name from tv_plugins. A game takes the screen until it is left.",
		"{\"type\":\"object\",\"properties\":{"
		"\"name\":{\"type\":\"string\",\"description\":\"name of the plugin\"}},"
		"\"required\":[\"name\"]}"
	},
	{
		"tv_recordings",
		"The recordings of the box, newest first: title, channel, date, length and size. With recording "
		"(its number in this list, a part of its title or its id) the details of that one.",
		"{\"type\":\"object\",\"properties\":{"
		"\"recording\":{\"type\":\"string\",\"description\":\"number, title or id of a recording\"}}}"
	},
	{
		"tv_recording_play",
		"Play a recording, as OK in the list of recordings does. Not while something plays already.",
		"{\"type\":\"object\",\"properties\":{"
		"\"recording\":{\"type\":\"string\",\"description\":\"number, title or id from tv_recordings\"}},"
		"\"required\":[\"recording\"]}"
	},
	{
		"tv_recording_rename",
		"Give a recording a new title; its files are renamed to it. Not while it is being recorded.",
		"{\"type\":\"object\",\"properties\":{"
		"\"recording\":{\"type\":\"string\",\"description\":\"number, title or id from tv_recordings\"},"
		"\"title\":{\"type\":\"string\"}},"
		"\"required\":[\"recording\",\"title\"]}"
	},
	{
		"tv_media",
		"List a media folder of the box: movies, music, pictures or recordings, or a folder below it "
		"with path. Shows the folders and the video, audio and picture files in it.",
		"{\"type\":\"object\",\"properties\":{"
		"\"folder\":{\"type\":\"string\",\"enum\":[\"movies\",\"music\",\"pictures\",\"recordings\"]},"
		"\"path\":{\"type\":\"string\",\"description\":\"a folder below it, as tv_media names it\"}},"
		"\"required\":[\"folder\"]}"
	},
	{
		"tv_hbbtv",
		"Open the HbbTV application of the running channel: without app the one the red key opens, "
		"else the one with that name or number as tv_status lists them. close ends the open one. While "
		"one is open, tv_screen reads it and tv_key operates it. A page that lists entries, as some "
		"media libraries do, takes tv_select and, where it says so, tv_input as its search.",
		"{\"type\":\"object\",\"properties\":{"
		"\"app\":{\"type\":\"string\",\"description\":\"name or number of an application\"},"
		"\"close\":{\"type\":\"boolean\"}}}"
	},
	{
		"tv_media_play",
		"Play a video or audio file of a media folder, or show a picture full screen until a key is pressed. "
		"Not while something plays already.",
		"{\"type\":\"object\",\"properties\":{"
		"\"folder\":{\"type\":\"string\",\"enum\":[\"movies\",\"music\",\"pictures\",\"recordings\"]},"
		"\"path\":{\"type\":\"string\",\"description\":\"the file below the folder, as tv_media names it\"}},"
		"\"required\":[\"folder\",\"path\"]}"
	},
	{
		"tv_screen",
		"What the TV shows on top: the open menu with its numbered entries and their values, a text input, "
		"a message box with its answers, or else what plays. Menus of Neutrino and of plugins look alike. "
		"The tools that operate the box answer a client in the network with the screen they left. "
		"With wait, a client in the network gets the answer once the screen is another one.",
		"{\"type\":\"object\",\"properties\":{"
		"\"wait\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":15,"
		"\"description\":\"seconds to wait for the screen to change\"}}}"
	},
	{
		"tv_screenshot",
		"A picture of what the TV shows, OSD and video, for what tv_screen cannot put into words.",
		"{\"type\":\"object\",\"properties\":{}}"
	},
	{
		"tv_select",
		"Choose an entry of the open menu, or of the open page where tv_screen lists entries, by its "
		"number or its name, like moving there and pressing OK, or answer the open message box: yes, no, "
		"ok, cancel or back.",
		"{\"type\":\"object\",\"properties\":{"
		"\"choice\":{\"type\":\"string\",\"description\":\"number or name of the entry, or the answer\"}},"
		"\"required\":[\"choice\"]}"
	},
	{
		"tv_input",
		"Type a text into the open text input, such as a search, and confirm it.",
		"{\"type\":\"object\",\"properties\":{"
		"\"text\":{\"type\":\"string\"}},"
		"\"required\":[\"text\"]}"
	},
	{
		"tv_menu",
		"Walk the menus of the box by the names of their entries, from the main menu down: path "
		"[\"Settings\", \"Video\"] opens that menu and answers with its entries, their values and the "
		"values each chooser takes. With set, the last element of path is an entry that gets this value, "
		"as if chosen on the remote; the menus then close, which saves the settings (leave false keeps "
		"them open). Use the names tv_screen shows, or the numbers of the entries. The walk stops at a "
		"PIN, a question or a text input; answer those with tv_select or tv_input, then go on with here. "
		"A walk with set is hidden unless visible is true: the viewer sees nothing, the menus close at "
		"the end, and a key the viewer presses stops it.",
		"{\"type\":\"object\",\"properties\":{"
		"\"path\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},"
		"\"description\":\"entries to choose one after the other, starting in the main menu; "
		"empty with here for the open menu itself\"},"
		"\"set\":{\"type\":\"string\",\"description\":\"the value for the last entry of path\"},"
		"\"leave\":{\"type\":\"boolean\",\"description\":\"close the menus at the end; "
		"the default is true with set, else false\"},"
		"\"here\":{\"type\":\"boolean\",\"description\":\"start in the menu that is open "
		"instead of the main menu\"},"
		"\"visible\":{\"type\":\"boolean\",\"description\":\"show the walk on the TV; the default "
		"is false with set, else true\"}},"
		"\"required\":[\"path\"]}"
	},
	{
		"tv_key",
		"Press a key of the remote control, for what a menu does not offer: ok, exit, menu, up, down, left, "
		"right, red, green, yellow, blue, info, epg, 0 to 9, play, pause, stop, forward, rewind, record, "
		"volume_up, volume_down, mute, page_up, page_down, tv, radio, www, text, audio, help, favorites. "
		"A key does what the screen makes of it, so name the screen it is meant for with on. Repeated "
		"presses stop when another window comes up or the viewer presses a key.",
		"{\"type\":\"object\",\"properties\":{"
		"\"key\":{\"type\":\"string\"},"
		"\"times\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":20},"
		"\"on\":{\"type\":\"string\",\"description\":\"a part of the first line tv_screen shows; "
		"the key is not pressed when the screen is another one\"}},"
		"\"required\":[\"key\"]}"
	}
};

/* The tools take texts, numbers and booleans, and a list of them as the
 * path of tv_menu alone; asString() of anything else ends the program. */
static bool plain_arguments(const std::string &name, const Json::Value &input, std::string &error)
{
	bool ok = input.isObject() || input.isNull();
	for (Json::Value::const_iterator it = input.begin(); ok && it != input.end(); ++it)
	{
		ok = !it->isObject() && (!it->isArray() || (name == "tv_menu" && it.name() == "path"));
		for (Json::ArrayIndex i = 0; ok && it->isArray() && i < it->size(); i++)
			ok = !(*it)[i].isObject() && !(*it)[i].isArray();
	}
	if (!ok)
		error = "an argument is not of the type the schema of the tool names";
	return ok;
}

/* tools that answer later, which the assistant on the screen cannot wait for */
static bool remote_only(const char *name)
{
	return !strcmp(name, "tv_menu") || !strcmp(name, "tv_screenshot");
}

void CAssistantTools::list(std::vector<llm_tool> &tools, bool remote)
{
	for (size_t i = 0; i < sizeof(tool_table) / sizeof(tool_table[0]); i++)
	{
		if (!remote && remote_only(tool_table[i].name))
			continue;
		llm_tool tool;
		tool.name = tool_table[i].name;
		tool.description = tool_table[i].description;
		json_parse(tool_table[i].schema, tool.schema);
		tools.push_back(tool);
	}
}

static std::string local_time(time_t when, const char *format = TIME_FORMAT)
{
	char buf[64];
	struct tm tm;
	localtime_r(&when, &tm);
	strftime(buf, sizeof(buf), format, &tm);
	return buf;
}

static bool parse_time(const std::string &text, time_t &when)
{
	struct tm tm;
	memset(&tm, 0, sizeof(tm));
	const char *end = strptime(text.c_str(), TIME_FORMAT, &tm);
	if (!end)
		end = strptime(text.c_str(), "%Y-%m-%dT%H:%M", &tm);
	if (!end)
		return false;
	tm.tm_isdst = -1;
	when = mktime(&tm);
	return when != (time_t)-1;
}

static std::string channel_id_string(t_channel_id id)
{
	char buf[32];
	snprintf(buf, sizeof(buf), PRINTF_CHANNEL_ID_TYPE_NO_LEADING_ZEROS, id);
	return buf;
}

static const char *tr(const neutrino_locale_t text)
{
	return g_Locale->getText(text);
}

/* lower case, with the umlauts a channel name or a spoken command may have */
std::string CAssistantTools::lower(const std::string &text)
{
	std::string out = text;
	for (size_t i = 0; i < out.size(); i++)
	{
		unsigned char c = out[i];
		if (c < 0x80)
			out[i] = tolower(c);
		else if (c == 0xc3 && i + 1 < out.size())
		{
			unsigned char d = out[i + 1];
			if (d == 0x84 || d == 0x96 || d == 0x9c)
				out[i + 1] = d + 0x20;
			i++;
		}
	}
	return out;
}

static std::string lower(const std::string &text)
{
	return CAssistantTools::lower(text);
}

/* the channels of the mode the box is in, in the order of its channel list */
static void mode_channels(ZapitChannelList &list)
{
	CChannelList *channels = CNeutrinoApp::getInstance()->channelList;
	for (int i = 0; channels && i < channels->getSize(); i++)
	{
		CZapitChannel *channel = channels->getChannelFromIndex(i);
		if (channel)
			list.push_back(channel);
	}
}

static bool radio_mode()
{
	int mode = CNeutrinoApp::getInstance()->getMode();
	return mode == NeutrinoModes::mode_radio || mode == NeutrinoModes::mode_webradio;
}

static CZapitChannel *current_channel()
{
	return CServiceManager::getInstance()->FindChannel(CZapit::getInstance()->GetCurrentChannelID());
}

/* a channel by id, number or name; the name may be a part when no channel has it as a whole */
static CZapitChannel *find_channel(const std::string &what, std::string &error)
{
	if (what.empty())
	{
		CZapitChannel *channel = current_channel();
		if (!channel)
			error = tr(LOCALE_ASSISTANT_TOOL_NO_CHANNEL_ON);
		return channel;
	}

	ZapitChannelList list;
	mode_channels(list);
	bool digits = what.find_first_not_of("0123456789") == std::string::npos;
	bool hex = what.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;

	if (digits && what.size() <= 5)
	{
		int number = atoi(what.c_str());
		for (size_t i = 0; i < list.size(); i++)
			if (list[i]->number == number)
				return list[i];
	}
	if (hex && what.size() >= 8)
	{
		t_channel_id id = 0;
		if (sscanf(what.c_str(), SCANF_CHANNEL_ID_TYPE, &id) == 1)
		{
			CZapitChannel *channel = CServiceManager::getInstance()->FindChannel(id);
			if (channel)
				return channel;
		}
	}

	std::string name = lower(what);
	CZapitChannel *part = NULL;
	for (int pass = 0; pass < 2; pass++)
	{
		for (size_t i = 0; i < list.size(); i++)
		{
			std::string have = lower(list[i]->getName());
			if (have == name)
				return list[i];
			/* of the channels that contain the name, the shortest is the closest */
			if (have.find(name) != std::string::npos &&
			    (!part || have.size() < part->getName().size()))
				part = list[i];
		}
		if (part)
			return part;
		/* not in the list of this mode: look at everything the box knows */
		list.clear();
		CServiceManager::getInstance()->GetAllTvChannels(list);
		CServiceManager::getInstance()->GetAllRadioChannels(list);
	}
	error = std::string(tr(LOCALE_ASSISTANT_TOOL_NO_CHANNEL)) + " \"" + what + "\"";
	return NULL;
}

bool CAssistantTools::hasChannel(const std::string &name)
{
	ZapitChannelList list;
	mode_channels(list);
	std::string want = lower(name);
	bool digits = !name.empty() && name.size() <= 5 && name.find_first_not_of("0123456789") == std::string::npos;
	for (size_t i = 0; i < list.size(); i++)
		if (lower(list[i]->getName()) == want || (digits && list[i]->number == atoi(name.c_str())))
			return true;
	return false;
}

static std::string event_line(const CChannelEvent &event, bool details)
{
	std::string line = local_time(event.startTime) + " - " +
			   local_time(event.startTime + event.duration, "%H:%M") + "  " + event.description;
	if (details)
	{
		CShortEPGData epg;
		if (CEitManager::getInstance()->getEPGidShort(event.eventID, &epg))
		{
			if (!epg.info1.empty())
				line += "\n    " + epg.info1;
			if (!epg.info2.empty())
			{
				std::string info = epg.info2.substr(0, 600);
				std::replace(info.begin(), info.end(), '\n', ' ');
				line += "\n    " + info;
			}
		}
	}
	return line;
}

static bool by_start(const CChannelEvent &a, const CChannelEvent &b)
{
	return a.startTime < b.startTime;
}

static std::string status()
{
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	int mode = app->getMode();
	std::string weekday = tr(CLocaleManager::getWeekday(&tm));
	weekday.erase(0, weekday.find_first_not_of(' '));
	std::string out = std::string(tr(LOCALE_ASSISTANT_TOOL_TIME)) + ": " + weekday + " " + local_time(now) + "\n";
	out += std::string(tr(LOCALE_ASSISTANT_TOOL_MODE)) + ": " +
	       (mode == NeutrinoModes::mode_standby ? "Standby" : (radio_mode() ? "Radio" : "TV")) + "\n";

	CZapitChannel *channel = current_channel();
	if (channel)
	{
		out += std::string(tr(LOCALE_ASSISTANT_TOOL_CHANNEL)) + ": " + to_string(channel->number) + " " + channel->getName() + "\n";
		CSectionsdClient::CurrentNextInfo info;
		CEitManager::getInstance()->getCurrentNextServiceKey(channel->getEpgID(), info);
		if (info.flags & CSectionsdClient::epgflags::has_current)
			out += std::string(tr(LOCALE_ASSISTANT_TOOL_NOW)) + ": " + local_time(info.current_zeit.startzeit, "%H:%M") + " - " +
			       local_time(info.current_zeit.startzeit + info.current_zeit.dauer, "%H:%M") +
			       "  " + info.current_name + "\n";
		if (info.flags & CSectionsdClient::epgflags::has_next)
			out += std::string(tr(LOCALE_ASSISTANT_TOOL_NEXT)) + ": " + local_time(info.next_zeit.startzeit, "%H:%M") + "  " + info.next_name + "\n";
		std::vector<CAitApp> apps;
		if (CZapit::getInstance()->GetAitApps(channel->getChannelID(), apps) && !apps.empty())
		{
			CAitApp shown;
			bool open = CHbbtv::open(&shown);
			std::string names;
			for (size_t i = 0; i < apps.size(); i++)
			{
				names += (i ? ", " : "") + (apps[i].name.empty() ? apps[i].url : apps[i].name);
				if (open && apps[i].url == shown.url)
					names += std::string(" (") + tr(LOCALE_ASSISTANT_TOOL_HBBTV_OPEN) + ")";
			}
			out += std::string(tr(LOCALE_ASSISTANT_TOOL_HBBTV)) + ": " + names + "\n";
		}
	}
	out += std::string(tr(LOCALE_ASSISTANT_TOOL_VOLUME)) + ": " + to_string((int)g_settings.current_volume) + "%";
	if (app->isMuted())
		out += std::string(", ") + tr(LOCALE_ASSISTANT_TOOL_MUTED);
	return out + "\n";
}

static bool by_number(const CZapitChannel *a, const CZapitChannel *b)
{
	return a->number < b->number;
}

static bool channels(const Json::Value &input, std::string &result)
{
	ZapitChannelList list;
	if (input["radio"].isBool() && input["radio"].asBool() != radio_mode())
	{
		if (input["radio"].asBool())
			CServiceManager::getInstance()->GetAllRadioChannels(list);
		else
			CServiceManager::getInstance()->GetAllTvChannels(list);
	}
	else
		mode_channels(list);

	std::sort(list.begin(), list.end(), by_number);
	std::string query = input["query"].isString() ? lower(input["query"].asString()) : "";
	int found = 0;
	for (size_t i = 0; i < list.size(); i++)
	{
		if (!query.empty() && lower(list[i]->getName()).find(query) == std::string::npos)
			continue;
		if (++found > MAX_CHANNELS)
			continue;
		result += to_string(list[i]->number) + "  " + list[i]->getName() + "\n";
	}
	if (found > MAX_CHANNELS)
		result += "... " + to_string(found - MAX_CHANNELS) + " " + tr(LOCALE_ASSISTANT_TOOL_MORE) + "\n";
	if (!found)
		result = tr(LOCALE_ASSISTANT_TOOL_NO_CHANNELS);
	return true;
}

/* started says the channel is another one and zapit was asked for it */
static bool zap(const Json::Value &input, std::string &result, bool *started = NULL)
{
	CNeutrinoApp *app = CNeutrinoApp::getInstance();
	CZapitChannel *channel = find_channel(input["channel"].asString(), result);
	if (!channel)
		return false;
	if (app->getMode() == NeutrinoModes::mode_standby)
	{
		result = tr(LOCALE_ASSISTANT_TOOL_IN_STANDBY);
		return false;
	}
	bool radio = channel->getServiceType() == ST_DIGITAL_RADIO_SOUND_SERVICE;
	if (radio != radio_mode())
	{
		result = channel->getName() + " " + tr(radio ? LOCALE_ASSISTANT_TOOL_IS_RADIO : LOCALE_ASSISTANT_TOOL_IS_TV);
		return false;
	}
	/* the check of the channel list: zapit would fail and keep the channel */
	if (!app->channelList->SameTP(channel))
	{
		result = channel->getName() + " " + tr(LOCALE_ASSISTANT_TOOL_NO_TUNER);
		return false;
	}
	if (channel->getChannelID() != CZapit::getInstance()->GetCurrentChannelID())
	{
		CMoviePlayerGui::getInstance().stopPlayBack();
		g_Zapit->zapTo_serviceID_NOWAIT(channel->getChannelID());
		if (started)
			*started = true;
	}
	result = std::string(tr(LOCALE_ASSISTANT_TOOL_SWITCHED)) + " " + channel->getName();
	return true;
}

static bool epg(const Json::Value &input, std::string &result)
{
	CZapitChannel *channel = find_channel(input["channel"].isString() ? input["channel"].asString() : "", result);
	if (!channel)
		return false;
	time_t from = time(NULL);
	if (input["from"].isString() && !parse_time(input["from"].asString(), from))
	{
		result = "from: expected YYYY-MM-DD HH:MM";
		return false;
	}
	int limit = input["limit"].isInt() ? input["limit"].asInt() : 15;
	limit = limit < 1 ? 1 : (limit > MAX_EVENTS ? MAX_EVENTS : limit);
	bool details = input["details"].isBool() && input["details"].asBool();

	CChannelEventList events;
	CEitManager::getInstance()->getEventsServiceKey(channel->getEpgID(), events);
	std::sort(events.begin(), events.end(), by_start);
	result = channel->getName() + "\n";
	int count = 0;
	for (size_t i = 0; i < events.size() && count < limit; i++)
	{
		if (events[i].startTime + (time_t)events[i].duration <= from)
			continue;
		result += event_line(events[i], details) + "\n";
		count++;
	}
	if (!count)
		result += tr(LOCALE_ASSISTANT_TOOL_NO_EPG);
	return true;
}

static bool epg_search(const Json::Value &input, std::string &result)
{
	std::string query = input["query"].asString();
	if (query.empty())
	{
		result = "query is empty";
		return false;
	}
	int limit = input["limit"].isInt() ? input["limit"].asInt() : 20;
	limit = limit < 1 ? 1 : (limit > MAX_EVENTS ? MAX_EVENTS : limit);

	/* the events come with the short id of their channel */
	ZapitChannelList list;
	mode_channels(list);
	std::map<t_channel_id, CZapitChannel *> known;
	for (size_t i = 0; i < list.size(); i++)
		known[list[i]->getEpgID() & 0xFFFFFFFFFFFFULL] = list[i];

	CChannelEventList events;
	CEitManager::getInstance()->getEventsServiceKey(0, events, 5 /* title and description */, query, true);
	std::sort(events.begin(), events.end(), by_start);
	time_t now = time(NULL);
	int count = 0;
	for (size_t i = 0; i < events.size() && count < limit; i++)
	{
		std::map<t_channel_id, CZapitChannel *>::iterator it = known.find(events[i].channelID & 0xFFFFFFFFFFFFULL);
		if (it == known.end() || events[i].startTime + (time_t)events[i].duration <= now)
			continue;
		result += it->second->getName() + ": " + event_line(events[i], false) + "\n";
		count++;
	}
	if (!count)
		result = tr(LOCALE_ASSISTANT_TOOL_NOTHING_FOUND);
	return true;
}

static const char *timer_kind(CTimerd::CTimerEventTypes type)
{
	switch (type)
	{
		case CTimerd::TIMER_RECORD:		return tr(LOCALE_TIMERLIST_TYPE_RECORD);
		case CTimerd::TIMER_ZAPTO:		return tr(LOCALE_TIMERLIST_TYPE_ZAPTO);
		case CTimerd::TIMER_SHUTDOWN:		return tr(LOCALE_TIMERLIST_TYPE_SHUTDOWN);
		case CTimerd::TIMER_STANDBY:		return tr(LOCALE_TIMERLIST_TYPE_STANDBY);
		case CTimerd::TIMER_SLEEPTIMER:		return tr(LOCALE_TIMERLIST_TYPE_SLEEPTIMER);
		case CTimerd::TIMER_REMIND:		return tr(LOCALE_TIMERLIST_TYPE_REMIND);
		case CTimerd::TIMER_EXEC_PLUGIN:	return tr(LOCALE_TIMERLIST_TYPE_EXECPLUGIN);
		default:				return tr(LOCALE_TIMERLIST_TYPE_UNKNOWN);
	}
}

static bool timers(std::string &result)
{
	CTimerd::TimerList list;
	g_Timerd->getTimerList(list);
	std::sort(list.begin(), list.end());
	for (size_t i = 0; i < list.size(); i++)
	{
		const CTimerd::responseGetTimer &timer = list[i];
		result += "Timer " + to_string(timer.eventID) + ":  " + timer_kind(timer.eventType) + "  " + local_time(timer.alarmTime);
		if (timer.stopTime > 0)
			result += " - " + local_time(timer.stopTime, "%H:%M");
		if (timer.eventType == CTimerd::TIMER_RECORD || timer.eventType == CTimerd::TIMER_ZAPTO)
		{
			CZapitChannel *channel = CServiceManager::getInstance()->FindChannel(timer.channel_id);
			result += "  " + (channel ? channel->getName() : channel_id_string(timer.channel_id));
			if (timer.epgTitle[0])
				result += std::string("  ") + timer.epgTitle;
		}
		result += "\n";
	}
	if (list.empty())
		result = tr(LOCALE_ASSISTANT_TOOL_NO_TIMERS);
	return true;
}

/* the events of the channels of this mode that have the text in their title, the first to start first */
static void find_title(const std::string &title, CChannelEventList &events, std::map<t_channel_id, CZapitChannel *> &known)
{
	ZapitChannelList list;
	mode_channels(list);
	for (size_t i = 0; i < list.size(); i++)
		known[list[i]->getEpgID() & 0xFFFFFFFFFFFFULL] = list[i];
	CEitManager::getInstance()->getEventsServiceKey(0, events, 1 /* title */, title, true);
	std::sort(events.begin(), events.end(), by_start);
}

/* "tatort" is the title of "Tatort: Borowski und das Meer" and of "LIVE: Tatort", not of "Tatortreiniger" */
static bool is_title(const std::string &have, const std::string &want)
{
	if (have == want)
		return true;
	if (have.size() <= want.size() + 1)
		return false;
	return !have.compare(0, want.size() + 1, want + ":") ||
	       !have.compare(have.size() - want.size() - 2, want.size() + 2, ": " + want);
}

static bool timer_add(const Json::Value &input, std::string &result)
{
	std::string kind = input["kind"].asString();
	if (kind != "record" && kind != "zap")
	{
		result = "kind: record or zap";
		return false;
	}
	bool record = kind == "record";
	time_t start = 0, stop = 0, now = time(NULL);
	if ((input["start"].isString() && !parse_time(input["start"].asString(), start)) ||
	    (input["stop"].isString() && !parse_time(input["stop"].asString(), stop)))
	{
		result = "times: expected YYYY-MM-DD HH:MM";
		return false;
	}

	/* the programme the timer is for gives it its title, and its times when none are given */
	CZapitChannel *channel = NULL;
	t_event_id event_id = 0;
	time_t event_start = 0, event_stop = 0;
	std::string event_title;

	if (input["title"].isString() && !input["title"].asString().empty() && !start)
	{
		CChannelEventList events;
		std::map<t_channel_id, CZapitChannel *> known;
		std::string want = lower(input["title"].asString());
		find_title(input["title"].asString(), events, known);
		const CChannelEvent *found = NULL;
		for (size_t i = 0; i < events.size(); i++)
		{
			const CChannelEvent &e = events[i];
			/* a recording may have started, a switch to a channel may not */
			if ((record ? e.startTime + (time_t)e.duration : e.startTime) <= now ||
			    known.find(e.channelID & 0xFFFFFFFFFFFFULL) == known.end())
				continue;
			/* a programme that is called just that is meant rather than one that has it in its title */
			if (is_title(lower(e.description), want))
			{
				found = &e;
				break;
			}
			if (!found)
				found = &e;
		}
		if (!found)
		{
			result = tr(LOCALE_ASSISTANT_TOOL_NOTHING_FOUND);
			return false;
		}
		channel = known[found->channelID & 0xFFFFFFFFFFFFULL];
		event_id = found->eventID;
		event_start = start = found->startTime;
		event_stop = found->startTime + found->duration;
		event_title = found->description;
	}
	else
	{
		channel = find_channel(input["channel"].isString() ? input["channel"].asString() : "", result);
		if (!channel)
			return false;
		if (!start)
		{
			CSectionsdClient::CurrentNextInfo info;
			CEitManager::getInstance()->getCurrentNextServiceKey(channel->getEpgID(), info);
			if (!(info.flags & CSectionsdClient::epgflags::has_current))
			{
				result = tr(LOCALE_ASSISTANT_TOOL_NO_EPG);
				return false;
			}
			event_id = info.current_uniqueKey;
			event_start = start = info.current_zeit.startzeit;
			event_stop = start + info.current_zeit.dauer;
			event_title = info.current_name;
		}
		else
		{
			CChannelEventList events;
			CEitManager::getInstance()->getEventsServiceKey(channel->getEpgID(), events);
			for (size_t i = 0; i < events.size(); i++)
			{
				if (events[i].startTime / 60 != start / 60)
					continue;
				event_id = events[i].eventID;
				event_start = start = events[i].startTime;
				event_stop = start + events[i].duration;
				event_title = events[i].description;
				break;
			}
		}
	}
	if (!stop)
		stop = event_stop;

	int id;
	if (record)
	{
		if (stop <= start || stop <= now)
		{
			result = tr(LOCALE_ASSISTANT_TOOL_RECORD_TIMES);
			return false;
		}
		if (!timerConflicts(start, stop, channel->getChannelID()).empty())
		{
			result = tr(LOCALE_ASSISTANT_TOOL_CONFLICT);
			return false;
		}
		time_t announce = start - (ANNOUNCETIME + 120);
		id = g_Timerd->addRecordTimerEvent(channel->getChannelID(), start, stop, event_id, event_start, announce,
						   TIMERD_APIDS_CONF, true, event_id && announce > now,
						   g_settings.network_nfs_recordingdir, true);
		if (id == -1)
		{
			result = tr(LOCALE_ASSISTANT_TOOL_CONFLICT);
			return false;
		}
	}
	else
	{
		if (start <= now)
		{
			result = tr(LOCALE_ASSISTANT_TOOL_STARTED);
			return false;
		}
		id = g_Timerd->addZaptoTimerEvent(channel->getChannelID(), start, start - ANNOUNCETIME, 0,
						  event_id, event_start, 0);
	}
	result = "Timer " + to_string(id) + ":  " + timer_kind(record ? CTimerd::TIMER_RECORD : CTimerd::TIMER_ZAPTO) +
		 "  " + channel->getName() + "  " + local_time(start);
	if (stop)
		result += " - " + local_time(stop, "%H:%M");
	if (!event_title.empty())
		result += "  " + event_title;
	return true;
}

static std::string series_line(const series_timers::rule &rule)
{
	std::string line = std::string(tr(LOCALE_TIMER_SERIES)) + " " + rule.id + ":  " + rule.title + "  " +
			   CServiceManager::getInstance()->GetServiceName(rule.channel_id) + "  Timer: " + to_string(rule.timers);
	if (rule.conflicts)
	{
		char left_out[128];
		snprintf(left_out, sizeof(left_out), tr(LOCALE_TIMER_SERIES_CONFLICTS), rule.conflicts);
		line += std::string("  ") + left_out;
	}
	return line;
}

static bool series_timers_list(std::string &result)
{
	std::vector<series_timers::rule> rules = series_timers::list();
	for (size_t i = 0; i < rules.size(); i++)
		result += series_line(rules[i]) + "\n";
	if (rules.empty())
		result = tr(LOCALE_TIMER_SERIES_NONE);
	return true;
}

static bool series_timer_add(const Json::Value &input, std::string &result)
{
	std::string title = input["title"].isString() ? input["title"].asString() : "";
	if (title.empty())
	{
		result = "title: the title of the series";
		return false;
	}
	CZapitChannel *channel = NULL;
	if (input["channel"].isString() && !input["channel"].asString().empty())
	{
		channel = find_channel(input["channel"].asString(), result);
		if (!channel)
			return false;
	}
	else
	{
		/* the channel that shows the title next */
		CChannelEventList events;
		std::map<t_channel_id, CZapitChannel *> known;
		find_title(title, events, known);
		time_t now = time(NULL);
		for (size_t i = 0; i < events.size() && !channel; i++)
		{
			std::map<t_channel_id, CZapitChannel *>::iterator it = known.find(events[i].channelID & 0xFFFFFFFFFFFFULL);
			if (it == known.end() || events[i].startTime + (time_t) events[i].duration <= now ||
			    lower(series_timers::name(events[i].description)) != lower(series_timers::name(title)))
				continue;
			channel = it->second;
		}
		if (!channel)
		{
			result = tr(LOCALE_ASSISTANT_TOOL_NOTHING_FOUND);
			return false;
		}
	}
	series_timers::rule rule;
	int added = 0;
	if (!series_timers::add(title, channel->getChannelID(), rule, added))
	{
		result = rule.id.empty() ? std::string(tr(LOCALE_TIMER_SERIES_FAILED)) : "there is one already: " + series_line(rule);
		return false;
	}
	result = series_line(rule) + "\ntimers set now: " + to_string(added);
	return true;
}

static bool series_timer_remove(const Json::Value &input, std::string &result)
{
	std::string id = input["id"].isString() ? input["id"].asString() : "";
	if (!series_timers::remove(id))
	{
		result = "no series timer with that id; tv_series_timers lists them";
		return false;
	}
	result = std::string(tr(LOCALE_TIMER_SERIES)) + " " + id + " " + tr(LOCALE_ASSISTANT_TOOL_REMOVED);
	return true;
}

static bool timer_remove(const Json::Value &input, std::string &result)
{
	int id = input["id"].isInt() ? input["id"].asInt() : -1;
	CTimerd::TimerList list;
	g_Timerd->getTimerList(list);
	for (size_t i = 0; i < list.size(); i++)
	{
		if (list[i].eventID != id)
			continue;
		g_Timerd->removeTimerEvent(id);
		result = "Timer " + to_string(id) + " " + tr(LOCALE_ASSISTANT_TOOL_REMOVED);
		return true;
	}
	result = std::string(tr(LOCALE_ASSISTANT_TOOL_NO_TIMER)) + " " + to_string(id);
	return false;
}

static bool volume(const Json::Value &input, std::string &result)
{
	/* neutrino handles both when the messages come by */
	if (input["percent"].isInt())
	{
		int percent = input["percent"].asInt();
		percent = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
		g_RCInput->postMsg(NeutrinoMessages::EVT_SET_VOLUME, percent);
		result = std::string(tr(LOCALE_ASSISTANT_TOOL_VOLUME)) + " " + to_string(percent) + "%";
	}
	if (input["mute"].isBool())
	{
		g_RCInput->postMsg(NeutrinoMessages::EVT_SET_MUTE, input["mute"].asBool() ? 1 : 0);
		result += std::string(result.empty() ? "" : ", ") +
			  tr(input["mute"].asBool() ? LOCALE_ASSISTANT_TOOL_MUTED : LOCALE_ASSISTANT_TOOL_NOT_MUTED);
	}
	if (result.empty())
	{
		result = "percent or mute is needed";
		return false;
	}
	return true;
}

static const char *plugin_kind(int type)
{
	switch (type)
	{
		case CPlugins::P_TYPE_GAME:	return "game";
		case CPlugins::P_TYPE_TOOL:	return "tool";
		case CPlugins::P_TYPE_SCRIPT:	return "script";
		case CPlugins::P_TYPE_LUA:	return "lua";
		default:			return "plugin";
	}
}

static bool plugin_usable(int number)
{
	return !g_Plugins->isHidden(number) && !(g_Plugins->getType(number) & CPlugins::P_TYPE_DISABLED);
}

//-----------------------------------------------------------------------------
// recordings
//-----------------------------------------------------------------------------
static void all_recordings(std::vector<recordings::entry> &list)
{
	std::vector<std::string> files;
	recordings::files(files);
	for (size_t i = 0; i < files.size(); i++)
		list.push_back(recordings::describe(files[i]));
	std::sort(list.begin(), list.end(), [](const recordings::entry &a, const recordings::entry &b) { return a.time > b.time; });
}

/* by its number in the list, then by its title, then by its id */
static bool find_recording(const std::string &what, recordings::entry &found, std::string &result)
{
	std::vector<recordings::entry> list;
	all_recordings(list);
	char *end = NULL;
	long number = strtol(what.c_str(), &end, 10);
	if (!what.empty() && end && !*end) {
		if (number < 1 || (size_t) number > list.size()) {
			result = "there are " + to_string(list.size()) + " recordings";
			return false;
		}
		found = list[number - 1];
		return true;
	}
	for (size_t i = 0; i < list.size(); i++)
		if (list[i].id == what) {
			found = list[i];
			return true;
		}
	std::vector<std::string> titles;
	for (size_t i = 0; i < list.size(); i++)
		titles.push_back(list[i].title);
	int i = CRemoteUi::match(titles, what, "recording", result);
	if (i < 0)
		return false;
	found = list[i];
	return true;
}

static std::string recording_line(const recordings::entry &e)
{
	std::string line = e.title;
	if (!e.channel.empty())
		line += " - " + e.channel;
	line += " - " + local_time(e.time, "%a %d.%m.%Y %H:%M");
	if (e.length)
		line += " - " + to_string(e.length) + " min";
	char size[32];
	snprintf(size, sizeof(size), " - %.1f GB", e.size / 1e9);
	line += size;
	if (e.busy)
		line += " (being recorded)";
	return line;
}

static bool recordings_list(const Json::Value &input, std::string &result)
{
	std::string what = input["recording"].asString();
	if (!what.empty())
	{
		recordings::entry e;
		if (!find_recording(what, e, result))
			return false;
		result = recording_line(e) + "\n";
		if (!e.info.empty())
			result += e.info + "\n";
		result += "file: " + e.file + "\ncover: " + (e.cover ? "yes" : "no") + "\nid: " + e.id + "\n";
		return true;
	}
	std::vector<recordings::entry> list;
	all_recordings(list);
	if (list.empty())
		result = "There are no recordings in " + recordings::dir() + ".\n";
	for (size_t i = 0; i < list.size(); i++)
		result += to_string(i + 1) + ". " + recording_line(list[i]) + "\n";
	return true;
}

static bool recording_play(const Json::Value &input, std::string &result)
{
	recordings::entry e;
	if (!find_recording(input["recording"].asString(), e, result))
		return false;
	recordings::failure why;
	if (!recordings::play(e.file, why))
	{
		result = why.detail;
		return false;
	}
	result = "plays " + e.title;
	return true;
}

static bool recording_rename(const Json::Value &input, std::string &result)
{
	recordings::entry e;
	if (!find_recording(input["recording"].asString(), e, result))
		return false;
	std::string rel = e.file;
	recordings::failure why;
	if (!recordings::rename(rel, input["title"].asString(), why))
	{
		result = why.detail;
		return false;
	}
	result = "renamed: " + recording_line(recordings::describe(rel));
	return true;
}

//-----------------------------------------------------------------------------
// media folders: only below the folders of the settings
//-----------------------------------------------------------------------------
enum media_kind { MEDIA_NONE, MEDIA_VIDEO, MEDIA_AUDIO, MEDIA_PICTURE };

static media_kind kind_of(const std::string &name)
{
	static const char *video[] = { "ts", "mkv", "mp4", "m4v", "avi", "mpg", "mpeg", "m2ts", "mov", "webm", "flv", "wmv", "vob" };
	static const char *audio[] = { "mp3", "flac", "ogg", "oga", "opus", "m4a", "aac", "wav", "wma" };
	static const char *picture[] = { "jpg", "jpeg", "png", "gif", "bmp", "webp" };
	size_t dot = name.rfind('.');
	if (dot == std::string::npos)
		return MEDIA_NONE;
	std::string ext = CAssistantTools::lower(name.substr(dot + 1));
	for (size_t i = 0; i < sizeof(video) / sizeof(video[0]); i++)
		if (ext == video[i])
			return MEDIA_VIDEO;
	for (size_t i = 0; i < sizeof(audio) / sizeof(audio[0]); i++)
		if (ext == audio[i])
			return MEDIA_AUDIO;
	for (size_t i = 0; i < sizeof(picture) / sizeof(picture[0]); i++)
		if (ext == picture[i])
			return MEDIA_PICTURE;
	return MEDIA_NONE;
}

/* path, made real, is the folder itself or below it */
static bool inside(const std::string &root, const std::string &path, std::string &real_path)
{
	char real[PATH_MAX];
	if (!realpath(path.c_str(), real))
		return false;
	real_path = real;
	return real_path == root || real_path.compare(0, root.size() + 1, root + "/") == 0;
}

/* the real path of folder/path, which must stay below the folder's own real path */
static bool media_path(const Json::Value &input, std::string &full, std::string &result, std::string *base = NULL)
{
	std::string folder = input["folder"].asString();
	std::string root;
	if (folder == "movies")
		root = g_settings.network_nfs_moviedir;
	else if (folder == "music")
		root = g_settings.network_nfs_audioplayerdir;
	else if (folder == "pictures")
		root = g_settings.network_nfs_picturedir;
	else if (folder == "recordings")
		root = g_settings.network_nfs_recordingdir;
	else
	{
		result = "the folder is movies, music, pictures or recordings";
		return false;
	}
	char real_root[PATH_MAX];
	if (root.empty() || !realpath(root.c_str(), real_root))
	{
		result = "the " + folder + " folder " + root + " is not there";
		return false;
	}
	std::string want = std::string(real_root) + "/" + input["path"].asString();
	if (access(want.c_str(), F_OK) != 0)
	{
		result = "no " + input["path"].asString() + " in the " + folder + " folder";
		return false;
	}
	if (!inside(real_root, want, full))
	{
		result = "that is outside the " + folder + " folder";
		return false;
	}
	if (base)
		*base = real_root;
	return true;
}

static bool media_list(const Json::Value &input, std::string &result)
{
	std::string full, base, real;
	if (!media_path(input, full, result, &base))
		return false;
	DIR *dir = opendir(full.c_str());
	if (!dir)
	{
		result = "that is not a folder";
		return false;
	}
	std::vector<std::string> folders, files;
	while (struct dirent *e = readdir(dir))
	{
		std::string name = e->d_name;
		if (name.empty() || name[0] == '.')
			continue;
		struct stat st;
		if (stat((full + "/" + name).c_str(), &st) != 0 || !inside(base, full + "/" + name, real))
			continue;
		if (S_ISDIR(st.st_mode))
			folders.push_back(name + "/");
		else if (S_ISREG(st.st_mode) && kind_of(name) != MEDIA_NONE)
			files.push_back(name);
	}
	closedir(dir);
	std::sort(folders.begin(), folders.end());
	std::sort(files.begin(), files.end());
	std::string path = input["path"].asString();
	result = input["folder"].asString() + (path.empty() ? "" : "/" + path) + ":\n";
	if (folders.empty() && files.empty())
		result += "(no folders and no media files)\n";
	for (size_t i = 0; i < folders.size(); i++)
		result += folders[i] + "\n";
	for (size_t i = 0; i < files.size(); i++)
		result += files[i] + "\n";
	return true;
}

/* full screen on the OSD, until a key or the menu timeout */
static void show_picture(const std::string &file, const std::string &name)
{
	g_PicViewer->SetScaling((CPictureViewer::ScalingMode)g_settings.picviewer_scaling);
	g_PicViewer->SetVisible(g_settings.screen_StartX, g_settings.screen_EndX, g_settings.screen_StartY, g_settings.screen_EndY);
	g_PicViewer->SetAspectRatio(g_settings.video_Format == DISPLAY_AR_16_9 ? 16.0 / 9 : 4.0 / 3);
	g_PicViewer->ShowImage(file, false);
	g_PicViewer->Cleanup();

	CRemoteView remote_view("Picture", [name] { return name; });
	neutrino_msg_t msg;
	neutrino_msg_data_t data;
	uint64_t end = CRCInput::calcTimeoutEnd(g_settings.timing[SNeutrinoSettings::TIMING_MENU]);
	for (;;)
	{
		g_RCInput->getMsgAbsoluteTimeout(&msg, &data, &end);
		if (msg <= CRCInput::RC_MaxRC || msg == CRCInput::RC_timeout)
			break;
		if (CNeutrinoApp::getInstance()->handleMsg(msg, data) & messages_return::cancel_all)
			break;
	}
	CFrameBuffer::getInstance()->Clear();
}

static bool media_play(const Json::Value &input, std::string &result)
{
	std::string full;
	if (!media_path(input, full, result))
		return false;
	std::string name = full.substr(full.rfind('/') + 1);
	media_kind kind = kind_of(name);
	if (kind == MEDIA_NONE)
	{
		result = name + " is no video, audio or picture file";
		return false;
	}
	if (CMoviePlayerGui::getInstance().Playing())
	{
		result = "the box plays something already";
		return false;
	}
	/* both wait in the main loop, the player until the file ends */
	bool posted;
	if (kind == MEDIA_PICTURE)
		posted = main_call::post([full, name] { show_picture(full, name); });
	else
		posted = main_call::post([full, name] {
			std::string t = name, f = full;
			CMoviePlayerGui::getInstance().SetFile(t, f);
			CMoviePlayerGui::getInstance().exec(NULL, "http");
		});
	if (!posted)
	{
		result = "the box did not take it";
		return false;
	}
	result = (kind == MEDIA_PICTURE ? "shows " : "plays ") + name;
	return true;
}

static bool plugins(std::string &result)
{
	CPlugins::PluginGuard guard(g_Plugins);
	for (int i = 0; i < g_Plugins->getNumberOfPlugins(); i++)
	{
		if (!plugin_usable(i))
			continue;
		result += std::string(g_Plugins->getName(i)) + "  (" + plugin_kind(g_Plugins->getType(i)) + ")";
		if (!g_Plugins->getDescription(i).empty())
			result += "  " + g_Plugins->getDescription(i);
		result += "\n";
	}
	if (result.empty())
		result = tr(LOCALE_ASSISTANT_TOOL_NO_PLUGINS);
	return true;
}

/* a plugin by name or file name; a part of the name when no plugin has it as a whole */
static bool plugin_start(const Json::Value &input, std::string &result)
{
	std::string want = lower(input["name"].asString());
	std::string file, name;
	{
		CPlugins::PluginGuard guard(g_Plugins);
		size_t closest = 0;
		for (int i = 0; i < g_Plugins->getNumberOfPlugins() && !want.empty(); i++)
		{
			if (!plugin_usable(i))
				continue;
			std::string have = lower(g_Plugins->getName(i));
			if (have == want || lower(g_Plugins->getFileName(i)) == want)
			{
				file = g_Plugins->getFileName(i);
				name = g_Plugins->getName(i);
				break;
			}
			if (have.find(want) != std::string::npos && (file.empty() || have.size() < closest))
			{
				file = g_Plugins->getFileName(i);
				name = g_Plugins->getName(i);
				closest = have.size();
			}
		}
	}
	if (file.empty())
	{
		result = std::string(tr(LOCALE_ASSISTANT_TOOL_NO_PLUGIN)) + " \"" + input["name"].asString() + "\"";
		return false;
	}
	if (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
	{
		result = tr(LOCALE_ASSISTANT_TOOL_IN_STANDBY);
		return false;
	}
	/* started from the main loop, so the answer does not wait until the plugin is left */
	unsigned char *data = new unsigned char[file.size() + 1];
	strcpy((char *) data, file.c_str());
	if (!g_RCInput->postMsg(NeutrinoMessages::EVT_START_PLUGIN, (neutrino_msg_data_t)data, false))
	{
		delete[] data;
		result = "the box is busy";
		return false;
	}
	result = std::string(tr(LOCALE_ASSISTANT_TOOL_PLUGIN_STARTED)) + " " + name;
	return true;
}

//-----------------------------------------------------------------------------
// the screen, read and answered like a viewer would
//-----------------------------------------------------------------------------
#define VIEWER_ONLY	"a question for the viewer at the TV is open; remote clients can neither read nor answer it"

/* what is on top takes nothing from a remote client */
static bool remote_refused(std::string &result)
{
	if (CRemoteUi::viewerOnly())
		result = VIEWER_ONLY;
	else if (CRemoteUi::readOnly())
		result = "this window is for the viewer; a remote client can only read it";
	else
		return false;
	return true;
}

#define NO_HBBTV_APP	"the running channel has no HbbTV application"

static bool hbbtv(const Json::Value &input, std::string &result)
{
	CAitApp shown;
	if (input["close"].isBool() && input["close"].asBool())
	{
		if (!CHbbtv::open())
		{
			result = "no HbbTV application is open";
			return false;
		}
		CHbbtv::close();
		result = "closed";
		return true;
	}
	if (remote_refused(result))
		return false;
	if (!CHbbtv::available())
	{
		result = "this box has no HbbTV";
		return false;
	}
	if (CHbbtv::open(&shown))
	{
		result = (shown.name.empty() ? shown.url : shown.name) + " is open already; close it first";
		return false;
	}
	CZapitChannel *channel = current_channel();
	std::vector<CAitApp> apps;
	if (CNeutrinoApp::getInstance()->getMode() != NeutrinoModes::mode_tv || !channel ||
	    !CZapit::getInstance()->GetAitApps(channel->getChannelID(), apps) || apps.empty())
	{
		result = NO_HBBTV_APP;
		return false;
	}
	std::string want = lower(input["app"].asString());
	bool number = !want.empty() && want.find_first_not_of("0123456789") == std::string::npos;
	const CAitApp *app = NULL;
	for (size_t i = 0; i < apps.size() && !app; i++)
		if (want.empty() ? apps[i].control_code == CAitApp::AUTOSTART :
		    number ? atoi(want.c_str()) == (int)i + 1 : lower(apps[i].name).find(want) != std::string::npos)
			app = &apps[i];
	if (!app)
	{
		result = want.empty() ? "the channel has no application for the red key" :
			 "no application \"" + input["app"].asString() + "\"";
		return false;
	}
	std::string url = app->url;
	if (!main_call::post([url] { CHbbtv::start(url); }))
	{
		result = "the box did not take it";
		return false;
	}
	result = "opens " + (app->name.empty() ? url : app->name) + "; read it with tv_screen once it has loaded";
	return true;
}

/* what is painted without a window a client can read: the infobar, a
 * volume bar, a hint. Keys may go there first, so a client sees it */
static std::string osd_state()
{
	CFrameBuffer *fb = CFrameBuffer::getInstance();
	const fb_pixel_t *line = fb->getFrameBufferPointer();
	if (!line || !fb->getActive())
		return "";
	int w = fb->getScreenWidth(true), h = fb->getScreenHeight(true);
	int left = w, top = h, right = -1, bottom = -1;
	for (int y = 0; y < h; y++, line += fb->getStride() / sizeof(fb_pixel_t))
		for (int x = 0; x < w; x++)
			if (line[x] >> 24)
			{
				left = std::min(left, x);
				right = std::max(right, x);
				top = std::min(top, y);
				bottom = y;
			}
	if (right < 0)
		return "The OSD is empty.\n";
	return "The OSD shows something without a window to read, such as the infobar, a volume bar or a hint, at " +
	       to_string(left) + "," + to_string(top) + " " + to_string(right - left + 1) + "x" + to_string(bottom - top + 1) +
	       " of " + to_string(w) + "x" + to_string(h) + ".\n";
}

static bool screen(std::string &result)
{
	CRemoteUi *ui = CRemoteUi::top();
	if (ui && CRemoteUi::viewerOnly())
	{
		result = std::string(VIEWER_ONLY) + "\n";
		return true;
	}
	if (ui)
	{
		result = ui->remoteDescribe();
		return true;
	}
	if (CRCLock::getInstance()->isLocked())
		result = "The remote control of the box is locked; the viewer unlocks it.\n";
	else if (CNeutrinoApp::getInstance()->getMode() == NeutrinoModes::mode_standby)
		result = "The box is in standby.\n";
	else if (CMoviePlayerGui::getInstance().Playing())
		result = "A video plays, no menu is open; keys: play, pause, stop, forward, rewind, info.\n" + osd_state();
	else
	{
		std::string ended = CHbbtv::ended(60);
		result = "No menu is open; live TV.\n" + osd_state() +
			 (ended.empty() ? "" : "HbbTV ended: " + ended + ".\n") + status();
	}
	return true;
}

static bool select_entry(const Json::Value &input, std::string &result)
{
	CRemoteUi *ui = CRemoteUi::top();
	if (!ui)
	{
		result = "no menu or message box is open";
		return false;
	}
	if (remote_refused(result))
		return false;
	if (!ui->remoteSelect(input["choice"].asString(), result))
		return false;
	result = "done; look with tv_screen";
	return true;
}

static bool input_text(const Json::Value &input, std::string &result)
{
	CRemoteUi *ui = CRemoteUi::top();
	if (!ui)
	{
		result = "no text input is open";
		return false;
	}
	if (remote_refused(result))
		return false;
	if (!ui->remoteInput(input["text"].asString(), result))
		return false;
	result = "typed and confirmed; look with tv_screen";
	return true;
}

/* in an HbbTV application back is its own key, exit ends it */
static bool find_key(const std::string &name, neutrino_msg_t &key)
{
	static const struct { const char *name; neutrino_msg_t key; } keys[] = {
		{ "ok", CRCInput::RC_ok }, { "exit", CRCInput::RC_home }, { "back", CRCInput::RC_home },
		{ "menu", CRCInput::RC_setup }, { "up", CRCInput::RC_up }, { "down", CRCInput::RC_down },
		{ "left", CRCInput::RC_left }, { "right", CRCInput::RC_right }, { "red", CRCInput::RC_red },
		{ "green", CRCInput::RC_green }, { "yellow", CRCInput::RC_yellow }, { "blue", CRCInput::RC_blue },
		{ "info", CRCInput::RC_info }, { "epg", CRCInput::RC_epg }, { "0", CRCInput::RC_0 },
		{ "1", CRCInput::RC_1 }, { "2", CRCInput::RC_2 }, { "3", CRCInput::RC_3 }, { "4", CRCInput::RC_4 },
		{ "5", CRCInput::RC_5 }, { "6", CRCInput::RC_6 }, { "7", CRCInput::RC_7 }, { "8", CRCInput::RC_8 },
		{ "9", CRCInput::RC_9 }, { "play", CRCInput::RC_play }, { "pause", CRCInput::RC_pause },
		{ "stop", CRCInput::RC_stop }, { "forward", CRCInput::RC_forward }, { "rewind", CRCInput::RC_rewind },
		{ "record", CRCInput::RC_record }, { "volume_up", CRCInput::RC_plus }, { "volume_down", CRCInput::RC_minus },
		{ "mute", CRCInput::RC_spkr }, { "page_up", CRCInput::RC_page_up }, { "page_down", CRCInput::RC_page_down },
		{ "tv", CRCInput::RC_tv }, { "radio", CRCInput::RC_radio }, { "www", CRCInput::RC_www },
		{ "text", CRCInput::RC_text }, { "audio", CRCInput::RC_audio }, { "help", CRCInput::RC_help },
		{ "favorites", CRCInput::RC_favorites },
	};
	std::string want = lower(name);
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (want == keys[i].name)
		{
			key = want == "back" && CHbbtv::open() ? (neutrino_msg_t)CRCInput::RC_back : keys[i].key;
			return true;
		}
	return false;
}

static int key_times(const Json::Value &input)
{
	int times = input["times"].isInt() ? input["times"].asInt() : 1;
	return times < 1 || times > 20 ? 1 : times;
}

static bool press_key(const Json::Value &input, std::string &result)
{
	neutrino_msg_t key;
	if (remote_refused(result))
		return false;
	if (!find_key(input["key"].asString(), key))
	{
		result = "no key \"" + input["key"].asString() + "\"";
		return false;
	}
	for (int t = key_times(input); t > 0; t--)
		g_RCInput->postMsg(key, CRemoteUi::REMOTE_KEY, false);
	result = "pressed; look with tv_screen";
	return true;
}

bool CAssistantTools::call(const std::string &name, const Json::Value &input, std::string &result)
{
	result.clear();
	if (!plain_arguments(name, input, result))
		return false;
	if (name == "tv_status")
	{
		result = status();
		return true;
	}
	if (name == "tv_channels")
		return channels(input, result);
	if (name == "tv_zap")
		return zap(input, result);
	if (name == "tv_epg")
		return epg(input, result);
	if (name == "tv_epg_search")
		return epg_search(input, result);
	if (name == "tv_timers")
		return timers(result);
	if (name == "tv_timer_add")
		return timer_add(input, result);
	if (name == "tv_timer_remove")
		return timer_remove(input, result);
	if (name == "tv_series_timers")
		return series_timers_list(result);
	if (name == "tv_series_timer_add")
		return series_timer_add(input, result);
	if (name == "tv_series_timer_remove")
		return series_timer_remove(input, result);
	if (name == "tv_volume")
		return volume(input, result);
	if (name == "tv_standby")
	{
		g_RCInput->postMsg(NeutrinoMessages::STANDBY_ON, 0);
		result = tr(LOCALE_ASSISTANT_TOOL_STANDBY);
		return true;
	}
	if (name == "tv_plugins")
		return plugins(result);
	if (name == "tv_plugin_start")
		return plugin_start(input, result);
	if (name == "tv_recordings")
		return recordings_list(input, result);
	if (name == "tv_recording_play")
		return recording_play(input, result);
	if (name == "tv_recording_rename")
		return recording_rename(input, result);
	if (name == "tv_media")
		return media_list(input, result);
	if (name == "tv_media_play")
		return media_play(input, result);
	if (name == "tv_hbbtv")
		return hbbtv(input, result);
	if (name == "tv_screen")
		return screen(result);
	if (name == "tv_select")
		return select_entry(input, result);
	if (name == "tv_input")
		return input_text(input, result);
	if (name == "tv_key")
		return press_key(input, result);
	if (remote_only(name.c_str()))
	{
		result = "this tool is for clients in the network";
		return false;
	}
	result = "unknown tool";
	return false;
}

static void menu_walk(const Json::Value &input, CAssistantTools::done_fn done)
{
	std::vector<std::string> path;
	const Json::Value &elements = input["path"];
	if (elements.isArray())
		for (Json::ArrayIndex i = 0; i < elements.size(); i++)
			path.push_back(elements[i].asString());
	else if (elements.isString())
		path.push_back(elements.asString());
	bool set = input["set"].isString() || input["set"].isNumeric();
	std::string value = set ? input["set"].asString() : "";
	bool leave = input["leave"].isBool() ? input["leave"].asBool() : set;
	bool here = input["here"].isBool() && input["here"].asBool();
	bool visible = input["visible"].isBool() ? input["visible"].asBool() : !set || here;
	std::string error;
	if (!remote_path::start(path, set, value, leave, here, !visible, done, error))
		done(false, error);
}

//-----------------------------------------------------------------------------
// what a client in the network does answers with the screen it left
//-----------------------------------------------------------------------------
/* A job posted behind a key runs once the key is handled, inside the loop
 * of the dialog the key opened. A window that hands the key on to the one
 * below it puts it behind the job, hence the job looks more than once. */
#define LOOK_TRIES	3

/* an HbbTV page takes its time for what a key began */
#define PAGE_KEY_TIMEOUT	5000
#define PAGE_OPEN_TIMEOUT	18000

static void answer_with_screen(const std::string &said, CAssistantTools::done_fn done)
{
	std::string shown;
	screen(shown);
	done(true, said + "\n\n" + shown);
}

static void look(CRemoteUi *before, const std::string &said, CAssistantTools::done_fn done,
		 int page_timeout = PAGE_KEY_TIMEOUT, int tries = LOOK_TRIES)
{
	if (CRemoteUi::top() == before && tries > 1 &&
	    main_call::post([=] { look(before, said, done, page_timeout, tries - 1); }))
		return;
	if (!CHbbtv::whenSettled([said, done] { answer_with_screen(said, done); }, page_timeout))
		answer_with_screen(said, done);
}

/* the application starts in a job of its own, which stays in its loop; the
 * job behind it finds it open, or it did not start */
static void hbbtv_open(const Json::Value &input, CAssistantTools::done_fn done)
{
	std::string result;
	bool was_open = CHbbtv::open();
	if (!hbbtv(input, result))
	{
		done(false, result);
		return;
	}
	if (was_open)
	{
		/* closed */
		look(CRemoteUi::top(), result, done);
		return;
	}
	bool posted = main_call::post([done] {
		if (!CHbbtv::whenSettled([done] { answer_with_screen("opened", done); }, PAGE_OPEN_TIMEOUT))
			done(false, "the application did not start");
	});
	if (!posted)
		done(false, "the box did not take it");
}

namespace
{
	struct key_presses
	{
		neutrino_msg_t key;
		int times;
		int pressed;
		/* the window the keys are meant for, only compared */
		CRemoteUi *on;
		bool watching;
		bool viewer_pressed;
		CAssistantTools::done_fn done;
	};

	/* one client's presses at a time */
	key_presses *presses = NULL;
	unsigned int presses_id = 0;

	/* the zap a client waits for */
	struct
	{
		CAssistantTools::done_fn done;
		std::string said;
	} zapping;
}

static void presses_end(const std::string &said)
{
	key_presses *p = presses;
	presses = NULL;
	/* a key may have opened what took the filter for itself */
	if (p->watching && !CHbbtv::open() && !remote_path::hidden())
		g_RCInput->setDeviceKeyFilter(NULL);
	/* the last key may still be on its way to the window below */
	look(p->on, said, p->done);
	delete p;
}

static void presses_step(unsigned int id)
{
	if (!presses || presses_id != id)
		return;
	std::string count = to_string(presses->pressed) + " of " + to_string(presses->times);
	if (presses->pressed == presses->times)
		presses_end("pressed");
	else if (presses->pressed && CRemoteUi::top() != presses->on)
		presses_end("pressed " + count + " times, then the screen changed");
	else if (presses->viewer_pressed)
		presses_end("pressed " + count + " times, then the viewer pressed a key");
	else if (g_RCInput->postMsg(presses->key, CRemoteUi::REMOTE_KEY, false) && main_call::post([id] { presses_step(id); }))
		presses->pressed++;
	else
		presses_end("pressed " + count + " times, then the box took no more");
}

static void press_keys(const Json::Value &input, CAssistantTools::done_fn done)
{
	neutrino_msg_t key;
	std::string result;
	if (remote_refused(result))
	{
		done(false, result);
		return;
	}
	if (!find_key(input["key"].asString(), key))
	{
		done(false, "no key \"" + input["key"].asString() + "\"");
		return;
	}
	screen(result);
	std::string on = lower(input["on"].asString());
	if (!on.empty() && lower(result.substr(0, result.find('\n'))).find(on) == std::string::npos)
	{
		done(false, "not pressed, the screen is another one\n\n" + result);
		return;
	}
	if (presses)
	{
		done(false, "another client presses keys");
		return;
	}
	presses = new key_presses;
	presses->key = key;
	presses->times = key_times(input);
	presses->pressed = 0;
	presses->on = CRemoteUi::top();
	presses->viewer_pressed = false;
	presses->done = done;
	/* the filter is taken while a hidden walk or an HbbTV window holds the viewer's keys */
	presses->watching = presses->times > 1 && !g_RCInput->hasDeviceKeyFilter();
	if (presses->watching)
		g_RCInput->setDeviceKeyFilter([](neutrino_msg_t, neutrino_msg_data_t value) {
			if (presses && value == 1)
				presses->viewer_pressed = true;
			return false;
		});
	presses_step(++presses_id);
}

/* a channel announces its applications a moment after the zap */
static std::atomic<int64_t> zapped_at(0);
#define AIT_WAIT	5000

void CAssistantTools::zapped(bool ok)
{
	zapped_at = time_monotonic_ms();
	if (!zapping.done)
		return;
	done_fn done = zapping.done;
	zapping.done = NULL;
	done(ok, (ok ? zapping.said : "the channel did not come") + "\n\n" + status());
}

static void zap_and_wait(const Json::Value &input, CAssistantTools::done_fn done)
{
	std::string result;
	bool started = false;
	if (!zap(input, result, &started))
	{
		done(false, result);
		return;
	}
	if (!started)
	{
		done(true, result + "\n\n" + status());
		return;
	}
	if (zapping.done)
		zapping.done(false, "another zap followed");
	zapping.done = done;
	zapping.said = result;
}

void CAssistantTools::start(const std::string &name, const Json::Value &input, done_fn done)
{
	std::string error;
	if (!plain_arguments(name, input, error))
	{
		done(false, error);
		return;
	}
	if (name == "tv_menu")
	{
		menu_walk(input, done);
		return;
	}
	if (name == "tv_key")
	{
		press_keys(input, done);
		return;
	}
	if (name == "tv_zap")
	{
		zap_and_wait(input, done);
		return;
	}
	if (name == "tv_hbbtv")
	{
		hbbtv_open(input, done);
		return;
	}
	if (name == "tv_screenshot")
	{
		/* the MCP server sends the picture itself */
		done(true, "GET /api/v1/osd/screenshot?format=jpeg is the picture");
		return;
	}
	CRemoteUi *before = CRemoteUi::top();
	std::string result;
	bool ok = call(name, input, result);
	if (ok && (name == "tv_select" || name == "tv_input"))
		look(before, "done", done);
	else if (ok && name == "tv_plugin_start")
		look(before, result, done, PAGE_OPEN_TIMEOUT);
	else
		done(ok, result);
}

bool CAssistantTools::screenshot(std::string &jpeg)
{
	static std::mutex one;
	std::unique_lock<std::mutex> l(one, std::try_to_lock);
	if (!l.owns_lock())
		return false;
	std::string file = "/tmp/tool-screenshot-" + to_string((int)getpid()) + ".jpg";
	/* the job keeps the shot in case the main loop is late */
	std::shared_ptr<CScreenShot> shot(new CScreenShot(file, CScreenShot::FORMAT_JPG));
	std::shared_ptr<bool> taken(new bool(false));
	/* a question for the viewer is not for a client's eyes either */
	bool ok = main_call::run([shot, taken] { *taken = !CRemoteUi::viewerOnly() && !CRemoteUi::secretShown() && shot->StartSync(); }, 20000) && *taken;
	FILE *f = ok ? fopen(file.c_str(), "rb") : NULL;
	if (f)
	{
		char buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
			jpeg.append(buf, n);
		fclose(f);
	}
	unlink(file.c_str());
	return !jpeg.empty();
}

/* what tells one screen from another: the window on top with what it
 * shows, or else what plays; the clock of the status does not count */
static std::string screen_key()
{
	std::string key;
	if (CRemoteUi::top())
		screen(key);
	else
		key = to_string(CNeutrinoApp::getInstance()->getMode()) + " " +
		      to_string((unsigned long long)CZapit::getInstance()->GetCurrentChannelID()) +
		      (CMoviePlayerGui::getInstance().Playing() ? " plays " : " ") + osd_state();
	return key;
}

/* in a thread of the web server: looks five times a second until the screen is another one */
static void wait_for_screen(int seconds)
{
	std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() +
		std::chrono::seconds(std::min(std::max(seconds, 1), 15));
	std::shared_ptr<std::string> first = std::make_shared<std::string>(), now = std::make_shared<std::string>();
	if (!main_call::run([first] { *first = screen_key(); }, 2000))
		return;
	while (std::chrono::steady_clock::now() < until)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		if (!main_call::run([now] { *now = screen_key(); }, 2000) || *now != *first)
			return;
	}
}

bool CAssistantTools::run(const std::string &name, const Json::Value &input, int timeout_ms,
			  bool &ok, std::string &text)
{
	if (name == "tv_screen" && input.isObject() && input["wait"].isInt())
		wait_for_screen(input["wait"].asInt());
	/* the main loop may run the tool after the caller gave up waiting */
	struct outcome
	{
		std::mutex lock;
		std::condition_variable cond;
		bool done = false;
		bool ok = false;
		std::string text;
	};
	std::shared_ptr<outcome> out = std::make_shared<outcome>();
	done_fn done = [out](bool result_ok, const std::string &result)
	{
		std::lock_guard<std::mutex> l(out->lock);
		out->ok = result_ok;
		out->text = result;
		out->done = true;
		out->cond.notify_all();
	};
	std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
	if (!main_call::run([done, name, input] { start(name, input, done); }, timeout_ms))
	{
		text = "the box did not get to the tool in time";
		std::string busy = CProgressWindow::busy();
		if (!busy.empty())
			text += "; it is busy with " + busy;
		return false;
	}
	std::unique_lock<std::mutex> l(out->lock);
	if (out->cond.wait_until(l, until, [&] { return out->done; }) && !out->ok && out->text == NO_HBBTV_APP &&
	    time_monotonic_ms() - zapped_at < AIT_WAIT)
	{
		l.unlock();
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		return run(name, input, timeout_ms, ok, text);
	}
	if (!out->cond.wait_until(l, until, [&] { return out->done; }))
	{
		/* one walk runs at a time, so an unfinished one is this one */
		if (name == "tv_menu")
			main_call::post([out] {
				std::unique_lock<std::mutex> l2(out->lock);
				bool finished = out->done;
				l2.unlock();
				if (!finished)
					remote_path::cancel();
			});
		text = "the box did not answer in time; look with tv_screen";
		return false;
	}
	ok = out->ok;
	text = out->text;
	return true;
}

std::string CAssistantTools::context()
{
	std::string out = "local time " + local_time(time(NULL), "%A " TIME_FORMAT);
	CZapitChannel *channel = current_channel();
	if (channel)
		out += ", channel " + channel->getName();
	return out;
}
