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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdlib.h>
#include <string.h>
#include <algorithm>

#include <hardware/dmx.h>
#include <driver/movieinfo.h>
#include <driver/record_eit.h>

#define EIT_PID		0x12
#define EIT_PF_ACTUAL	0x4e
#define PAUSING		3
#define RUNNING		4
/* a change this close to the scheduled time of a whole minute may be the
   schedule, not the programme */
#define SCHEDULE_SLACK	15

static int bcd(unsigned char v)
{
	return (v >> 4) * 10 + (v & 0x0f);
}

static int seconds_since(const struct timespec &t)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec - t.tv_sec;
}

CRecordEit::CRecordEit(int demux, unsigned short service_id) : stop(false)
{
	clock_gettime(CLOCK_MONOTONIC, &began);
	unsigned char filter[DMX_FILTER_SIZE], mask[DMX_FILTER_SIZE];
	memset(filter, 0, sizeof(filter));
	memset(mask, 0, sizeof(mask));
	filter[0] = EIT_PF_ACTUAL;
	filter[1] = service_id >> 8;
	filter[2] = service_id & 0xff;
	mask[0] = mask[1] = mask[2] = 0xff;
	dmx = new cDemux(demux);
	if (!dmx->Open(DMX_PSI_CHANNEL) || !dmx->sectionFilter(EIT_PID, filter, mask, 3)) {
		delete dmx;
		dmx = NULL;
		return;
	}
	thread = std::thread(&CRecordEit::run, this);
}

CRecordEit::~CRecordEit()
{
	stop = true;
	if (thread.joinable())
		thread.join();
	delete dmx;
}

void CRecordEit::run()
{
	unsigned char buf[4096];
	while (!stop) {
		int len = dmx->Read(buf, sizeof(buf), 500);
		/* the section of the present event only */
		if (len < 18 || buf[0] != EIT_PF_ACTUAL || buf[6] != 0)
			continue;
		int end = std::min(len, 3 + (((buf[1] & 0x0f) << 8) | buf[2])) - 4;
		Entry e = { seconds_since(began), 0, 0, 0, 0 };
		if (end >= 14 + 12) {
			const unsigned char *p = buf + 14;
			e.event = (p[0] << 8) | p[1];
			e.start = (time_t) (((p[2] << 8) | p[3]) - 40587) * 86400 + bcd(p[4]) * 3600 + bcd(p[5]) * 60 + bcd(p[6]);
			e.duration = bcd(p[7]) * 3600 + bcd(p[8]) * 60 + bcd(p[9]);
			e.running = p[10] >> 5;
		}
		std::lock_guard<std::mutex> g(lock);
		if (timeline.empty() || timeline.back().event != e.event || timeline.back().running != e.running)
			timeline.push_back(e);
	}
}

bool CRecordEit::mark(CMovieInfo &info, MI_MOVIE_INFO &movie, unsigned short event_id, time_t epg_start, time_t rec_start)
{
	stop = true;
	if (thread.joinable())
		thread.join();

	/* the event the EPG named, else the one at its time: some ids differ */
	const Entry *ev = NULL;
	for (const Entry &e : timeline)
		if (e.event && e.event == event_id)
			ev = &e;
	for (size_t i = 0; !ev && i < timeline.size(); i++)
		if (timeline[i].event && timeline[i].start == epg_start)
			ev = &timeline[i];
	if (!ev)
		return false;
	unsigned short target = ev->event;

	auto measured = [&](int pos, time_t planned) {
		return planned % 60 != 0 || labs((long) (rec_start + pos - planned)) > SCHEDULE_SLACK;
	};

	int start = -1, end = -1, pause = -1;
	bool on = false, breaks = false;
	for (size_t i = 0; i < timeline.size(); i++) {
		const Entry &e = timeline[i];
		bool ours = e.event == target;
		if (!on) {
			if (ours && e.running == RUNNING) {
				on = true;
				if (i > 0)
					start = e.pos;
			}
			continue;
		}
		if (ours && e.running == PAUSING) {
			if (pause < 0)
				pause = e.pos;
			continue;
		}
		if (pause >= 0 && ours && e.running == RUNNING) {
			/* a pause is signalled only by who signals for real */
			MI_BOOKMARK b;
			b.pos = pause;
			b.length = e.pos - pause;
			if (b.pos > 0 && b.length > 0)
				breaks = info.addNewBookmark(&movie, b) || breaks;
			pause = -1;
			continue;
		}
		if (!ours || e.running != RUNNING) {
			/* a pause that does not resume is the ad break after the programme */
			end = pause >= 0 ? pause : e.pos;
			break;
		}
	}
	if (start > 0 && !movie.bookmarks.start && measured(start, ev->start))
		movie.bookmarks.start = start;
	if (end > 0 && !movie.bookmarks.end && measured(end, ev->start + ev->duration))
		movie.bookmarks.end = end;
	return breaks;
}
