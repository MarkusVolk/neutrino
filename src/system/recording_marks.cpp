/*
	Recording marks: bookmarks that jump over the commercial breaks of a
	recording, found by the channel logo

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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include "recording_marks.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <inttypes.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/syscall.h>

#include <global.h>
#include <driver/logo_marks.h>
#include <driver/movieinfo.h>
#include <system/set_threadname.h>

namespace
{

/* the I/O class idle of ioprio_set(2) */
#define IOPRIO_WHO_PROCESS	1
#define IOPRIO_IDLE		(3 << 13)

struct job
{
	std::string ts;
	t_channel_id channel;
};

std::mutex lock;
std::condition_variable wake;
std::deque<job> jobs;
bool running = false;

void mark(const job &j)
{
	char logo[32];
	snprintf(logo, sizeof(logo), "/logos/%" PRIx64 ".pgm", j.channel);
	logo_marks::Result r = logo_marks::analyse(j.ts, std::string(CONFIGDIR) + logo);
	if (r.breaks.empty())
		return;
	MI_MOVIE_INFO mi;
	CMovieInfo info;
	info.clearMovieInfo(&mi);
	mi.file.Name = j.ts;
	if (!info.loadMovieInfo(&mi))
		return;
	size_t added = 0;
	for (const logo_marks::Break &b : r.breaks) {
		bool taken = false;
		for (int i = 0; i < MI_MOVIE_BOOK_USER_MAX; i++)
			if (mi.bookmarks.user[i].pos && mi.bookmarks.user[i].pos <= b.pos + b.length
			    && mi.bookmarks.user[i].pos + std::max(0, mi.bookmarks.user[i].length) >= b.pos)
				taken = true;
		MI_BOOKMARK m;
		m.pos = std::max(1, b.pos);
		m.length = b.length;
		if (!taken && info.addNewBookmark(&mi, m))
			added++;
	}
	if (added)
		info.saveMovieInfo(mi);
	printf("[marks] %s: %zu breaks\n", j.ts.c_str(), added);
}

void run()
{
	set_threadname("n:marks");
	setpriority(PRIO_PROCESS, syscall(SYS_gettid), 19);
	syscall(SYS_ioprio_set, IOPRIO_WHO_PROCESS, syscall(SYS_gettid), IOPRIO_IDLE);
	std::unique_lock<std::mutex> g(lock);
	for (;;) {
		while (jobs.empty())
			wake.wait(g);
		job j = jobs.front();
		jobs.pop_front();
		g.unlock();
		mark(j);
		g.lock();
	}
}

}

void recording_marks::queue(const std::string &ts, t_channel_id channel)
{
	{
		std::lock_guard<std::mutex> g(lock);
		for (const job &j : jobs)
			if (j.ts == ts)
				return;
		jobs.push_back({ ts, channel });
		if (!running) {
			running = true;
			std::thread(run).detach();
		}
	}
	wake.notify_one();
}
