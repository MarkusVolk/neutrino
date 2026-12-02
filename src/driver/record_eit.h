/*
	The present event of a recorded service, as the EIT signals it

	License: GPL

	This program is free software; you can redistribute it and/or
	modify it under the terms of the GNU General Public License as published
	by the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef __record_eit_h__
#define __record_eit_h__

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <time.h>

class cDemux;
class CMovieInfo;
class MI_MOVIE_INFO;

/* follows the present/following EIT of the recorded service while the
   recording runs, to mark where the programme starts, pauses for an ad
   break and ends; many broadcasters only switch it by their schedule, so
   only what differs from the schedule counts */
class CRecordEit
{
	public:
		CRecordEit(int demux, unsigned short service_id);
		~CRecordEit();
		/* start, end and ad breaks of the event as bookmarks, where none are
		   yet; true when the broadcaster signalled breaks */
		bool mark(CMovieInfo &info, MI_MOVIE_INFO &movie, unsigned short event_id, time_t epg_start, time_t rec_start);

	private:
		struct Entry
		{
			int pos;		/* seconds since the recording started */
			unsigned short event;	/* 0 for none */
			unsigned char running;
			time_t start;
			int duration;
		};
		cDemux *dmx;
		std::thread thread;
		std::atomic<bool> stop;
		std::mutex lock;
		std::vector<Entry> timeline;
		struct timespec began;

		void run();
};

#endif
