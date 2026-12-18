/*
	Neutrino-GUI  -   DBoxII-Project

	Copyright (C) 2001 Steffen Hehn 'McClean'
	Homepage: http://dbox.cyberphoria.org/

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

#ifndef __plugins__
#define __plugins__

#include <system/localize.h>

#include <plugin.h>

#include <atomic>
#include <string>
#include <vector>

#include <OpenThreads/Mutex>

class CFrameBuffer;
class CPlugins
{
	public:
		typedef enum p_type
		{
			P_TYPE_DISABLED	= 0x1,
			P_TYPE_GAME	= 0x2,
			P_TYPE_TOOL	= 0x4,
			P_TYPE_SCRIPT	= 0x8,
			P_TYPE_LUA	= 0x10,
			P_TYPE_NO_GAME	= P_TYPE_TOOL | P_TYPE_SCRIPT | P_TYPE_LUA
		}
		p_type_t;

	private:
		CFrameBuffer *frameBuffer;

		struct plugin
		{
			int index;
			std::string filename;
			neutrino_msg_t key;
			std::string cfgfile;
			std::string pluginfile;
			std::string plugindir;
			std::string hinticon;
			std::string covers;	/* of a game: where its cover comes from, and the name of it there */
			std::string cover;
			std::string data;	/* what a game needs and does not bring, a path in any case */
			int version;
			std::string name; // UTF-8 encoded
			std::string description; // UTF-8 encoded
			std::string depend;
			CPlugins::p_type_t type;
			int integration;
			bool shellwindow;
			bool terminal;
			bool fullscreen;
			bool hide;
			int menu_return;
			bool operator< (const plugin &a) const
			{
				return this->index < a.index ;
			}
		};

		int number_of_plugins;
		int sindex;
		std::vector<plugin> plugin_list;
		/* loadPlugins throws the list away and builds it again while other
		 * threads walk it by index, and every accessor below hands out a
		 * pointer into a string it holds. */
		OpenThreads::Mutex plugin_list_mutex;
		std::string plugin_dir;
		std::string scriptOutput;
		std::atomic<int> running;	// plugins started and not returned yet

		int runPlugin(int number);
		neutrino_msg_t runFullscreen(const std::string &name, pid_t pid, neutrino_msg_data_t &data, bool end_on_exit, int &status);
		bool parseCfg(plugin *plugin_data);
		void scanDir(const char *dir);
		bool plugin_exists(const std::string &filename);
		CPlugins::p_type_t getPluginType(int type);
		int getPluginIntegration(int integration);
		neutrino_msg_t getPluginKey(std::string key = "auto");

	public:
		CPlugins();
		~CPlugins();

		void loadPlugins();

		/* Held for the whole of a walk of the list by anybody not on the
		 * thread that rebuilds it. The accessors below hand out pointers into
		 * strings the list owns, so it has to cover the reading of what they
		 * return as well as the call. loadPlugins takes it for itself and must
		 * not be called under it. */
		void LockPlugins() { plugin_list_mutex.lock(); }
		void UnlockPlugins() { plugin_list_mutex.unlock(); }

		class PluginGuard
		{
			public:
				PluginGuard(CPlugins *p) : owner(p) { owner->LockPlugins(); }
				~PluginGuard() { owner->UnlockPlugins(); }
			private:
				PluginGuard(const PluginGuard &);
				PluginGuard & operator=(const PluginGuard &);
				CPlugins *owner;
		};

		void setPluginDir(const std::string &dir) { plugin_dir = dir; }
		int find_plugin(const std::string &filename);

		inline       int            getNumberOfPlugins(void)             const { return (int)plugin_list.size()               ; }
		inline const char           *getName          (const int number) const { return plugin_list[number].name.c_str()      ; }
		inline const char           *getPluginFile    (const int number) const { return plugin_list[number].pluginfile.c_str(); }
		inline const char           *getCfgFile       (const int number) const { return plugin_list[number].cfgfile.c_str()   ; }
		inline const char           *getPluginDir     (const int number) const { return plugin_list[number].plugindir.c_str() ; }
		inline const std::string    &getCovers        (const int number) const { return plugin_list[number].covers            ; }
		inline const std::string    &getCover         (const int number) const { return plugin_list[number].cover             ; }
		inline const char           *getHintIcon      (const int number) const { return plugin_list[number].hinticon.c_str()  ; }
		inline const char           *getFileName      (const int number) const { return plugin_list[number].filename.c_str()  ; }
		inline const std::string    &getDescription   (const int number) const { return plugin_list[number].description       ; }
		inline       int            getType           (const int number) const { return plugin_list[number].type              ; }
		inline       int            getIntegration    (const int number) const { return plugin_list[number].integration       ; }
		inline       bool           isHidden          (const int number) const { return plugin_list[number].hide              ; }
		inline       int            getMenuReturn     (const int number) const { return plugin_list[number].menu_return       ; }
		inline       int            getIndex          (const int number) const { return plugin_list[number].index             ; }
		inline       neutrino_msg_t getKey            (const int number) const { return plugin_list[number].key               ; }

		void setType(const int number, int t) { plugin_list[number].type = (CPlugins::p_type_t) t; }
		bool overrideType(plugin *plugin_data, const std::string &setting, p_type type);

		int startPlugin(int number);				// start plugins by number
		/* Starts the plugin unless one started here has not returned
		 * yet, of any type, and answers whether it was free to. For a
		 * request from outside, which must not run inside a plugin. */
		bool startPluginIfIdle(const char *const filename);
		int startPlugin(const char *const filename);		// start plugins by filename
		int startPlugin_by_name(const std::string &name);	// start plugins by "name=" in .cfg
		int startScriptPlugin(int number);
		int startTerminalPlugin(int number);
		int startFullscreenPlugin(int number);
		/* whether the data of a game is there; hasData() says so on the
		   screen if not, and offers the installer */
		bool isInstalled(int number) const;
		bool hasData(int number);
		/* a program on the whole display, argv its command; picture is what
		   the display of the box shows meanwhile. With end_on_exit the exit
		   key of the remote control tells it to end, for a program that does
		   not know the key, and twice in a row ends it. Its exit status, -1 when it was ended or could not be
		   started. */
		int runProgram(const std::string &name, const char *const argv[], const std::string &picture, bool end_on_exit = false);
		int popenScriptPlugin(int number, const char *script);
		int startLuaPlugin(int number);
		bool hasPlugin(CPlugins::p_type_t type);

		const std::string &getScriptOutput() const;
		void delScriptOutput();
};

#endif
