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

#ifndef __recording_marks_h__
#define __recording_marks_h__

#include <string>
#include <zapit/types.h>

namespace recording_marks
{
	/* looked for in a thread of its own at the lowest priority, one
	   recording after the other; a break that holds a bookmark already
	   gets none */
	void queue(const std::string &ts, t_channel_id channel);
}

#endif
