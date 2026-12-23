// fc85host.cpp : fc85 を何台か実時間で回し、音を WASAPI に出し、Python（app/engine.py）から操る窓口。UZDoom は要らない。
//
// 仕組みは ingame-emulation の舞台の橋渡し（trials/uzdoom/engine/src/fc85/fc85_bridge.cpp）と同じにしてある：
//   - 席 0（主）は音の側が求める分だけ先へ進み、席 1〜 は主が作った所まで追いつく。どの席も 1 台に 1 本のスレッド。
//   - MIDI は数珠つなぎ（席 0 の OUT → 席 1 の IN …）で、最後の OUT から、決めたチャンネルの便りだけを頭に戻す（輪）。
//   - MIDI のクロック（F8）は仮想機の時刻で席 0 の IN に置く。
//   - ベンド点の命令は下地と層（fc85_bendmix.h）で重ねる。
//   - 席の音は gain × fader × fade と自動フェーダー（limit）を通して足す。
// 違う所：曲（SNN）の音符は、F8 の番号で受けて、その F8 と同じ時刻に置く（舞台は MIDI の装置から来た時刻に置く）。
// そのために、クロックの便りを lead（既定 20 ms）だけ先に Python へ知らせる（fh_wait_clock）。
//
// 1 つのプロセスに 1 つ。窓口の関数はどのスレッドから呼んでもよい（fh_start・fh_stop は同時に呼ばない）。
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "fc85_bendmix.h"
#include "fc85_wasapi.h"

#define API extern "C" __declspec(dllexport)

namespace
{
constexpr int RATE = 48000;
constexpr int W = 320, H = 240;  // FC85_AREA_VIEW
constexpr int AREA_VIEW = 1;
constexpr int MAX_UNITS = 4;
constexpr int64_t RING = RATE;   // 1 台の音の溜まり（組）
constexpr size_t MAX_FRAMES = 24;
constexpr int BANDS = 16;
using Clock = std::chrono::steady_clock;

double ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

// ---- fc85 の窓口（fc85emu.dll。fc85 の emulator/crates/capi/include/fc85emu.h）
struct fc85_t;
#define FC85_FUNCS(X) \
	X(uint32_t, fc85_abi_version, (void)) \
	X(const char *, fc85_version, (void)) \
	X(double, fc85_frame_rate, (void)) \
	X(const char *, fc85_last_error, (void)) \
	X(fc85_t *, fc85_new, (const uint8_t *, size_t, const uint8_t *, size_t, uint32_t)) \
	X(void, fc85_free, (fc85_t *)) \
	X(int32_t, fc85_load_cart, (fc85_t *, const uint8_t *, size_t)) \
	X(int32_t, fc85_set_input, (fc85_t *, uint16_t, uint16_t)) \
	X(int32_t, fc85_run_frames, (fc85_t *, uint32_t)) \
	X(int32_t, fc85_run_us, (fc85_t *, uint32_t)) \
	X(uint64_t, fc85_frame, (fc85_t *)) \
	X(uint64_t, fc85_time_us, (fc85_t *)) \
	X(int32_t, fc85_midi_in, (fc85_t *, const uint8_t *, size_t, uint32_t)) \
	X(int32_t, fc85_midi_out, (fc85_t *, uint8_t *, uint64_t *, size_t)) \
	X(int32_t, fc85_screen_rgba, (fc85_t *, int32_t, uint8_t *, size_t)) \
	X(int32_t, fc85_audio, (fc85_t *, int16_t *, size_t)) \
	X(int32_t, fc85_audio_in, (fc85_t *, const int16_t *, size_t)) \
	X(char *, fc85_call, (fc85_t *, const char *)) \
	X(void, fc85_free_string, (char *))
#define X(r, n, a) r (*n) a;
struct Emu { FC85_FUNCS(X) } E;
#undef X

std::string lastErr;

bool LoadEmu(const char *path)
{
	if (E.fc85_new) return true;
	const int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
	std::wstring w(size_t(n), 0);
	MultiByteToWideChar(CP_UTF8, 0, path, -1, &w[0], n);
	HMODULE h = LoadLibraryW(w.c_str());
	if (!h)
	{
		lastErr = std::string("fc85emu.dll を読めない：") + path;
		return false;
	}
#define X(r, n, a) \
	E.n = reinterpret_cast<r (*) a>(reinterpret_cast<void *>(GetProcAddress(h, #n))); \
	if (!E.n) { lastErr = "fc85emu.dll に " #n " がない"; return false; }
	FC85_FUNCS(X)
#undef X
	return true;
}

std::string JsonString(const std::string &s)
{
	std::string o = "\"";
	for (char c : s)
	{
		if (c == '"' || c == '\\') o += '\\';
		if ((unsigned char)c >= 0x20) o += c;
	}
	return o + "\"";
}

// ---- 大きさ（gain・fader・fade）と自動フェーダー。舞台の橋渡しと同じ計算
struct Slew
{
	std::atomic<float> to{ 1.f }, sec{ 0.02f };
	std::atomic<uint32_t> gen{ 0 };
	float now = 1, inc = 0, end = 1;
	uint32_t seen = 0;

	void Set(double v, double s)
	{
		to = float(v);
		sec = float(std::clamp(s, 0.02, 120.0));
		gen++;
	}
	void Begin()
	{
		const uint32_t g = gen.load();
		if (g == seen) return;
		seen = g;
		end = to.load();
		inc = (end - now) / (sec.load() * RATE);
	}
	float Next()
	{
		if (now == end) return now;
		now += inc;
		if (inc == 0 || (inc > 0 ? now >= end : now <= end)) now = end;
		return now;
	}
};

struct Level
{
	Slew gain, fader, fade;
	void Begin() { gain.Begin(), fader.Begin(), fade.Begin(); }
	float Next()
	{
		const float f = fade.Next();
		const float g = gain.Next() * fader.Next();
		return f >= 1 ? g : f <= 0 ? 0.f : g * std::sin(f * 1.5707963f);
	}
};

struct Limit
{
	std::atomic<float> top{ 0.f };   // 目安（±1 を満幅とした 2 乗の平均。0 は切）
	std::atomic<float> fbTop{ 0.f }; // 帰還をつないでいる間の目安（0 は top と同じ）
	std::atomic<float> now{ 1.f };   // 今の倍率（計り）
	double slow = 0, fast = 0, quick = 0, cur = 0;
	int hot = 0;
	bool was = false;

	float Gain(int l, int r, float normal, bool fb)
	{
		static const double aq = 1 - std::exp(-1 / (0.003 * RATE)), overq = std::pow(10.0, 0.3);
		static const double as = 1 - std::exp(-1 / (0.400 * RATE)), af = 1 - std::exp(-1 / (0.030 * RATE)),
			rel = 1 - std::exp(-1 / (0.300 * RATE)), over = std::pow(10.0, 0.9);
		const double e = (double(l) * l + double(r) * r) / (2 * 32768.0 * 32768.0);
		slow += (e > slow ? as : rel) * (e - slow);
		fast += (e > fast ? af : rel) * (e - fast);
		quick += (e > quick ? aq : rel) * (e - quick);
		const float ft = fbTop.load(std::memory_order_relaxed);
		const double want = hot > 0 && ft > 0 ? std::min(ft, normal) : normal;
		cur = want < cur || cur <= 0 ? want : cur + rel * (want - cur);
		const float t = float(cur);
		if (fb && !was) quick = std::max(quick, t * 26.0);
		was = fb;
		hot = fb ? RATE / 2 : std::max(hot - 1, 0);
		const double topNow = std::max({ slow, fast / over, hot > 0 ? quick / overq : 0.0 });
		return topNow <= t ? 1.f : float(std::sqrt(t / topNow));
	}
};

// 計り：山と 2 乗の平均（下がりは 300 ms）
struct Meter
{
	std::atomic<float> peak{ 0.f }, rms{ 0.f };
	double p = 0, r = 0;
	void Push(double l, double rr)
	{
		static const double rel = 1 - std::exp(-1 / (0.300 * RATE));
		const double a = std::max(std::fabs(l), std::fabs(rr)) / 32768.0, e = (l * l + rr * rr) / (2 * 32768.0 * 32768.0);
		p = a > p ? a : p - rel * p;
		r += rel * (e - r);
	}
	void Publish() { peak = float(p), rms = float(std::sqrt(r)); }
};

// 16 の帯域（40 Hz〜12 kHz）。舞台の VizBank と同じ
struct Bank
{
	double b0[BANDS], a1[BANDS], a2[BANDS], z1[BANDS] = {}, z2[BANDS] = {}, env[BANDS] = {}, att, rel;
	std::atomic<float> out[BANDS];
	Bank()
	{
		for (int k = 0; k < BANDS; k++)
		{
			const double f = 40 * std::pow(12000.0 / 40, double(k) / (BANDS - 1));
			const double w = 2 * 3.14159265358979323846 * f / RATE, al = std::sin(w) / 4, a0 = 1 + al;
			b0[k] = al / a0, a1[k] = -2 * std::cos(w) / a0, a2[k] = (1 - al) / a0;
			out[k] = 0;
		}
		att = 1 - std::exp(-1 / (0.004 * RATE)), rel = 1 - std::exp(-1 / (0.15 * RATE));
	}
	void Push(double x)
	{
		for (int k = 0; k < BANDS; k++)
		{
			const double y = b0[k] * x + z1[k];
			z1[k] = -a1[k] * y + z2[k];
			z2[k] = -b0[k] * x - a2[k] * y;
			const double y2 = y * y;
			env[k] += (y2 - env[k]) * (y2 > env[k] ? att : rel) + 1e-30;
		}
	}
	void Publish()
	{
		for (int k = 0; k < BANDS; k++)
			out[k] = float(std::clamp((10 * std::log10(std::max(2 * env[k], 1e-12)) + 60) / 54, 0.0, 1.0));
	}
};

struct Frame
{
	std::vector<uint8_t> px; // R・G・B・A
	uint64_t frame = 0;
	int64_t aStart = 0;
};

struct Ctl { enum Kind { CART, ON, OFF } kind; std::vector<uint8_t> data; };
struct Timed { double pair; std::string cmd; };
struct TickMidi { double tick; std::vector<uint8_t> b; };

struct Host;

struct Unit
{
	int idx = 0;
	fc85_t *m = nullptr;
	std::thread th;

	std::mutex amx; // ring・base
	std::vector<int16_t> ring = std::vector<int16_t>(size_t(RING) * 2);
	int64_t base = 0;
	std::atomic<int64_t> end{ 0 }; // 作った組（通し番号）
	int64_t missing = 0;           // 足すときに間に合わなかった組

	std::mutex cmx; // 列
	std::vector<std::string> bends;
	std::vector<Timed> timed;
	std::vector<TickMidi> tmidi;   // F8 の番号の順（席 0 だけ）
	std::vector<Ctl> ctls;
	std::vector<uint8_t> midiIn;
	std::vector<uint8_t> cart;
	uint16_t padA = 0, padB = 0;
	bool padDirty = false;

	std::mutex wmx;
	std::condition_variable cv;

	std::mutex fmx;
	std::deque<Frame> frames;
	std::vector<std::vector<uint8_t>> pool;

	fc85b::BendMix mix;
	std::atomic<bool> fb{ false }, powered{ true };
	std::atomic<uint64_t> midiInBytes{ 0 }, midiOutBytes{ 0 }, midiLost{ 0 };
	Level level;
	Limit limit;
	Meter meter;

	// スレッドの中だけ
	std::vector<int16_t> abuf = std::vector<int16_t>(size_t(RATE) * 2);
	double frameUs = 0;
	uint64_t frameT0 = 0;
	int64_t frameAudio = 0, stepPair = 0;
	double busyMs = 0;                  // 計算の時間の和
	std::atomic<double> load{ 0 };      // 1 台の計算の重さ（音の長さに対する割合）
	double loadAcc = 0;
	int64_t loadFrom = 0;
};

struct ClockEv { uint8_t b[3]; int n; double tick; };

struct Host
{
	std::vector<uint8_t> boot, chars;
	int units = 0;
	Unit u[MAX_UNITS];
	std::atomic<bool> quit{ false };

	// 音の側
	int audio = 0; // 0 装置なし（壁時計で進める）、1 WASAPI の既定の周期、2 最小の周期、3 呼ぶ側が取る（fh_pull）
	fc85w::Output *out = nullptr;
	fc85w::Info info;
	std::thread wall;
	std::atomic<int64_t> consumed{ 0 }, zeros{ 0 }, underruns{ 0 }, underPairs{ 0 }, slackMin{ INT64_MAX };
	std::atomic<int64_t> want{ 0 };     // fh_pull が待っている組まで
	std::atomic<int> margin{ RATE * 16 / 1000 }, extraMax{ RATE * 20 / 1000 };
	std::atomic<int64_t> extra{ 0 }, extraPeak{ 0 }, extraFull{ 0 }, maxReq{ 0 };
	int64_t burst = 0, calls = 0;
	Clock::time_point lastCb{}, lowAt{}, reqAt{};
	Meter master;
	std::vector<float> mixed; // Pull だけが触る（thread_local にすると、w64devkit の DLL ではスレッドの終わりで落ちる）
	Bank bank;
	int bankN = 0;

	std::mutex recMx;
	bool recOn = false;
	std::vector<int16_t> rec;

	// クロック
	std::atomic<double> bpm{ 120.0 };
	std::atomic<bool> run{ false }, sync{ false };
	std::atomic<int> pend{ 0 };
	double nextUs = 0;                  // 次の F8 の時刻（席 0 の µs）
	double leadUs = 20000;
	std::mutex tmx;
	int64_t tickLast = -1;
	double tickLastPair = 0, tickPairs = 0;
	int64_t told = -1;                  // Python に知らせた F8 の番号
	std::mutex kmx;
	std::condition_variable kcv;
	std::deque<ClockEv> kq;

	// 輪
	std::atomic<bool> ring{ false };
	std::atomic<uint32_t> ringMask{ 0x7FFF };
	uint8_t rs = 0, rneed = 0, rgot = 0, rdata[2] = {};

	std::mutex ansMx;
	std::deque<std::string> answers;

	void Say(const std::string &s)
	{
		std::lock_guard<std::mutex> l(ansMx);
		if (answers.size() < 200) answers.push_back(s);
	}

	double TickAtPair(double pair)
	{
		std::lock_guard<std::mutex> l(tmx);
		return tickLast < 0 || tickPairs <= 0 ? -1 : tickLast + (pair - tickLastPair) / tickPairs;
	}
	double PairAtTick(double tick)
	{
		std::lock_guard<std::mutex> l(tmx);
		return tickLast < 0 || tickPairs <= 0 ? -1 : tickLastPair + (tick - tickLast) * tickPairs;
	}

	// いま聞こえている組
	int64_t Heard()
	{
		int64_t pairs = 0, at = 0;
		if (out && fc85w::Played(out, &pairs, &at))
		{
			const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
			pairs += std::clamp<int64_t>(now - at, 0, 50000000) * RATE / 1000000000LL - zeros;
			return std::clamp<int64_t>(pairs, 0, consumed);
		}
		return consumed;
	}

	void Tell(const uint8_t *b, int n, double tick)
	{
		ClockEv e{ { 0, 0, 0 }, n, tick };
		memcpy(e.b, b, size_t(n));
		{
			std::lock_guard<std::mutex> l(kmx);
			if (kq.size() > 4096) kq.pop_front();
			kq.push_back(e);
		}
		kcv.notify_all();
	}

	bool Start();
	void Stop();
	void RunMain();
	void RunFollow(Unit &s);
	void Apply(Unit &s, std::vector<uint8_t> &mi);
	void Advance(Unit &s, double stepUs);
	void ClockStep(double stepUs);
	void Route(int from, const uint8_t *b, size_t n);
	bool Need();
	void Pull(int16_t *o, size_t pairs);
	void Guard(int64_t low, Clock::time_point now);
};

Host *g;
std::mutex gmx;

// 列の中身を、進める区切りの境で当てる
void Host::Apply(Unit &s, std::vector<uint8_t> &mi)
{
	std::vector<std::string> todo;
	std::vector<Ctl> ctl;
	uint16_t a = 0, b = 0;
	bool pd = false;
	const int64_t at = s.end;
	{
		std::lock_guard<std::mutex> l(s.cmx);
		todo.swap(s.bends);
		for (size_t k = 0; k < s.timed.size();)
			if (s.timed[k].pair <= double(at))
			{
				todo.push_back(std::move(s.timed[k].cmd));
				s.timed.erase(s.timed.begin() + k);
			}
			else k++;
		ctl.swap(s.ctls);
		mi.clear();
		mi.swap(s.midiIn);
		a = s.padA, b = s.padB, pd = s.padDirty;
		s.padDirty = false;
	}
	const double fps = E.fc85_frame_rate();
	for (auto &c : ctl)
	{
		const double before = double(E.fc85_time_us(s.m));
		if (c.kind == Ctl::OFF)
		{
			s.powered = false;
			continue;
		}
		if (c.kind == Ctl::CART) s.cart = std::move(c.data);
		else if (s.powered) continue;
		if (E.fc85_load_cart(s.m, s.cart.empty() ? nullptr : s.cart.data(), s.cart.size()) < 0)
			Say(std::string("fc85_load_cart: ") + E.fc85_last_error());
		s.powered = true;
		s.mix.Reset();
		s.fb = false;
		if (s.idx == 0) nextUs += double(E.fc85_time_us(s.m)) - before; // 次の F8 までの間は保つ
		s.frameT0 = E.fc85_time_us(s.m);
		s.frameUs = 1e6 / fps;
		s.frameAudio = at;
		pd = true;
	}
	if (pd) E.fc85_set_input(s.m, a, b);
	auto send = [&](const std::string &cmd) {
		if (cmd.compare(0, 3, "fb ") == 0) s.fb = cmd.size() < 4 || cmd.compare(cmd.size() - 4, 4, " off") != 0;
		else if (cmd == "factory") s.fb = false;
		const std::string j = "{\"id\":1,\"method\":\"bend\",\"params\":{\"cmd\":" + JsonString(cmd) + "}}";
		char *r = E.fc85_call(s.m, j.c_str());
		if (!r) Say(std::string("bend ") + cmd + ": " + E.fc85_last_error());
		else
		{
			if (strstr(r, "\"error\"")) Say("席 " + std::to_string(s.idx) + " bend " + cmd + ": " + r);
			E.fc85_free_string(r);
		}
	};
	for (auto &c : todo)
		if (c.compare(0, 5, "lane ") == 0)
		{
			const auto w = fc85b::Split(c, " ");
			if (w.size() >= 3) s.mix.On(w[1], w[2] == "on");
		}
		else s.mix.Base(c, send);
	double tick = TickAtPair(double(at));
	if (tick < 0) tick = double(at) / (RATE * 0.5 / 24); // クロックがまだなければ 120 BPM の時間から
	s.mix.Step(tick, double(at - s.stepPair) / RATE, send);
	s.stepPair = at;
}

// この区切りの中に来る F8 と、F8 の番号で受けた曲の便りを、時刻の順に席 0 の MIDI IN に置く
void Host::ClockStep(double stepUs)
{
	Unit &s = u[0];
	const double now = double(E.fc85_time_us(s.m)), made = double(s.end.load());
	struct Ev { double us; std::vector<uint8_t> b; };
	std::vector<Ev> ev;
	if (const int rt = pend.exchange(0))
	{
		const uint8_t b = uint8_t(rt);
		ev.push_back({ 0, { b } });
		if (rt != 0xFC) nextUs = now + 1000 + leadUs; // Python が最初の F8 の音符を用意する間を空ける
		if (rt == 0xFA)
		{
			std::lock_guard<std::mutex> l(tmx);
			tickLast = -1;
			told = -1;
		}
		Tell(&b, 1, rt == 0xFA ? 0 : double(told + 1));
	}
	const double iv = 60e6 / (std::clamp(bpm.load(), 20.0, 400.0) * 24);
	std::vector<TickMidi> due;
	if (run)
	{
		if (nextUs < now - iv || nextUs > now + 1e6) nextUs = now;
		int64_t next;
		{
			std::lock_guard<std::mutex> l(tmx);
			next = tickLast + 1;
		}
		// 先に知らせる（lead の内に来る F8）
		for (; nextUs + double(told + 1 - next) * iv < now + stepUs + leadUs; told++)
		{
			const int64_t t = told + 1;
			if (t > 0 && t % 96 == 0 && t / 6 < 16384)
			{
				const uint8_t spp[3] = { 0xF2, uint8_t((t / 6) & 0x7F), uint8_t((t / 6) >> 7) };
				Tell(spp, 3, double(t));
			}
			const uint8_t f8 = 0xF8;
			Tell(&f8, 1, double(t));
		}
		for (; nextUs < now + stepUs; nextUs += iv)
		{
			const double at = std::max(0.0, nextUs - now);
			{
				std::lock_guard<std::mutex> l(tmx);
				next = tickLast + 1;
			}
			if (sync && next > 0 && next % 6 == 0 && next / 6 < 16384)
			{
				ev.push_back({ at, { 0xF2, uint8_t((next / 6) & 0x7F), uint8_t((next / 6) >> 7) } });
				sync = false;
			}
			ev.push_back({ at, { 0xF8 } });
			{
				std::lock_guard<std::mutex> l(tmx);
				tickLast = next;
				tickLastPair = made + (nextUs - now) * RATE / 1e6;
				tickPairs = iv * RATE / 1e6;
			}
		}
	}
	{
		// 曲の便り：この区切りの中に来る番号（小数も）を、その時刻に。もう過ぎた番号（間に合わなかった）と、クロックが
		// 止まっているときのものは、すぐ
		std::lock_guard<std::mutex> l(s.cmx);
		const double last = (tickLastPair - made) * 1e6 / RATE; // 最後の F8 の、区切りの頭からの時刻
		size_t k = 0;
		for (; k < s.tmidi.size(); k++)
		{
			double at = 0;
			if (run)
			{
				if (tickLast < 0) break;
				at = last + (s.tmidi[k].tick - double(tickLast)) * iv;
				if (at >= stepUs) break;
				if (at < -1000) s.midiLost++;
			}
			ev.push_back({ std::max(at, 0.0), std::move(s.tmidi[k].b) });
		}
		s.tmidi.erase(s.tmidi.begin(), s.tmidi.begin() + k);
	}
	std::stable_sort(ev.begin(), ev.end(), [](const Ev &x, const Ev &y) { return x.us < y.us; });
	for (auto &e : ev)
	{
		E.fc85_midi_in(s.m, e.b.data(), e.b.size(), uint32_t(e.us));
		s.midiInBytes += e.b.size();
	}
}

void Host::Route(int from, const uint8_t *b, size_t n)
{
	for (int k = from + 1; k < units; k++)
	{
		Unit &d = u[k];
		if (!d.powered) continue; // 電源の切れた席は線を素通りさせる
		std::lock_guard<std::mutex> l(d.cmx);
		if (d.midiIn.size() + n <= 4096) d.midiIn.insert(d.midiIn.end(), b, b + n);
		return;
	}
	if (!ring) return;
	std::vector<uint8_t> back;
	for (size_t i = 0; i < n; i++) // 最後の席のスレッドだけが来る
	{
		const uint8_t c = b[i];
		if (c >= 0xF8) continue;
		if (c & 0x80)
		{
			rs = c < 0xF0 ? c : 0;
			rgot = 0;
			rneed = ((c & 0xF0) == 0xC0 || (c & 0xF0) == 0xD0) ? 1 : 2;
			continue;
		}
		if (!rs) continue;
		rdata[rgot++] = c;
		if (rgot < rneed) continue;
		rgot = 0;
		if (!(ringMask & (1u << (rs & 0x0F)))) continue;
		back.push_back(rs);
		back.insert(back.end(), rdata, rdata + rneed);
	}
	if (back.empty()) return;
	std::lock_guard<std::mutex> l(u[0].cmx);
	if (u[0].midiIn.size() + back.size() <= 4096) u[0].midiIn.insert(u[0].midiIn.end(), back.begin(), back.end());
}

// stepUs だけ（フレームの終わりに近ければ、ちょうど終わりまで）進めて、音・MIDI OUT・画を取り出す
void Host::Advance(Unit &s, double stepUs)
{
	const double fps = E.fc85_frame_rate();
	const auto t0 = Clock::now();
	int got = 0;
	bool done = false, exact = false;
	if (!s.powered)
	{
		got = int(std::min(stepUs * RATE / 1e6 + 0.5, RATE / fps));
		got = std::max(got, 1);
		std::fill(s.abuf.begin(), s.abuf.begin() + size_t(got) * 2, int16_t(0));
		done = s.end + got - s.frameAudio >= int64_t(RATE / fps);
	}
	else
	{
		const double left = s.frameUs - double(E.fc85_time_us(s.m) - s.frameT0);
		if (left <= stepUs * 1.5)
		{
			done = exact = E.fc85_run_frames(s.m, 1) >= 0;
			if (!done) Say(std::string("fc85_run_frames: ") + E.fc85_last_error());
		}
		else done = E.fc85_run_us(s.m, uint32_t(std::max(stepUs, 50.0))) > 0;
		got = std::max(0, E.fc85_audio(s.m, s.abuf.data(), RATE));
	}
	const double took = ms(Clock::now() - t0);
	{
		std::lock_guard<std::mutex> l(s.amx);
		const int64_t e = s.end;
		for (int i = 0; i < got; i++)
		{
			const size_t r = size_t((e + i) % RING);
			s.ring[r * 2] = s.abuf[size_t(i) * 2];
			s.ring[r * 2 + 1] = s.abuf[size_t(i) * 2 + 1];
		}
		s.end = e + got;
		if (s.end - s.base > RING) s.base = s.end - RING;
	}
	s.loadAcc += took;
	if (s.end - s.loadFrom >= RATE)
	{
		s.load = s.loadAcc / (double(s.end - s.loadFrom) * 1000 / RATE);
		s.loadAcc = 0;
		s.loadFrom = s.end;
	}
	if (s.powered)
	{
		uint8_t mo[256];
		for (int k = 0; k < 8; k++)
		{
			const int n = E.fc85_midi_out(s.m, mo, nullptr, sizeof mo);
			if (n <= 0) break;
			s.midiOutBytes += uint64_t(n);
			Route(s.idx, mo, size_t(n));
			if (n < int(sizeof mo)) break;
		}
	}
	if (!done) return;
	if (s.powered)
	{
		const uint64_t t = E.fc85_time_us(s.m);
		if (exact && t > s.frameT0) s.frameUs = std::clamp(double(t - s.frameT0), 1000.0, 200000.0);
		s.frameT0 = t;
	}
	Frame f;
	{
		std::lock_guard<std::mutex> l(s.fmx);
		if (!s.pool.empty())
		{
			f.px = std::move(s.pool.back());
			s.pool.pop_back();
		}
	}
	f.px.resize(size_t(W) * H * 4);
	if (s.powered) E.fc85_screen_rgba(s.m, AREA_VIEW, f.px.data(), f.px.size());
	else std::fill(f.px.begin(), f.px.end(), uint8_t(0));
	f.aStart = s.frameAudio;
	f.frame = s.powered ? E.fc85_frame(s.m) : 0;
	s.frameAudio = s.end;
	std::lock_guard<std::mutex> l(s.fmx);
	s.frames.push_back(std::move(f));
	while (s.frames.size() > MAX_FRAMES)
	{
		if (s.pool.size() < 4) s.pool.push_back(std::move(s.frames.front().px));
		s.frames.pop_front();
	}
}

bool Host::Need()
{
	const int64_t e = u[0].end;
	if (audio == 3) return e < want;
	return e - consumed < std::max<int64_t>(RATE / 100, maxReq + margin) + extra;
}

void Host::RunMain()
{
	int ok = 0;
	void *boost = fc85w::BoostThread(2, false, &ok);
	Unit &s = u[0];
	std::vector<uint8_t> mi;
	while (!quit)
	{
		Apply(s, mi);
		if (!mi.empty() && s.powered)
		{
			s.midiInBytes += mi.size();
			E.fc85_midi_in(s.m, mi.data(), mi.size(), 0);
		}
		else if (!mi.empty()) Route(0, mi.data(), mi.size());
		if (!Need())
		{
			extraFull = extra.load();
			std::unique_lock<std::mutex> l(s.wmx);
			s.cv.wait_for(l, std::chrono::milliseconds(2), [&] { return quit || Need(); });
			continue;
		}
		constexpr double slice = 2000;
		double step = slice;
		if (s.powered)
		{
			const double left = s.frameUs - double(E.fc85_time_us(s.m) - s.frameT0);
			if (left <= slice * 1.5) step = std::max(left, 0.0);
			ClockStep(step);
		}
		Advance(s, slice);
		for (int k = 1; k < units; k++) u[k].cv.notify_one();
	}
	fc85w::UnboostThread(boost);
}

void Host::RunFollow(Unit &s)
{
	int ok = 0;
	void *boost = fc85w::BoostThread(2, false, &ok);
	std::vector<uint8_t> mi;
	while (!quit)
	{
		Apply(s, mi);
		if (!mi.empty())
		{
			s.midiInBytes += mi.size();
			if (s.powered) E.fc85_midi_in(s.m, mi.data(), mi.size(), 0);
			else Route(s.idx, mi.data(), mi.size());
		}
		const int64_t target = u[0].end, e = s.end;
		if (e >= target)
		{
			std::unique_lock<std::mutex> l(s.wmx);
			s.cv.wait_for(l, std::chrono::milliseconds(2), [&] { return quit || u[0].end > s.end; });
			continue;
		}
		Advance(s, std::clamp(double(target - e) * 1e6 / RATE, 50.0, 2000.0));
		if (audio == 3) u[0].cv.notify_all(); // fh_pull が待っている
	}
	fc85w::UnboostThread(boost);
}

// 溜まりの余裕を、足りなくなりかけたときだけ広げる（舞台の GuardMargin と同じ）
void Host::Guard(int64_t low, Clock::time_point now)
{
	constexpr int64_t LOW = RATE * 15 / 10000;
	const int64_t top = extraMax;
	if (top <= 0 || u[0].end < RATE) return;
	if (low < LOW)
	{
		const int64_t w = std::min(top, extraFull + LOW - low);
		if (w > extra) extra = w;
		if (extra > extraPeak) extraPeak = extra.load();
		lowAt = now;
	}
	else if (extra > 0 && now - lowAt > std::chrono::seconds(10))
	{
		extra = std::max<int64_t>(0, extra - RATE / 1000);
		lowAt += std::chrono::seconds(1);
	}
}

// 音の側が組を取る：席の音を大きさと自動フェーダーを通して足す
void Host::Pull(int16_t *o, size_t pairs)
{
	const int64_t first = consumed;
	calls++;
	const int64_t have = u[0].end - first;
	const size_t got = size_t(std::clamp<int64_t>(have, 0, int64_t(pairs)));
	int64_t low = have - int64_t(pairs);
	mixed.assign(got * 2, 0.f);
	for (int k = 0; k < units; k++)
	{
		Unit &s = u[k];
		s.level.Begin();
		const float top = s.limit.top;
		const bool fb = s.fb;
		std::lock_guard<std::mutex> l(s.amx);
		const int64_t e = s.end;
		float lg = 1;
		for (size_t i = 0; i < got; i++)
		{
			const int64_t p = first + int64_t(i);
			const float sg = s.level.Next();
			if (p < s.base) continue;
			if (p >= e)
			{
				s.missing++;
				continue;
			}
			const size_t r = size_t(p % RING) * 2;
			if (top > 0) lg = s.limit.Gain(s.ring[r], s.ring[r + 1], top, fb);
			const float gg = sg * lg, a = s.ring[r] * gg, b = s.ring[r + 1] * gg;
			mixed[i * 2] += a;
			mixed[i * 2 + 1] += b;
			s.meter.Push(a, b);
		}
		s.limit.now = lg;
		s.meter.Publish();
		s.base = std::max(s.base, std::min(first + int64_t(got), e));
		if (k && s.powered) low = std::min(low, e - first - int64_t(pairs));
	}
	for (size_t i = 0; i < got; i++)
	{
		const float l = std::clamp(mixed[i * 2], -32768.f, 32767.f), r = std::clamp(mixed[i * 2 + 1], -32768.f, 32767.f);
		o[i * 2] = int16_t(std::lround(l));
		o[i * 2 + 1] = int16_t(std::lround(r));
		master.Push(l, r);
		bank.Push((double(l) + r) / 65536.0);
	}
	if (got < pairs)
	{
		memset(o + got * 2, 0, (pairs - got) * 4);
		if (u[0].end > 0)
		{
			underruns++;
			underPairs += int64_t(pairs - got);
		}
		zeros += int64_t(pairs - got);
	}
	master.Publish();
	if ((bankN += int(got)) >= 256) bankN = 0, bank.Publish();
	{
		std::lock_guard<std::mutex> l(recMx);
		if (recOn) rec.insert(rec.end(), o, o + pairs * 2);
	}
	consumed = first + int64_t(got);
	if (audio == 3) return;
	const auto now = Clock::now();
	if (now - lastCb > std::chrono::milliseconds(2)) burst = 0;
	lastCb = now;
	burst += int64_t(pairs);
	if (calls > 4)
	{
		if (burst >= maxReq) maxReq = burst, reqAt = now;
		else if (now - reqAt > std::chrono::seconds(5)) maxReq = burst, reqAt = now; // 最近の最大（5 秒で忘れる）
		if (u[0].end > RATE && low < slackMin) slackMin = low;
		Guard(low, now);
	}
	{
		std::lock_guard<std::mutex> l(u[0].wmx);
	}
	u[0].cv.notify_one();
}

bool Host::Start()
{
	const double fps = E.fc85_frame_rate();
	for (int k = 0; k < units; k++)
	{
		Unit &s = u[k];
		s.idx = k;
		s.mix.seat = k;
		s.mix.Reset();
		s.m = E.fc85_new(boot.data(), boot.size(), chars.data(), chars.size(), 0);
		if (!s.m || (!s.cart.empty() && E.fc85_load_cart(s.m, s.cart.data(), s.cart.size()) < 0))
		{
			lastErr = std::string("fc85 を始められない：") + E.fc85_last_error();
			return false;
		}
		s.frameUs = 1e6 / fps;
		s.frameT0 = E.fc85_time_us(s.m);
	}
	if (audio == 1 || audio == 2)
	{
		std::string err;
		auto pull = [](int16_t *o, size_t n, void *h) { static_cast<Host *>(h)->Pull(o, n); };
		out = fc85w::Open(audio == 2, RATE * 10 / 1000, pull, this, &info, &err);
		if (!out)
		{
			Say("音の装置を開けない（音なしで進める）：" + err);
			audio = 0;
		}
	}
	u[0].th = std::thread([this] { RunMain(); });
	for (int k = 1; k < units; k++) u[k].th = std::thread([this, k] { RunFollow(u[k]); });
	if (audio == 0)
		wall = std::thread([this] {
			std::vector<int16_t> tmp(size_t(RATE / 100) * 2);
			auto t = Clock::now();
			while (!quit)
			{
				t += std::chrono::milliseconds(10);
				std::this_thread::sleep_until(t);
				Pull(tmp.data(), size_t(RATE / 100));
			}
		});
	return true;
}

void Host::Stop()
{
	quit = true;
	if (out) fc85w::Close(out);
	out = nullptr;
	if (wall.joinable()) wall.join();
	kcv.notify_all();
	for (int k = 0; k < units; k++)
	{
		u[k].cv.notify_all();
		if (u[k].th.joinable()) u[k].th.join();
		if (u[k].m) E.fc85_free(u[k].m);
		u[k].m = nullptr;
	}
}

Unit *At(int seat) { return g && seat >= 0 && seat < g->units ? &g->u[seat] : nullptr; }
} // namespace

// ---- 窓口

// emu：fc85emu.dll の道（UTF-8）。audio は Host::audio。戻り値 0、しくじれば -1（文は fh_error）
API int fh_start(const char *emu, const uint8_t *boot, int bootLen, const uint8_t *chars, int charsLen, const uint8_t *cart,
	int cartLen, int units, int audio, int marginMs, int extraMs, int leadMs)
{
	std::lock_guard<std::mutex> l(gmx);
	if (g)
	{
		lastErr = "もう動いている";
		return -1;
	}
	if (!LoadEmu(emu)) return -1;
	auto h = std::make_unique<Host>();
	h->boot.assign(boot, boot + bootLen);
	h->chars.assign(chars, chars + charsLen);
	h->units = std::clamp(units, 1, MAX_UNITS);
	h->audio = std::clamp(audio, 0, 3);
	h->margin = RATE * std::clamp(marginMs, 0, 300) / 1000;
	h->extraMax = RATE * std::clamp(extraMs, 0, 300) / 1000;
	h->leadUs = 1000.0 * std::clamp(leadMs, 0, 200);
	for (int k = 0; k < h->units; k++)
		if (cartLen > 0) h->u[k].cart.assign(cart, cart + cartLen);
	if (!h->Start())
	{
		h->Stop();
		return -1;
	}
	g = h.release();
	return 0;
}

API void fh_stop()
{
	std::lock_guard<std::mutex> l(gmx);
	if (!g) return;
	Host *h = g;
	h->Stop();
	g = nullptr;
	delete h;
}

API const char *fh_error() { return lastErr.c_str(); }
API const char *fh_version() { return E.fc85_version ? E.fc85_version() : ""; }

// audio 3：pairs 組を作らせて取る（どの席も作り終えるまで待つ）
API int fh_pull(int16_t *out, int pairs)
{
	if (!g || g->audio != 3) return -1;
	Host &h = *g;
	h.want = h.consumed + pairs;
	h.u[0].cv.notify_all();
	for (int k = 0; k < h.units; k++)
		while (h.u[k].end < h.want)
		{
			std::unique_lock<std::mutex> l(h.u[0].wmx);
			h.u[0].cv.wait_for(l, std::chrono::milliseconds(1));
		}
	h.Pull(out, size_t(pairs));
	return pairs;
}

API void fh_cart(int seat, const uint8_t *data, int len)
{
	Unit *s = At(seat);
	if (!s) return;
	std::lock_guard<std::mutex> l(s->cmx);
	s->ctls.push_back({ Ctl::CART, len > 0 ? std::vector<uint8_t>(data, data + len) : std::vector<uint8_t>() });
}

API void fh_power(int seat, int on)
{
	Unit *s = At(seat);
	if (!s) return;
	std::lock_guard<std::mutex> l(s->cmx);
	s->ctls.push_back({ on ? Ctl::ON : Ctl::OFF, {} });
}

API int fh_powered(int seat) { return At(seat) ? int(At(seat)->powered.load()) : 0; }

API void fh_pad(int seat, int a, int b)
{
	Unit *s = At(seat);
	if (!s) return;
	std::lock_guard<std::mutex> l(s->cmx);
	s->padA = uint16_t(a);
	s->padB = uint16_t(b);
	s->padDirty = true;
}

// 次の区切りで MIDI IN に置く
API void fh_midi(int seat, const uint8_t *b, int n)
{
	Unit *s = At(seat);
	if (!s || n <= 0) return;
	std::lock_guard<std::mutex> l(s->cmx);
	if (s->midiIn.size() + size_t(n) <= 4096) s->midiIn.insert(s->midiIn.end(), b, b + n);
}

// F8 の番号 tick と同じ時刻に、席 0 の MIDI IN に置く
API void fh_midi_tick(double tick, const uint8_t *b, int n)
{
	Unit *s = At(0);
	if (!s || n <= 0) return;
	std::lock_guard<std::mutex> l(s->cmx);
	if (s->tmidi.size() > 8192) return;
	auto at = std::upper_bound(s->tmidi.begin(), s->tmidi.end(), tick, [](double t, const TickMidi &x) { return t < x.tick; });
	s->tmidi.insert(at, TickMidi{ tick, std::vector<uint8_t>(b, b + n) });
}

API void fh_midi_clear()
{
	if (Unit *s = At(0))
	{
		std::lock_guard<std::mutex> l(s->cmx);
		s->tmidi.clear();
	}
}

API void fh_ring(int on, int mask)
{
	if (!g) return;
	g->ringMask = uint32_t(mask);
	g->ring = on != 0;
}

// what：0 止める（FC）、1 頭から（FA）、2 続き（FB）、3 位置をそろえる（F2）、4 テンポ（動いていなければ FA で始める）
API void fh_clock(int what, double bpm)
{
	if (!g) return;
	if (what == 0) g->run = false, g->pend = 0xFC;
	else if (what == 1 || what == 2) g->pend = what == 1 ? 0xFA : 0xFB, g->run = true;
	else if (what == 3) { if (g->run) g->sync = true; }
	else if (bpm >= 20 && bpm <= 400)
	{
		g->bpm = bpm;
		if (!g->run) g->pend = 0xFA, g->run = true;
	}
}

// Python がまだ取っていないクロックの便りの数（書き出しで、曲を作る側と足並みをそろえる）
API int fh_clock_left()
{
	if (!g) return 0;
	std::lock_guard<std::mutex> l(g->kmx);
	return int(g->kq.size());
}

API double fh_bpm() { return g && g->run ? g->bpm.load() : 0; }
API double fh_tick_now() { return g ? g->TickAtPair(double(g->u[0].end.load())) : -1; }
API double fh_tick_heard() { return g ? g->TickAtPair(double(g->Heard())) : -1; }
API double fh_time() { return g ? double(g->Heard()) / RATE : 0; }
API double fh_made() { return g ? double(g->u[0].end.load()) / RATE : 0; }

// クロックの便りを 1 つ取る（lead だけ先に来る）。戻り値は byte の数、来なければ 0
API int fh_wait_clock(uint8_t *b, double *tick, int timeoutMs)
{
	if (!g) return 0;
	Host &h = *g;
	std::unique_lock<std::mutex> l(h.kmx);
	if (h.kq.empty() && timeoutMs > 0) h.kcv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return h.quit || !h.kq.empty(); });
	if (h.kq.empty()) return 0;
	const ClockEv e = h.kq.front();
	h.kq.pop_front();
	memcpy(b, e.b, 3);
	*tick = e.tick;
	return e.n;
}

// ---- ベンド（中身は fc85_bendmix.h の頭、命令は fc85 の仕様書 §11）
API void fh_bend(int seat, const char *cmd)
{
	Unit *s = At(seat);
	if (!s) return;
	std::lock_guard<std::mutex> l(s->cmx);
	s->bends.push_back(cmd);
}

API int fh_bend_at(int seat, double tick, const char *cmd)
{
	Unit *s = At(seat);
	const double pair = s ? g->PairAtTick(tick) : -1;
	if (pair < 0) return 0;
	std::lock_guard<std::mutex> l(s->cmx);
	if (s->timed.size() > 8192) return 0;
	s->timed.push_back({ pair, cmd });
	return 1;
}

// まだ当てていない命令を捨てる（tick から後。負なら全部）。lane（層の入れ切り）は残す
API void fh_bend_clear(int seat, double tick)
{
	Unit *s = At(seat);
	if (!s) return;
	const double pair = tick >= 0 ? g->PairAtTick(tick) : -1;
	std::lock_guard<std::mutex> l(s->cmx);
	auto &t = s->timed;
	t.erase(std::remove_if(t.begin(), t.end(), [&](const Timed &x) { return x.pair >= pair && x.cmd.compare(0, 5, "lane ") != 0; }), t.end());
}

API int fh_lane(int mask, const char *name, double prio, const char *cmds, double gate, double tail, int on)
{
	if (!g) return 0;
	bool ok = true;
	for (int k = 0; k < g->units; k++)
		if (mask >> k & 1) ok = g->u[k].mix.Define(name, prio, cmds, gate, tail, on) && ok;
	return ok;
}

API void fh_lane_on(int mask, const char *name, int on)
{
	if (!g) return;
	for (int k = 0; k < g->units; k++)
		if (mask >> k & 1) g->u[k].mix.On(name, on != 0);
}

API void fh_lanes_off()
{
	if (!g) return;
	for (int k = 0; k < g->units; k++) g->u[k].mix.AllOff();
}

API int fh_lane_seats(const char *name)
{
	int m = 0;
	for (int k = 0; g && k < g->units; k++)
		if (g->u[k].mix.IsOn(name)) m |= 1 << k;
	return m;
}

// ---- 音の大きさ。which：0 gain、1 fader、2 fade
API void fh_level(int seat, int which, double v, double sec)
{
	Unit *s = At(seat);
	if (!s) return;
	(which == 0 ? s->level.gain : which == 1 ? s->level.fader : s->level.fade).Set(std::clamp(v, 0.0, which == 2 ? 1.0 : 4.0), sec);
}

API void fh_limit(int seat, double db, double fbDb)
{
	Unit *s = At(seat);
	if (!s) return;
	s->limit.top = db < 0 ? float(std::pow(10.0, std::max(db, -60.0) / 10)) : 0.f;
	s->limit.fbTop = fbDb < 0 ? float(std::pow(10.0, std::max(fbDb, -60.0) / 10)) : 0.f;
}

API void fh_volume(double v)
{
	if (g && g->out) fc85w::SetVolume(g->out, float(std::clamp(v, 0.0, 1.0)));
}

// ---- 画と計り

// 今聞こえている所の画（R・G・B・A、320×240）。戻り値はフレームの番号、なければ -1
API int64_t fh_screen(int seat, uint8_t *rgba)
{
	Unit *s = At(seat);
	if (!s) return -1;
	const int64_t heard = g->Heard();
	std::lock_guard<std::mutex> l(s->fmx);
	if (s->frames.empty()) return -1;
	size_t k = 0;
	while (k + 1 < s->frames.size() && s->frames[k + 1].aStart <= heard) k++;
	memcpy(rgba, s->frames[k].px.data(), size_t(W) * H * 4);
	return int64_t(s->frames[k].frame);
}

// 0・1 主の山・平均、2 から席ごとに 4 つ（山・平均・自動フェーダーの倍率・計算の重さ）、その後に 16 の帯域。戻り値は数
API int fh_meters(float *o)
{
	if (!g) return 0;
	int n = 0;
	o[n++] = g->master.peak;
	o[n++] = g->master.rms;
	for (int k = 0; k < g->units; k++)
	{
		Unit &s = g->u[k];
		o[n++] = s.meter.peak;
		o[n++] = s.meter.rms;
		o[n++] = s.limit.now;
		o[n++] = float(s.load.load());
	}
	for (int k = 0; k < BANDS; k++) o[n++] = g->bank.out[k];
	return n;
}

API void fh_rec_start()
{
	if (!g) return;
	std::lock_guard<std::mutex> l(g->recMx);
	g->rec.clear();
	g->recOn = true;
}

// 録るのを止めて、組の数を返す（中身は fh_rec_take で）
API int fh_rec_stop()
{
	if (!g) return 0;
	std::lock_guard<std::mutex> l(g->recMx);
	g->recOn = false;
	return int(g->rec.size() / 2);
}

API int fh_rec_take(int16_t *o, int pairs)
{
	if (!g) return 0;
	std::lock_guard<std::mutex> l(g->recMx);
	const size_t n = std::min(size_t(std::max(pairs, 0)) * 2, g->rec.size());
	memcpy(o, g->rec.data(), n * 2);
	g->rec.clear();
	g->rec.shrink_to_fit();
	return int(n / 2);
}

API int fh_stats(char *o, int cap)
{
	if (!g) return 0;
	Host &h = *g;
	int64_t late = 0;
	for (int k = 1; k < h.units; k++) late += h.u[k].missing;
	const int64_t sl = h.slackMin;
	return snprintf(o, size_t(cap),
		"{\"audio\":%d,\"rate\":%d,\"period\":%d,\"latency_ms\":%.1f,\"underruns\":%lld,\"under_pairs\":%lld,\"seat_late\":%lld,"
		"\"slack_ms\":%.2f,\"extra_ms\":%.1f,\"extra_peak_ms\":%.1f,\"midi_late\":%llu,\"midi_in\":%llu,\"made_s\":%.2f}",
		h.audio, h.info.mixRate, h.info.periodFrames, double(h.u[0].end - h.Heard()) * 1000 / RATE, (long long)h.underruns.load(),
		(long long)h.underPairs.load(), (long long)late, sl == INT64_MAX ? 0 : double(sl) * 1000 / RATE,
		double(h.extra) * 1000 / RATE, double(h.extraPeak) * 1000 / RATE, (unsigned long long)h.u[0].midiLost.load(),
		(unsigned long long)h.u[0].midiInBytes.load(), double(h.u[0].end) / RATE);
}

API void fh_stats_reset()
{
	if (!g) return;
	g->underruns = 0;
	g->underPairs = 0;
	g->slackMin = INT64_MAX;
	g->extraPeak = g->extra.load();
	for (int k = 0; k < g->units; k++)
	{
		g->u[k].midiLost = 0;
		std::lock_guard<std::mutex> l(g->u[k].amx);
		g->u[k].missing = 0;
	}
}

// 仮想機とホストからの知らせ（誤りなど）を 1 行取る
API int fh_message(char *o, int cap)
{
	if (!g) return 0;
	std::lock_guard<std::mutex> l(g->ansMx);
	if (g->answers.empty()) return 0;
	const int n = snprintf(o, size_t(cap), "%s", g->answers.front().c_str());
	g->answers.pop_front();
	return n;
}
