// fc85_wasapi.h : fc85 の音を、UZDoom の音の流し（OpenAL）を通さずに Windows の WASAPI の共有モードで直に出す
// （ingame-emulation の試し。docs/impl/uzdoom-trial.md）。
// 音のスレッドを自分で持ち、装置が求めるたびに pull で 48 kHz の s16 ステレオの組を取る。
// windows.h を UZDoom の名前とぶつけないように、UZDoom の頭のファイルを読まない別の翻訳単位にする。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace fc85w
{
using PullFn = void (*)(int16_t *out, size_t pairs, void *user);

struct Info
{
	int mixRate = 0;             // 装置の混ぜる速さ（Hz）
	int periodFrames = 0;        // 装置が 1 回に求める長さ（装置のフレーム）
	int bufferFrames = 0;        // 装置の側の溜まりの長さ
	double streamLatencyMs = 0;  // IAudioClient::GetStreamLatency
	bool lowLatency = false;     // IAudioClient3 で小さい周期にした
	bool convert = false;        // 48 kHz の s16 から Windows に変えさせている
};

class Output;

// smallest：true なら装置の最小の周期（IAudioClient3。使えなければ既定の周期）。false なら既定の周期。
// fillFrames：装置の側の溜まりを、この長さ（装置のフレーム）までしか埋めない。0 なら装置の溜まりをすべて埋める
Output *Open(bool smallest, int fillFrames, PullFn pull, void *user, Info *info, std::string *err);
// 鳴った組の数（48 kHz に直したもの）と、それを読んだ時刻（steady_clock の ns）
bool Played(Output *o, int64_t *pairs, int64_t *atNs);
void SetVolume(Output *o, float v);
void Close(Output *o);

// 呼んだスレッドの扱いを変える（仮想機のスレッド用。Windows の口はこの翻訳単位にまとめる）。
// mmcss：1 なら MMCSS の "Games"、2 なら "Pro Audio" の仕事に入れて優先度を上げる。0 なら入れない。
// noThrottle：Windows の省電力の絞り（EcoQoS。バックグラウンドの窓などで、速さを落とされうる）からこのスレッドを外す。
// 戻り値は UnboostThread に渡す。入れられたかどうかは *ok（ビット 1 が MMCSS、ビット 2 が絞りを外した）
void *BoostThread(int mmcss, bool noThrottle, int *ok);
void UnboostThread(void *h);
}
