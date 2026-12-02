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

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

#include <driver/logo_marks.h>

namespace
{
/* keyframes spread over the recording that the logo is learned from */
const int SAMPLES = 200;
/* a pixel belongs to the logo when it is an edge in this share of them */
const float LOGO_SHARE = 0.45f;
const int MIN_LOGO_PIXELS = 30;
/* |gx| + |gy| of the Sobel operator from which a pixel is an edge */
const int EDGE = 80;
/* the share of the logo's edges seen less the share of edges around it,
   so that a busy picture in the corner does not count as the logo; as the
   median of the keyframes around, as single ones drop at cuts and in dark
   pictures: logo on above HIGH, off below LOW */
const float HIGH = 0.15f;
const float LOW = 0.08f;
const int MEDIAN = 10;
/* how far around the logo its surroundings reach */
const int AROUND = 6;
/* At the end of a break some channels show the last commercial shrunk
   into a frame of their own, with the logo and a countdown: two borders
   that meet stand still, in colour, while the picture in the frame moves.
   Such a frame right after a break still belongs to it. */
const int BORDER = 7;		/* the borders are 1/BORDER of the picture */
const int STILL = 6;		/* a pixel stands still when it changes by less */
const float STILL_SHARE = 0.85f;
const int DARK = 40;		/* borders darker than this are bars, no frame */
/* the frame begins this close to where the logo came back and goes on
   without gaps longer than FRAME_GAP; a quiet picture later, with borders
   that stand still as well, is the programme */
const int FRAME_BEFORE = 15;
const int FRAME_AFTER = 5;
const int FRAME_GAP = 3;
/* a logo for less than this in a break is a channel's own trailer, a gap
   in it shorter than that a dark scene */
const int MIN_ON = 10;
const int MIN_OFF = 20;
/* shorter gaps in the logo are scenes, not breaks */
const int MIN_BREAK = 90;
const int MAX_BREAK = 15 * 60;
/* gaps of a break apart by less than MERGE_GAP are one, counting only those
   of MIN_PIECE or more, so that a dark scene does not stretch a break */
const int MIN_PIECE = 30;
const int MERGE_GAP = 90;

/* the luma of a frame, at half size or less */
struct Luma
{
	int w = 0, h = 0;
	int sec = 0;
	std::vector<unsigned char> y;
};

/* the logo: which corner, and its edge pixels there */
struct Mask
{
	int corner = -1;
	int w = 0, h = 0;	/* of the frames */
	int rw = 0, rh = 0;	/* of the corner */
	std::vector<unsigned char> bits;
	int count = 0;
	/* the pixels near the logo that are no part of it */
	std::vector<unsigned char> around;
	int around_count = 0;
};

/* fills in the surroundings of the logo: its box, a little larger, less the logo */
void surround(Mask &m)
{
	int x0 = m.rw, y0 = m.rh, x1 = -1, y1 = -1;
	for (int y = 0; y < m.rh; y++)
		for (int x = 0; x < m.rw; x++)
			if (m.bits[y * m.rw + x]) {
				x0 = std::min(x0, x);
				y0 = std::min(y0, y);
				x1 = std::max(x1, x);
				y1 = std::max(y1, y);
			}
	m.around.assign(m.rw * m.rh, 0);
	m.around_count = 0;
	if (x1 < 0)
		return;
	for (int y = std::max(0, y0 - AROUND); y <= std::min(m.rh - 1, y1 + AROUND); y++)
		for (int x = std::max(0, x0 - AROUND); x <= std::min(m.rw - 1, x1 + AROUND); x++)
			if (!m.bits[y * m.rw + x]) {
				m.around[y * m.rw + x] = 1;
				m.around_count++;
			}
}

void region(const Luma &l, int corner, int &x0, int &y0, int &rw, int &rh)
{
	rw = l.w / 4;
	rh = l.h / 5;
	x0 = (corner & 1) ? l.w - rw : 0;
	y0 = (corner & 2) ? l.h - rh : 0;
}

/* 1 for each pixel of a corner that is an edge */
void edges(const Luma &l, int corner, std::vector<unsigned char> &out)
{
	int x0, y0, rw, rh;
	region(l, corner, x0, y0, rw, rh);
	out.assign(rw * rh, 0);
	for (int y = 0; y < rh; y++) {
		int py = y0 + y;
		if (py < 1 || py >= l.h - 1)
			continue;
		const unsigned char *a = &l.y[(py - 1) * l.w], *b = &l.y[py * l.w], *c = &l.y[(py + 1) * l.w];
		for (int x = 0; x < rw; x++) {
			int px = x0 + x;
			if (px < 1 || px >= l.w - 1)
				continue;
			int gx = (a[px + 1] + 2 * b[px + 1] + c[px + 1]) - (a[px - 1] + 2 * b[px - 1] + c[px - 1]);
			int gy = (c[px - 1] + 2 * c[px] + c[px + 1]) - (a[px - 1] + 2 * a[px] + a[px + 1]);
			out[y * rw + x] = abs(gx) + abs(gy) > EDGE;
		}
	}
}

logo_marks::Result::Sample seen(const Luma &l, const Mask &m)
{
	logo_marks::Result::Sample s = { l.sec, 0, 0, false };
	if (l.w != m.w || l.h != m.h || !m.count)
		return s;
	std::vector<unsigned char> e;
	edges(l, m.corner, e);
	int hits = 0, rest = 0;
	for (size_t i = 0; i < e.size(); i++) {
		hits += e[i] & m.bits[i];
		rest += e[i] & m.around[i];
	}
	s.logo = (float) hits / m.count;
	s.rest = m.around_count ? (float) rest / m.around_count : 0;
	return s;
}

/* the share of a border that stands still against the keyframe before, and its brightness */
void border(const Luma &l, const Luma &prev, int x0, int y0, int x1, int y1, float &still, int &bright)
{
	int n = 0, same = 0;
	long sum = 0;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++) {
			int a = l.y[y * l.w + x];
			same += abs(a - prev.y[y * l.w + x]) < STILL;
			sum += a;
			n++;
		}
	still = n ? (float) same / n : 0;
	bright = n ? sum / n : 0;
}

/* two borders that meet, the bottom and one side, stand still and are no black bars */
bool framed(const Luma &l, const Luma &prev)
{
	if (prev.w != l.w || prev.h != l.h || l.w < BORDER || l.h < BORDER)
		return false;
	int bw = l.w / BORDER, bh = l.h / BORDER;
	float bottom, left, right;
	int bb, lb, rb;
	border(l, prev, 0, l.h - bh, l.w, l.h, bottom, bb);
	border(l, prev, 0, 0, bw, l.h - bh, left, lb);
	border(l, prev, l.w - bw, 0, l.w, l.h - bh, right, rb);
	if (bottom < STILL_SHARE || bb < DARK)
		return false;
	return (left >= STILL_SHARE && lb >= DARK) || (right >= STILL_SHARE && rb >= DARK);
}

float score(const logo_marks::Result::Sample &s)
{
	return s.logo - s.rest;
}

/* what stays an edge in a corner while the picture changes; a border of
   a narrower picture is a line through the whole corner, no logo */
Mask learn(const std::vector<Luma> &samples)
{
	Mask best;
	if (samples.empty())
		return best;
	const Luma &first = samples[0];
	for (int corner = 0; corner < 4; corner++) {
		int x0, y0, rw, rh;
		region(first, corner, x0, y0, rw, rh);
		std::vector<int> counts(rw * rh, 0);
		int used = 0;
		std::vector<unsigned char> e;
		for (const Luma &l : samples) {
			if (l.w != first.w || l.h != first.h)
				continue;
			edges(l, corner, e);
			for (size_t i = 0; i < e.size(); i++)
				counts[i] += e[i];
			used++;
		}
		Mask m;
		m.corner = corner;
		m.w = first.w;
		m.h = first.h;
		m.rw = rw;
		m.rh = rh;
		m.bits.assign(rw * rh, 0);
		for (size_t i = 0; i < counts.size(); i++)
			m.bits[i] = counts[i] >= LOGO_SHARE * used;
		for (int x = 0; x < rw; x++) {
			int n = 0;
			for (int y = 0; y < rh; y++)
				n += m.bits[y * rw + x];
			if (n > rh * 8 / 10)
				for (int y = 0; y < rh; y++)
					m.bits[y * rw + x] = 0;
		}
		for (int y = 0; y < rh; y++) {
			int n = 0;
			for (int x = 0; x < rw; x++)
				n += m.bits[y * rw + x];
			if (n > rw * 8 / 10)
				for (int x = 0; x < rw; x++)
					m.bits[y * rw + x] = 0;
		}
		m.count = std::count(m.bits.begin(), m.bits.end(), 1);
		if (m.count > best.count)
			best = m;
	}
	if (best.count < MIN_LOGO_PIXELS)
		best = Mask();
	surround(best);
	return best;
}

bool save(const Mask &m, const std::string &file)
{
	std::string dir = file.substr(0, file.rfind('/'));
	mkdir(dir.c_str(), 0755);
	std::string tmp = file + ".part";
	FILE *f = fopen(tmp.c_str(), "wb");
	if (!f)
		return false;
	fprintf(f, "P5\n# corner %d frame %dx%d\n%d %d\n255\n", m.corner, m.w, m.h, m.rw, m.rh);
	for (unsigned char b : m.bits)
		fputc(b ? 255 : 0, f);
	bool ok = fclose(f) == 0;
	return ok && rename(tmp.c_str(), file.c_str()) == 0;
}

Mask load(const std::string &file)
{
	Mask m;
	FILE *f = fopen(file.c_str(), "rb");
	if (!f)
		return m;
	int max = 0;
	if (fscanf(f, "P5 # corner %d frame %dx%d %d %d %d", &m.corner, &m.w, &m.h, &m.rw, &m.rh, &max) == 6
	    && fgetc(f) != EOF && m.rw > 0 && m.rh > 0 && m.rw * m.rh < (1 << 20)) {
		m.bits.resize(m.rw * m.rh);
		for (unsigned char &b : m.bits)
			b = fgetc(f) > 127;
		m.count = std::count(m.bits.begin(), m.bits.end(), 1);
	}
	fclose(f);
	if (m.corner < 0 || m.corner > 3 || m.count < MIN_LOGO_PIXELS)
		m = Mask();
	surround(m);
	return m;
}

/* the keyframes of the video stream, decoded, as luma */
class Reader
{
	public:
		~Reader()
		{
			av_frame_free(&frame);
			av_packet_free(&packet);
			avcodec_free_context(&dec);
			avformat_close_input(&fmt);
		}

		bool open(const std::string &ts)
		{
			if (avformat_open_input(&fmt, ts.c_str(), NULL, NULL) < 0 || avformat_find_stream_info(fmt, NULL) < 0)
				return false;
			const AVCodec *codec = NULL;
			index = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
			if (index < 0 || !codec)
				return false;
			for (unsigned int i = 0; i < fmt->nb_streams; i++)
				fmt->streams[i]->discard = (int) i == index ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
			AVStream *st = fmt->streams[index];
			dec = avcodec_alloc_context3(codec);
			if (!dec || avcodec_parameters_to_context(dec, st->codecpar) < 0)
				return false;
			dec->thread_count = 1;
			dec->skip_frame = AVDISCARD_NONKEY;
			dec->skip_loop_filter = AVDISCARD_ALL;
			if (avcodec_open2(dec, codec, NULL) < 0)
				return false;
			base = st->time_base;
			wrap = st->pts_wrap_bits > 0 && st->pts_wrap_bits < 63 ? 1LL << st->pts_wrap_bits : 0;
			packet = av_packet_alloc();
			frame = av_frame_alloc();
			struct stat s;
			size = stat(ts.c_str(), &s) == 0 ? s.st_size : 0;
			return packet && frame;
		}

		/* the next keyframe; false at the end */
		bool next(Luma &l)
		{
			for (;;) {
				int r = avcodec_receive_frame(dec, frame);
				if (r == 0) {
					if (take(l))
						return true;
					continue;
				}
				if (r != AVERROR(EAGAIN))
					return false;
				if (av_read_frame(fmt, packet) < 0) {
					if (drained)
						return false;
					drained = true;
					avcodec_send_packet(dec, NULL);
					continue;
				}
				if (packet->stream_index == index)
					avcodec_send_packet(dec, packet);
				av_packet_unref(packet);
			}
		}

		/* to a byte of the file, for a keyframe from there */
		bool seek(int64_t byte)
		{
			drained = false;
			avcodec_flush_buffers(dec);
			return avformat_seek_file(fmt, index, byte, byte, byte, AVSEEK_FLAG_BYTE) >= 0;
		}

		int64_t size = 0;

	private:
		bool take(Luma &l)
		{
			int64_t pts = frame->best_effort_timestamp;
			if (pts == AV_NOPTS_VALUE || !frame->data[0] || frame->width < 64 || frame->height < 64)
				return false;
			if (first == AV_NOPTS_VALUE)
				first = pts;
			int64_t d = pts - first;
			if (d < 0 && wrap)
				d += wrap;
			l.sec = (int) (d * av_q2d(base));
			int step = std::max(2, frame->width / 400);
			l.w = frame->width / step;
			l.h = frame->height / step;
			l.y.resize(l.w * l.h);
			for (int y = 0; y < l.h; y++) {
				const unsigned char *src = frame->data[0] + (int64_t) y * step * frame->linesize[0];
				unsigned char *dst = &l.y[y * l.w];
				for (int x = 0; x < l.w; x++)
					dst[x] = src[x * step];
			}
			return true;
		}

		AVFormatContext *fmt = NULL;
		AVCodecContext *dec = NULL;
		AVPacket *packet = NULL;
		AVFrame *frame = NULL;
		int index = -1;
		AVRational base = { 1, 90000 };
		int64_t wrap = 0;
		int64_t first = AV_NOPTS_VALUE;
		bool drained = false;
};

/* the stretches with and without the logo, from the share of it seen per keyframe */
struct Run
{
	bool on;
	int from, to;
};

std::vector<Run> runs(const std::vector<logo_marks::Result::Sample> &timeline)
{
	std::vector<Run> out;
	std::vector<float> diff, window;
	for (const auto &t : timeline)
		diff.push_back(score(t));
	bool on = true;
	for (size_t i = 0; i < timeline.size(); i++) {
		window.assign(diff.begin() + (i > (size_t) MEDIAN ? i - MEDIAN : 0), diff.begin() + std::min(diff.size(), i + MEDIAN + 1));
		std::nth_element(window.begin(), window.begin() + window.size() / 2, window.end());
		float v = window[window.size() / 2];
		if (on && v < LOW)
			on = false;
		else if (!on && v > HIGH)
			on = true;
		int sec = timeline[i].sec;
		if (out.empty() || out.back().on != on) {
			if (!out.empty())
				out.back().to = sec;
			out.push_back({ on, sec, sec });
		}
	}
	if (!out.empty())
		out.back().to = timeline.back().sec;
	return out;
}

/* runs of one state shorter than `shortest` take the state around them */
void smooth(std::vector<Run> &r, bool on, int shortest)
{
	std::vector<Run> out;
	for (size_t i = 0; i < r.size(); i++) {
		Run x = r[i];
		if (x.on == on && x.to - x.from < shortest && i > 0 && i + 1 < r.size())
			x.on = !on;
		if (!out.empty() && out.back().on == x.on)
			out.back().to = x.to;
		else
			out.push_back(x);
	}
	r.swap(out);
}
}

logo_marks::Result logo_marks::analyse(const std::string &ts, const std::string &logo_file)
{
	Result res;
	Reader sampler;
	if (!sampler.open(ts) || sampler.size <= 0)
		return res;

	std::vector<Luma> samples;
	for (int i = 0; i < SAMPLES; i++) {
		Luma l;
		if (sampler.seek(sampler.size / SAMPLES * i + sampler.size / SAMPLES / 2) && sampler.next(l))
			samples.push_back(std::move(l));
	}
	Mask m = load(logo_file);
	if (m.count) {
		int shown = 0;
		for (const Luma &l : samples)
			shown += score(seen(l, m)) > HIGH;
		if (shown * 10 < (int) samples.size() * 3)
			m = Mask();
	}
	if (!m.count) {
		m = learn(samples);
		if (!m.count)
			return res;
		save(m, logo_file);
	}
	res.logo = true;

	Reader all;
	if (!all.open(ts))
		return res;
	Luma prev;
	for (Luma l; all.next(l);) {
		res.timeline.push_back(seen(l, m));
		res.timeline.back().framed = framed(l, prev);
		prev = std::move(l);
	}

	std::vector<Run> parts = runs(res.timeline);
	smooth(parts, true, MIN_ON);
	smooth(parts, false, MIN_OFF);
	/* pieces of a break that ads with a busy corner split */
	for (const Run &x : parts) {
		if (x.on || x.to - x.from < MIN_PIECE)
			continue;
		if (!res.breaks.empty() && x.from - (res.breaks.back().pos + res.breaks.back().length) < MERGE_GAP)
			res.breaks.back().length = x.to - res.breaks.back().pos;
		else
			res.breaks.push_back({ x.from, x.to - x.from });
	}
	res.breaks.erase(std::remove_if(res.breaks.begin(), res.breaks.end(), [](const Break &b) {
		return b.length < MIN_BREAK || b.length > MAX_BREAK;
	}), res.breaks.end());

	/* the frame with the countdown after a break, as long as it lasts */
	for (Break &b : res.breaks) {
		int end = b.pos + b.length, last = -1;
		for (const auto &t : res.timeline) {
			if (t.sec < end - FRAME_BEFORE)
				continue;
			bool gap = last < 0 || t.sec - last > FRAME_GAP;
			/* a frame begun in time goes on; a new one only begins in time */
			if (gap && (t.sec > end + FRAME_AFTER || last > end))
				break;
			if (t.framed)
				last = t.sec;
		}
		if (last > end)
			b.length = last - b.pos;
	}
	return res;
}
