/*
	Recordings: the .ts files below the record directory, with Neutrino's
	.xml beside them, as the web API and the assistant's tools see them

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public License as published
	by the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef __recordings_h__
#define __recordings_h__

#include <stdint.h>
#include <time.h>

#include <string>
#include <vector>

namespace recordings
{
	struct entry
	{
		std::string id;		// the hex of file, which stays the same until it is renamed
		std::string file;	// below the record directory
		std::string title;
		std::string info;
		std::string channel;
		int length;		// minutes
		int genre;		// DVB content: class in the high nibble, 0 if unknown
		std::string serie;	// the series it is an episode of
		bool episode;		// numbered as an episode
		std::string episode_name;	// what tells it from the other episodes, see episode_name()
		time_t time;
		uint64_t size;
		bool cover;
		time_t cover_time;	// when the cover was written
		bool cover_wide;	// a frame of the recording, not a poster
		bool busy;		// still being written
	};

	/* why something could not be done, in the words of the web API */
	struct failure
	{
		int status;
		std::string code;
		std::string detail;
	};

	std::string dir();
	/* the recordings, as paths below dir() */
	void files(std::vector<std::string> &rels);
	entry describe(const std::string &rel);
	/* the recording of an id; false when there is none */
	bool find(const std::string &id, std::string &rel, std::string &path);
	bool busy(const std::string &path);
	std::string without_ts(const std::string &path);
	/* whether the newest packets of a pid in a .ts are still scrambled */
	bool scrambled(const std::string &path, unsigned short pid);
	/* a new title, with the files renamed to it; rel becomes their new place */
	bool rename(std::string &rel, const std::string &title, failure &why);
	/* plays it in the main loop, from any thread */
	bool play(const std::string &rel, failure &why);

	/* the rules the walls of the web interface and of the movie browser
	   share: the title without the number of its part, whether a programme
	   is an episode, the DVB content class (0 if unknown), whether it is a
	   documentary, the series a recording belongs to ("" if none), and what
	   tells one episode from another */
	std::string without_part(const std::string &title);
	bool numbered(const std::string &title, const std::string &info1, const std::string &info2, int length);
	int genre_class(int genre);
	bool documentary(int genre);
	std::string series_of(const std::string &serie, bool episode, const std::string &title);
	std::string episode_name(const std::string &title, const std::string &serie, const std::string &info1);
}

#endif
