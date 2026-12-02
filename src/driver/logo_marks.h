/*
	Commercial breaks of a recording, found by the channel logo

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

#ifndef __logo_marks_h__
#define __logo_marks_h__

#include <string>
#include <vector>

/* The private channels hide their logo during commercials: where the logo
   is missing for a minute or more, there is a break. The logo is learned
   from the recording itself, as what stays put in a corner while the
   picture moves, and kept per channel for the next recording. */
namespace logo_marks
{
	struct Break
	{
		int pos;	/* seconds from the start of the recording */
		int length;
	};

	struct Result
	{
		bool logo = false;	/* whether a logo was found at all */
		std::vector<Break> breaks;
		/* per keyframe: for tests */
		struct Sample
		{
			int sec;
			float logo;	/* share of the logo's edges seen */
			float rest;	/* share of edges around it */
			bool framed;	/* the picture shrunk into a frame that stands still */
		};
		std::vector<Sample> timeline;
	};

	/* the breaks of the recording ts; logo_file is where the channel's logo is kept */
	Result analyse(const std::string &ts, const std::string &logo_file);
}

#endif
