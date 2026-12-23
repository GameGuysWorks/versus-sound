// fc85_bendmix.h : 仮想機 1 台のベンド点の設定を、重ねて持つ（DR-030。docs/impl/uzdoom-stage.md §10「叩くベンド」）。
//
// 今までのベンドの命令（崩れの段、ベンドの型、台本の seat 席 bend …）は、下地としてそのまま受ける。その上に、名前の付いた
// 層（卓のボタンを押している間だけの線、つまみで選んだ線、音程の上げ下げなど）を重ね、層がなくなれば下地の今の値に戻る。
// 層の後ろで下地の型が動いていても、押している線は押したまま、離すと型の今の値になる。
//
// 命令の列（層の中身。| で区切る）：
//   fc85 のベンドの命令     char・docbus・vdata・rgb・acrtcbus・dac・adpcm・docca・csync・fifo・amix はピンごとに重ねる。
//                           clock・sig・fb・vmix・vco は、いちばん上（prio の大きい）の層の値
//   pitch 段                音程を 段 オクターブ動かす（DOC と MSM5205 のクロックに掛ける。−1 で 1 オクターブ下。20 ms で滑る）
//   pitch lfo 深さ 周期     音程を正弦で揺らす（深さはオクターブ、周期は F8 の数。24 で 1 拍）
//   pitch stop 拍           押している間、拍 の長さで止まるまで落ち、離すとその 1/4 で戻る（テープを止める）
//   video Hz                映像のクロックをずらす（色副搬送波は元の値の外の発振器にする。白黒にならない）
//   video lfo Hz 周期       映像のクロックを正弦で揺らす
//   {甲/乙/丙/…}            席ごとの値（部品のばらつき）
//
// gate（F8 の数）を付けた層は、その刻みの前の半分だけ入る（押した所からは待たずに入る）。tail を付けた層は、離した後
// その長さだけ、16 分の刻みで細りながら入り切りする（余韻）。
//
// 層の定義と入れ切りはどのスレッドからでも（mx）。Base・Step・Reset は仮想機のスレッドだけ。
#pragma once
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace fc85b
{
using Clock = std::chrono::steady_clock;

struct Op
{
	enum Kind { PIN, SCALAR, PITCH, PITCH_LFO, PITCH_STOP, VIDEO, VIDEO_LFO } kind = SCALAR;
	std::string key, pin, val;
	double a = 0, b = 0;
	double cur = 0; // 滑らせた今の値（PITCH・LFO の深さ・VIDEO）、PITCH_STOP は回る速さ（1〜0）
};

inline std::string Trim(const std::string &s)
{
	const size_t a = s.find_first_not_of(" \t"), z = s.find_last_not_of(" \t");
	return a == std::string::npos ? std::string() : s.substr(a, z - a + 1);
}

inline std::string Lower(std::string s)
{
	for (auto &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

inline std::vector<std::string> Split(const std::string &s, const char *seps)
{
	std::vector<std::string> v;
	size_t p = 0;
	while (p < s.size())
	{
		const size_t a = s.find_first_not_of(seps, p);
		if (a == std::string::npos) break;
		const size_t z = s.find_first_of(seps, a);
		v.push_back(s.substr(a, z == std::string::npos ? std::string::npos : z - a));
		if (z == std::string::npos) break;
		p = z;
	}
	return v;
}

// 命令の {甲/乙/…} を席のものに（足りない席は最後のもの）
inline std::string SeatPart(std::string c, int seat)
{
	for (;;)
	{
		const size_t a = c.find('{'), z = c.find('}');
		if (a == std::string::npos || z == std::string::npos || z < a) return c;
		const auto v = Split(c.substr(a + 1, z - a - 1), "/");
		c = c.substr(0, a) + (v.empty() ? "" : Trim(v[std::min<size_t>(size_t(seat), v.size() - 1)])) + c.substr(z + 1);
	}
}

// ピンごとに重ねる命令か（key は 1 語。fifo は名前まで）
inline bool PinHead(const std::string &h)
{
	static const char *heads[] = { "char", "docbus", "vdata", "rgb", "acrtcbus", "dac", "adpcm", "docca", "csync", "amix", "fifo" };
	for (auto *k : heads)
		if (h == k) return true;
	return false;
}

class BendMix
{
public:
	using Pins = std::map<std::string, std::string>;

	int seat = 0;

	struct Stats
	{
		uint64_t taps = 0;       // 押した層の数
		double sumMs = 0, maxMs = 0; // 押してから仮想機に当てるまで
		uint64_t sends = 0;      // 仮想機に送った命令
	};

	// ---- 層（どのスレッドからでも）

	// 層を決める（同じ名前があれば中身を替える）。cmds が空なら外す。on は 1 入れる、0 切る、−1 今のまま。読めなければ false
	bool Define(const std::string &name, double prio, const std::string &cmds, double gate, double tail, int on)
	{
		std::vector<Op> ops;
		bool ok = true;
		for (auto &part : Split(cmds, "|")) ok = Parse(SeatPart(Trim(part), seat), ops) && ok;
		std::lock_guard<std::mutex> l(mx);
		dirty = true;
		size_t k = 0;
		while (k < lanes.size() && lanes[k].name != name) k++;
		if (k == lanes.size())
		{
			if (ops.empty()) return ok;
			lanes.push_back({});
			lanes[k].name = name;
			lanes[k].on = on > 0;
		}
		Lane &n = lanes[k];
		n.gone = ops.empty();
		if (!n.gone)
		{
			// 滑っている途中の値は、同じ種類の項に引き継ぐ
			for (auto &o : ops)
				for (auto &p : n.ops)
					if (p.kind == o.kind) o.cur = p.cur;
			for (auto &o : ops)
				if (o.kind == Op::PITCH_STOP && n.ops.empty()) o.cur = 1;
			n.ops = std::move(ops);
		}
		n.prio = prio;
		n.gate = gate;
		n.tail = tail;
		if (on >= 0) Switch(n, on > 0 && !n.gone);
		if (n.gone) n.on = false;
		return ok;
	}

	// 層を入れる・切る（卓のボタン）。押した層は少なくとも MIN_S は入る（短い一打も画に出る）
	void On(const std::string &name, bool on)
	{
		std::lock_guard<std::mutex> l(mx);
		for (auto &n : lanes)
			if (n.name == name) Switch(n, on);
		dirty = true;
	}

	// 層をみな切る（全部を戻す）
	void AllOff()
	{
		std::lock_guard<std::mutex> l(mx);
		for (auto &n : lanes)
		{
			Switch(n, false);
			n.tailLeft = 0;
			n.minLeft = 0;
		}
		dirty = true;
	}

	bool IsOn(const std::string &name)
	{
		std::lock_guard<std::mutex> l(mx);
		for (auto &n : lanes)
			if (n.name == name) return n.on;
		return false;
	}

	std::string Describe()
	{
		std::lock_guard<std::mutex> l(mx);
		std::string s;
		for (auto &n : lanes)
			if (n.on || n.live) s += (s.empty() ? "" : "、") + n.name + (n.live ? "" : "（刻みの外）");
		return s;
	}

	Stats Take()
	{
		std::lock_guard<std::mutex> l(mx);
		Stats s = stats;
		stats = Stats();
		return s;
	}

	// ---- 仮想機のスレッドだけ

	// 仮想機が替わった・電源を入れ直した：下地は工場出荷から、層は今のまま当て直す
	void Reset()
	{
		std::lock_guard<std::mutex> l(mx);
		basePins.clear();
		baseScal.clear();
		baseBend = false;
		sent.clear();
		sentBend = false;
		dirty = true;
		for (auto &n : lanes) n.wall = Clock::now(); // 起きる前に入れた層の、当てるまでの時間を数えない
	}

	// 下地の命令。知らない命令はそのまま送る（send）
	template <class F> void Base(const std::string &line, F send)
	{
		std::lock_guard<std::mutex> l(mx);
		dirty = true;
		const auto w = Split(line, " \t");
		if (w.empty()) return;
		const std::string h = Lower(w[0]);
		if (h == "mode")
		{
			const std::string m = w.size() > 1 ? Lower(w[1]) : "";
			baseBend = m == "bend" ? true : m == "toggle" ? !baseBend : false;
			return;
		}
		if (h == "factory")
		{
			basePins.clear();
			baseScal.clear();
			send("factory");
			stats.sends++;
			sent.clear();
			return;
		}
		std::vector<Op> ops;
		if (!Parse(line, ops))
		{
			send(line); // dram・sync など（と誤り。答えは仮想機から）
			stats.sends++;
			return;
		}
		for (auto &o : ops)
		{
			if (o.kind == Op::PIN)
			{
				if (o.pin == "normal") basePins[o.key].clear();
				else basePins[o.key][o.pin] = o.val;
			}
			else if (o.val == "off" || o.val == "both") baseScal.erase(o.key);
			else baseScal[o.key] = o.val;
		}
	}

	// 区切りごとに：層の今を決めて、替わった線だけを送る。tick は今の F8 の番号（クロックがなければ時間からの数）、sec は前の
	// Step からの秒
	template <class F> void Step(double tick, double sec, F send)
	{
		std::lock_guard<std::mutex> l(mx);
		if (!dirty && !moving) return;
		dirty = moving = false;
		const auto now = Clock::now();

		double pitch = 0, video = 0; // オクターブ、Hz
		bool any = false;
		std::vector<std::pair<double, Lane *>> order;
		const double glide = 1 - std::exp(-sec / 0.020);
		for (auto &n : lanes)
		{
			if (n.fresh)
			{
				// 押した：当てるまでの時間を数える
				n.fresh = false;
				n.t0 = tick;
				n.minLeft = MIN_S;
				const double d = std::chrono::duration<double, std::milli>(now - n.wall).count();
				stats.taps++;
				stats.sumMs += d;
				stats.maxMs = std::max(stats.maxMs, d);
			}
			bool held = n.on;
			if (n.minLeft > 0)
			{
				n.minLeft -= sec;
				held = true;
				moving = true;
			}
			if (n.wasHeld && !held && n.tail > 0)
			{
				n.tailFrom = tick;
				n.tailLeft = n.tail;
			}
			n.wasHeld = held;
			bool live = held;
			if (held && n.gate > 0)
			{
				moving = true;
				const double c = tick / n.gate, ph = c - std::floor(c);
				live = ph < 0.5 || tick - n.t0 < n.gate / 2;
			}
			else if (!held && n.tailLeft > 0)
			{
				moving = true;
				const double u = (tick - n.tailFrom) / n.tail; // 0〜1
				if (u >= 1 || u < 0) n.tailLeft = 0;
				else
				{
					const double g = n.gate > 0 ? n.gate : 6, c = tick / g;
					live = c - std::floor(c) < 0.6 * (1 - u);
				}
			}
			n.live = live;
			bool wires = false;
			for (auto &o : n.ops)
			{
				switch (o.kind)
				{
				case Op::PIN:
				case Op::SCALAR:
					wires = true;
					break;
				case Op::PITCH_STOP:
				{
					const double beats = std::max(o.a, 0.05) * 24;
					const double dt = lastTick >= 0 ? std::clamp(tick - lastTick, 0.0, 24.0) : 0;
					o.cur += live ? -dt / beats : dt / (beats / 4);
					o.cur = std::clamp(o.cur, 0.0, 1.0);
					if (o.cur < 1)
					{
						pitch += std::log2(std::max(o.cur, 0.012));
						any = moving = true;
					}
					break;
				}
				default:
				{
					const double want = live ? o.a : 0;
					o.cur += (want - o.cur) * glide;
					const double eps = o.kind == Op::VIDEO || o.kind == Op::VIDEO_LFO ? 200 : 0.002;
					if (std::fabs(o.cur - want) < eps) o.cur = want;
					else moving = true;
					if (o.cur == 0) break;
					any = true;
					double v = o.cur;
					if (o.kind == Op::PITCH_LFO || o.kind == Op::VIDEO_LFO)
					{
						moving = true;
						v *= std::sin(2 * 3.14159265358979323846 * tick / std::max(o.b, 0.5));
					}
					(o.kind == Op::PITCH || o.kind == Op::PITCH_LFO ? pitch : video) += v;
				}
				}
			}
			if (wires && live)
			{
				any = true;
				order.push_back({ n.prio, &n });
			}
		}
		lastTick = tick;
		// 外した層は、滑り終えたら捨てる
		lanes.erase(std::remove_if(lanes.begin(), lanes.end(), [](const Lane &n) {
			if (!n.gone || n.tailLeft > 0 || n.minLeft > 0) return false;
			for (auto &o : n.ops)
				if (o.kind == Op::PITCH_STOP ? o.cur < 1 : o.cur != 0) return false;
			return true;
		}), lanes.end());
		std::stable_sort(order.begin(), order.end(), [](auto &a, auto &b) { return a.first < b.first; });

		// 下地に層を重ねる
		std::map<std::string, Pins> pins;
		std::map<std::string, std::string> scal;
		if (baseBend)
		{
			pins = basePins;
			scal = baseScal;
		}
		for (auto &e : order)
			for (auto &o : e.second->ops)
			{
				if (o.kind == Op::PIN)
				{
					if (o.pin == "normal") pins[o.key].clear();
					else pins[o.key][o.pin] = o.val;
				}
				else if (o.kind == Op::SCALAR)
				{
					if (o.val == "off" || o.val == "both") scal.erase(o.key);
					else scal[o.key] = o.val;
				}
			}
		if (pitch != 0)
		{
			const double k = std::exp2(std::clamp(pitch, -7.0, 2.0));
			Scale(scal, "clock doc", 8e6, k);
			Scale(scal, "clock adpcm", 384000, k);
		}
		if (video != 0)
		{
			auto it = scal.find("clock video");
			const double hz = (it != scal.end() ? std::atof(it->second.c_str()) : 21477270.0) + video;
			scal["clock video"] = Num(std::clamp(hz, 1e6, 60e6));
			if (!scal.count("clock sc")) scal["clock sc"] = "3579545";
		}

		// 送る形にして、前に送ったものと比べる
		std::map<std::string, std::string> want;
		for (auto &p : pins)
		{
			if (p.second.empty()) continue;
			want[p.first] = PinLine(p.first, p.second);
		}
		for (auto &s : scal) want[s.first] = s.first + " " + s.second;
		const bool bend = baseBend || any;
		for (auto it = sent.begin(); it != sent.end();)
		{
			if (want.count(it->first)) { ++it; continue; }
			send(Neutral(it->first));
			stats.sends++;
			it = sent.erase(it);
		}
		for (auto &w : want)
		{
			auto it = sent.find(w.first);
			if (it != sent.end() && (it->second == w.second || Near(w.first, it->second, w.second))) continue;
			send(w.second);
			stats.sends++;
			sent[w.first] = w.second;
		}
		if (bend != sentBend)
		{
			send(bend ? "mode bend" : "mode normal");
			stats.sends++;
			sentBend = bend;
		}
	}

private:
	static constexpr double MIN_S = 0.040; // 押した層がいちばん短く入っている時間（映像の約 2 コマ）

	struct Lane
	{
		std::string name;
		double prio = 0, gate = 0, tail = 0;
		std::vector<Op> ops;
		bool on = false, fresh = false, wasHeld = false, live = false, gone = false;
		double t0 = 0, tailFrom = 0, tailLeft = 0, minLeft = 0;
		Clock::time_point wall{};
	};

	std::mutex mx;
	std::vector<Lane> lanes;
	std::map<std::string, Pins> basePins;
	std::map<std::string, std::string> baseScal, sent;
	bool baseBend = false, sentBend = false;
	bool dirty = false, moving = false;
	double lastTick = -1;
	Stats stats;

	static void Switch(Lane &n, bool on)
	{
		if (on == n.on) return;
		n.on = on;
		if (!on) return; // 当てる前に離した一打も fresh のまま残り、MIN_S だけ入る
		n.fresh = true;
		n.tailLeft = 0;
		n.wall = Clock::now();
	}

	static std::string Num(double v)
	{
		char b[32];
		snprintf(b, sizeof b, "%.0f", v);
		return b;
	}

	static void Scale(std::map<std::string, std::string> &scal, const char *key, double def, double k)
	{
		auto it = scal.find(key);
		scal[key] = Num(std::max(1000.0, (it != scal.end() ? std::atof(it->second.c_str()) : def) * k));
	}

	// 滑っている途中の、聞こえない・見えない差（音程は 0.3 セント、映像は 300 Hz）は送らない
	static bool Near(const std::string &key, const std::string &a, const std::string &b)
	{
		if (key != "clock doc" && key != "clock adpcm" && key != "clock video") return false;
		const double x = std::atof(a.c_str() + key.size()), y = std::atof(b.c_str() + key.size());
		return key == "clock video" ? std::fabs(x - y) < 300 : std::fabs(x - y) < x * 0.0002;
	}

	static std::string PinLine(const std::string &key, const Pins &p)
	{
		std::string s = key;
		if (key == "amix")
		{
			for (auto *c : { "r", "g", "b" })
			{
				auto it = p.find(c);
				s += std::string(c[0] == 'r' ? " " : ",") + c + "=" + (it != p.end() ? it->second : "0");
			}
			return s;
		}
		const bool sp = key == "csync" || key.compare(0, 5, "fifo ") == 0;
		s += key.compare(0, 5, "fifo ") == 0 ? " open" : " normal";
		for (auto &e : p) s += (sp ? " " : ",") + e.first + "=" + e.second;
		return s;
	}

	static std::string Neutral(const std::string &key)
	{
		if (key == "sig") return "sig both";
		if (key == "amix") return "amix off";
		if (key.compare(0, 5, "fifo ") == 0) return key + " open";
		if (PinHead(key)) return key + " normal";
		return key + " off";
	}

	// 1 つの命令を項に分ける。知らない命令は false
	static bool Parse(const std::string &line, std::vector<Op> &ops)
	{
		const auto w = Split(line, " \t");
		if (w.empty()) return true;
		const std::string h = Lower(w[0]);
		if (h == "pitch" || h == "video")
		{
			Op o;
			const std::string k = w.size() > 1 ? Lower(w[1]) : "";
			size_t at = 1;
			o.kind = h == "pitch" ? Op::PITCH : Op::VIDEO;
			if (k == "lfo") { o.kind = h == "pitch" ? Op::PITCH_LFO : Op::VIDEO_LFO; at = 2; }
			else if (k == "stop" && h == "pitch") { o.kind = Op::PITCH_STOP; at = 2; }
			if (w.size() <= at) return false;
			o.a = std::atof(w[at].c_str());
			o.b = w.size() > at + 1 ? std::atof(w[at + 1].c_str()) : 24;
			ops.push_back(o);
			return true;
		}
		if (PinHead(h))
		{
			std::string key = h;
			size_t at = 1;
			if (h == "fifo")
			{
				if (w.size() < 2) return false;
				key += " " + Lower(w[1]);
				at = 2;
			}
			for (size_t i = at; i < w.size(); i++)
				for (auto &it : Split(w[i], ","))
				{
					Op o;
					o.kind = Op::PIN;
					o.key = key;
					const size_t eq = it.find('=');
					if (eq == std::string::npos)
					{
						const std::string z = Lower(it);
						if (z != "normal" && z != "open" && z != "off") return false;
						o.pin = "normal";
					}
					else
					{
						o.pin = it.substr(0, eq);
						o.val = it.substr(eq + 1);
						if (h == "csync" || h == "fifo" || h == "amix") o.pin = Lower(o.pin);
						if ((h == "csync" && Lower(o.val) == "normal") || (h == "fifo" && Lower(o.val) == "open")) return false;
					}
					ops.push_back(o);
				}
			return true;
		}
		std::string key = h;
		size_t at = 1;
		if (h == "clock" || h == "vco")
		{
			if (w.size() < 3) return false;
			key += " " + Lower(w[1]);
			at = 2;
		}
		else if (h != "sig" && h != "fb" && h != "vmix") return false;
		Op o;
		o.kind = Op::SCALAR;
		o.key = key;
		for (size_t i = at; i < w.size(); i++) o.val += (i > at ? " " : "") + w[i];
		if (Lower(o.val) == "off" || Lower(o.val) == "both") o.val = Lower(o.val);
		if (o.val.empty()) return false;
		ops.push_back(o);
		return true;
	}
};
} // namespace fc85b
