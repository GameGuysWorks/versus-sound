// fc85_wasapi.cpp : fc85 の音を WASAPI の共有モードで直に出す（fc85_wasapi.h）。Windows だけ。
// UZDoom（GPLv3+）に組み込むコード。

#include "fc85_wasapi.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

namespace fc85w
{
namespace
{
constexpr int RATE = 48000;

template <class T> void Rel(T *&p)
{
	if (p)
	{
		p->Release();
		p = nullptr;
	}
}

int64_t NowNs()
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

class Output
{
public:
	bool smallest = false;
	int fillFrames = 0;
	PullFn pull = nullptr;
	void *user = nullptr;
	Info info;
	std::thread th;
	std::atomic<bool> quit{ false };
	std::atomic<float> volume{ 1.f };
	std::atomic<int64_t> playedPairs{ 0 }, playedAt{ 0 };

	std::mutex omx;
	std::condition_variable ocv;
	int state = 0; // 0 開いている途中、1 鳴っている、-1 開けない
	std::string err;

	void Thread();
};

void Output::Thread()
{
	const bool coinit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
	IMMDeviceEnumerator *en = nullptr;
	IMMDevice *dev = nullptr;
	IAudioClient *ac = nullptr;
	IAudioClient3 *ac3 = nullptr;
	IAudioRenderClient *rc = nullptr;
	IAudioClock *clk = nullptr;
	WAVEFORMATEX *mix = nullptr;
	HANDLE ev = nullptr;
	HANDLE task = nullptr;
	bool started = false;

	auto opened = [&](int s, const char *what, HRESULT hr) {
		std::lock_guard<std::mutex> l(omx);
		if (s < 0)
		{
			char b[160];
			snprintf(b, sizeof b, "%s（HRESULT 0x%08lx）", what, (unsigned long)hr);
			err = b;
		}
		state = s;
		ocv.notify_all();
	};

	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
		(void **)&en);
	if (FAILED(hr)) { opened(-1, "MMDeviceEnumerator を作れない", hr); goto done; }
	hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
	if (FAILED(hr)) { opened(-1, "既定の出力の装置がない", hr); goto done; }
	hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&ac);
	if (FAILED(hr)) { opened(-1, "IAudioClient を作れない", hr); goto done; }
	hr = ac->GetMixFormat(&mix);
	if (FAILED(hr)) { opened(-1, "GetMixFormat", hr); goto done; }
	{
		info.mixRate = int(mix->nSamplesPerSec);
		const bool isFloat = mix->wBitsPerSample == 32 &&
			(mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
				(mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
					reinterpret_cast<WAVEFORMATEXTENSIBLE *>(mix)->SubFormat.Data1 == 3)); // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
		const bool useMix = isFloat && mix->nSamplesPerSec == RATE && mix->nChannels >= 2;
		const int channels = useMix ? mix->nChannels : 2;

		bool init = false;
		// 1. 装置の混ぜる形が 48 kHz の float なら、IAudioClient3 で最小の周期を頼む
		if (smallest && useMix && SUCCEEDED(ac->QueryInterface(__uuidof(IAudioClient3), (void **)&ac3)))
		{
			UINT32 def = 0, fund = 0, mn = 0, mx = 0;
			if (SUCCEEDED(ac3->GetSharedModeEnginePeriod(mix, &def, &fund, &mn, &mx)) &&
				SUCCEEDED(ac3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, mn, mix, nullptr)))
			{
				info.periodFrames = int(mn);
				info.lowLatency = true;
				init = true;
			}
			else
			{
				// 初期化に失敗した口は使い回さず、作り直す
				Rel(ac3);
				Rel(ac);
				hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&ac);
				if (FAILED(hr)) { opened(-1, "IAudioClient を作り直せない", hr); goto done; }
			}
		}
		// 2. 既定の周期。48 kHz の float でなければ、48 kHz の s16 ステレオを Windows に変えさせる
		if (!init)
		{
			WAVEFORMATEX s16{};
			s16.wFormatTag = WAVE_FORMAT_PCM;
			s16.nChannels = 2;
			s16.nSamplesPerSec = RATE;
			s16.wBitsPerSample = 16;
			s16.nBlockAlign = 4;
			s16.nAvgBytesPerSec = RATE * 4;
			DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
			if (!useMix) flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
			hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, useMix ? mix : &s16, nullptr);
			if (FAILED(hr)) { opened(-1, "IAudioClient::Initialize", hr); goto done; }
			info.convert = !useMix;
			REFERENCE_TIME defP = 0, minP = 0;
			if (SUCCEEDED(ac->GetDevicePeriod(&defP, &minP))) info.periodFrames = int(defP * RATE / 10000000);
		}

		UINT32 bufFrames = 0;
		ac->GetBufferSize(&bufFrames);
		info.bufferFrames = int(bufFrames);
		REFERENCE_TIME lat = 0;
		if (SUCCEEDED(ac->GetStreamLatency(&lat))) info.streamLatencyMs = lat / 10000.0;

		ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		hr = ac->SetEventHandle(ev);
		if (FAILED(hr)) { opened(-1, "SetEventHandle", hr); goto done; }
		hr = ac->GetService(__uuidof(IAudioRenderClient), (void **)&rc);
		if (FAILED(hr)) { opened(-1, "IAudioRenderClient", hr); goto done; }
		hr = ac->GetService(__uuidof(IAudioClock), (void **)&clk);
		if (FAILED(hr)) { opened(-1, "IAudioClock", hr); goto done; }
		UINT64 freq = 0;
		clk->GetFrequency(&freq);

		std::vector<int16_t> s(size_t(bufFrames) * 2);
		auto fill = [&](UINT32 n) {
			BYTE *data = nullptr;
			if (FAILED(rc->GetBuffer(n, &data))) return;
			pull(s.data(), n, user);
			const float v = volume;
			if (useMix)
			{
				float *f = reinterpret_cast<float *>(data);
				for (UINT32 i = 0; i < n; i++)
				{
					f[i * channels] = s[i * 2] * (v / 32768.f);
					f[i * channels + 1] = s[i * 2 + 1] * (v / 32768.f);
					for (int c = 2; c < channels; c++) f[i * channels + c] = 0;
				}
			}
			else
			{
				int16_t *d = reinterpret_cast<int16_t *>(data);
				for (UINT32 i = 0; i < n * 2; i++) d[i] = int16_t(s[i] * v);
			}
			rc->ReleaseBuffer(n, 0);
		};

		const UINT32 cap = fillFrames > 0 ? std::min<UINT32>(bufFrames, UINT32(fillFrames)) : bufFrames;
		fill(cap); // 頭を埋める（溜まりが空なら無音）
		hr = ac->Start();
		if (FAILED(hr)) { opened(-1, "IAudioClient::Start", hr); goto done; }
		started = true;
		opened(1, "", S_OK);

		DWORD taskIndex = 0;
		task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
		while (!quit)
		{
			WaitForSingleObject(ev, 200);
			UINT32 pad = 0;
			if (FAILED(ac->GetCurrentPadding(&pad))) break; // 装置が抜かれたなど
			if (cap > pad) fill(cap - pad);
			UINT64 pos = 0, qpc = 0;
			if (freq && SUCCEEDED(clk->GetPosition(&pos, &qpc)))
			{
				playedPairs = int64_t(double(pos) * RATE / double(freq));
				playedAt = NowNs();
			}
		}
	}

done:
	if (task) AvRevertMmThreadCharacteristics(task);
	if (started) ac->Stop();
	Rel(clk);
	Rel(rc);
	Rel(ac3);
	Rel(ac);
	Rel(dev);
	Rel(en);
	if (mix) CoTaskMemFree(mix);
	if (ev) CloseHandle(ev);
	if (coinit) CoUninitialize();
}

Output *Open(bool smallest, int fillFrames, PullFn pull, void *user, Info *info, std::string *err)
{
	auto *o = new Output;
	o->smallest = smallest;
	o->fillFrames = fillFrames;
	o->pull = pull;
	o->user = user;
	o->th = std::thread([o] { o->Thread(); });
	std::unique_lock<std::mutex> l(o->omx);
	o->ocv.wait(l, [o] { return o->state != 0; });
	if (o->state < 0)
	{
		if (err) *err = o->err;
		l.unlock();
		o->th.join();
		delete o;
		return nullptr;
	}
	if (info) *info = o->info;
	return o;
}

bool Played(Output *o, int64_t *pairs, int64_t *atNs)
{
	if (!o) return false;
	int64_t at = o->playedAt;
	if (!at) return false;
	*pairs = o->playedPairs;
	*atNs = at;
	return true;
}

void SetVolume(Output *o, float v)
{
	if (o) o->volume = v;
}

void Close(Output *o)
{
	if (!o) return;
	o->quit = true;
	if (o->th.joinable()) o->th.join();
	delete o;
}

void *BoostThread(int mmcss, bool noThrottle, int *ok)
{
	int r = 0;
	HANDLE task = nullptr;
	if (mmcss > 0)
	{
		DWORD index = 0;
		task = AvSetMmThreadCharacteristicsW(mmcss == 1 ? L"Games" : L"Pro Audio", &index);
		if (task) r |= 1;
	}
	if (noThrottle)
	{
		// UZDoom は _WIN32_WINNT=0x0600 で組むので SetThreadInformation の宣言が見えない。名前で引き、形は
		// THREAD_POWER_THROTTLING_STATE（Windows 10 1709 から）と同じものを置く
		struct ThrottleState
		{
			ULONG Version, ControlMask, StateMask;
		};
		using SetFn = BOOL(WINAPI *)(HANDLE, THREAD_INFORMATION_CLASS, LPVOID, DWORD);
		auto set = reinterpret_cast<SetFn>(
			reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation")));
		ThrottleState s{ 1, 0x1, 0 }; // 速さの絞り（EXECUTION_SPEED）を、かけない側に決める
		if (set && set(GetCurrentThread(), ThreadPowerThrottling, &s, sizeof s)) r |= 2;
	}
	if (ok) *ok = r;
	return task;
}

void UnboostThread(void *h)
{
	if (h) AvRevertMmThreadCharacteristics(HANDLE(h));
}
} // namespace fc85w

#else // _WIN32 でないとき：直に出す道はない

namespace fc85w
{
class Output {};
Output *Open(bool, int, PullFn, void *, Info *, std::string *err)
{
	if (err) *err = "WASAPI は Windows だけ";
	return nullptr;
}
bool Played(Output *, int64_t *, int64_t *) { return false; }
void SetVolume(Output *, float) {}
void Close(Output *) {}
void *BoostThread(int, bool, int *ok)
{
	if (ok) *ok = 0;
	return nullptr;
}
void UnboostThread(void *) {}
}

#endif
