// Offline unit test for the exact MusicAnalyzer.cpp shipped in the DLL.
// Compile with -DVE_STANDALONE_ANALYZER; no CommonLibSSE / SKSE / vcpkg needed.
#include "MusicAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using VE::MusicAnalyzer;
using VE::MusicCue;
using VE::MusicSectionType;
using VE::MusicSegment;

namespace
{
	constexpr float kPi = 3.14159265358979323846f;
	int g_failures = 0;

	void Check(bool a_ok, const char* a_what)
	{
		if (!a_ok) {
			std::printf("  FAIL: %s\n", a_what);
			++g_failures;
		}
	}

	void CheckNear(float a_actual, float a_expected, float a_tol, const char* a_what)
	{
		const bool ok = std::abs(a_actual - a_expected) <= a_tol;
		std::printf("  %s: actual=%.2f expected=%.2f +/-%.2f\n",
			ok ? "ok  " : "FAIL", a_actual, a_expected, a_tol);
		if (!ok) {
			++g_failures;
		}
	}

	void PrintCue(const MusicCue& a_cue)
	{
		std::printf("  detected=%d duration=%.2f bpm=%.1f introEnd=%.2f "
		             "verse=%.2f chorus=%.2f interlude=%.2f outro=%.2f conf=%.2f\n",
			a_cue.detected, a_cue.duration, a_cue.bpm, a_cue.introEnd,
			a_cue.verseStart, a_cue.chorusStart, a_cue.interludeStart,
			a_cue.outroStart, a_cue.confidence);
		for (const auto& s : a_cue.sections) {
			std::printf("    [%6.2f - %6.2f] %-9s score=%.2f v=%.2f e=%.2f\n",
				s.start, s.end, VE::MusicSectionName(s.type), s.score, s.vocal, s.energy);
		}
	}

	struct Rng
	{
		std::uint32_t s{ 12345 };
		float Next()
		{
			s = s * 1664525u + 1013904223u;
			return (static_cast<float>(s) / 4294967295.0f) * 2.0f - 1.0f;
		}
	};

	void AddTone(std::vector<float>& a_buf, float a_rate, float a_start, float a_len,
		float a_freq, float a_amp, float a_decay)
	{
		const std::size_t i0 = static_cast<std::size_t>(a_start * a_rate);
		const std::size_t n = static_cast<std::size_t>(a_len * a_rate);
		for (std::size_t i = 0; i < n && i0 + i < a_buf.size(); ++i) {
			const float t = static_cast<float>(i) / a_rate;
			a_buf[i0 + i] += a_amp * std::exp(-t * a_decay) *
				std::sin(2.0f * kPi * a_freq * t);
		}
	}

	void AddKick(std::vector<float>& a_buf, float a_rate, float a_t, float a_amp)
	{
		const std::size_t i0 = static_cast<std::size_t>(a_t * a_rate);
		const std::size_t n = static_cast<std::size_t>(0.25f * a_rate);
		for (std::size_t i = 0; i < n && i0 + i < a_buf.size(); ++i) {
			const float t = static_cast<float>(i) / a_rate;
			const float freq = 48.0f + 95.0f * std::exp(-t * 28.0f);
			a_buf[i0 + i] += a_amp * std::exp(-t * 14.0f) * std::sin(2.0f * kPi * freq * t);
		}
	}

	void AddNoiseHit(std::vector<float>& a_buf, float a_rate, float a_t,
		float a_len, float a_amp, float a_decay, Rng& a_rng)
	{
		const std::size_t i0 = static_cast<std::size_t>(a_t * a_rate);
		const std::size_t n = static_cast<std::size_t>(a_len * a_rate);
		for (std::size_t i = 0; i < n && i0 + i < a_buf.size(); ++i) {
			const float t = static_cast<float>(i) / a_rate;
			a_buf[i0 + i] += a_amp * std::exp(-t * a_decay) * a_rng.Next();
		}
	}

	// Render a section-based song with distinct audio signatures per state.
	std::vector<float> RenderSong(const std::vector<std::pair<MusicSectionType, float>>& a_layout,
		float a_bpm, float a_rate = 22050.0f)
	{
		float total = 0.0f;
		for (const auto& [type, dur] : a_layout) total += dur;
		std::vector<float> buf(static_cast<std::size_t>(total * a_rate), 0.0f);
		Rng rng;
		const float beat = 60.0f / a_bpm;
		float cursor = 0.0f;
		for (const auto& [type, dur] : a_layout) {
			const std::size_t b0 = static_cast<std::size_t>(cursor * a_rate);
			const std::size_t b1 = std::min(buf.size(),
				static_cast<std::size_t>((cursor + dur) * a_rate));
			for (int b = 0; ; ++b) {
				const float t0 = b * beat;
				if (t0 >= dur) break;
				const float p = t0 / std::max(0.1f, dur);
				const float fade = (type == MusicSectionType::kOutro)
					? std::pow(1.0f - p, 1.6f) : 1.0f;
				switch (type) {
				case MusicSectionType::kIntro: {
					// Quiet, rising instrumental build-up without lead vocal.
					const float amp = 0.02f + 0.05f * p;
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f,
						150.0f + 40.0f * p, amp, 3.5f);
					if (b % 2 == 0) AddKick(buf, a_rate, cursor + t0, 0.05f * (0.4f + p));
					break;
				}
				case MusicSectionType::kVerse: {
					AddKick(buf, a_rate, cursor + t0, 0.22f);
					if (b % 2 == 1) AddNoiseHit(buf, a_rate, cursor + t0, 0.16f, 0.10f, 22.0f, rng);
					AddTone(buf, a_rate, cursor + t0, beat * 0.85f, 392.0f, 0.12f, 4.0f);
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 110.0f, 0.10f, 3.0f);
					break;
				}
				case MusicSectionType::kChorus: {
					AddKick(buf, a_rate, cursor + t0, 0.48f);
					if (b % 2 == 1) AddNoiseHit(buf, a_rate, cursor + t0, 0.20f, 0.28f, 18.0f, rng);
					for (int s = 0; s < 4; ++s) {
						AddNoiseHit(buf, a_rate, cursor + t0 + s * beat * 0.25f,
							0.05f, 0.12f, 55.0f, rng);
					}
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 523.25f, 0.36f, 3.5f);
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 784.0f, 0.20f, 4.0f);
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 130.81f, 0.22f, 3.0f);
					break;
				}
				case MusicSectionType::kInterlude: {
					// Instrumental break: low loudness, no vocal-band lead.
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 165.0f, 0.045f, 3.0f);
					if (b % 4 == 0) AddNoiseHit(buf, a_rate, cursor + t0, 0.04f, 0.025f, 60.0f, rng);
					break;
				}
				case MusicSectionType::kOutro: {
					AddKick(buf, a_rate, cursor + t0, 0.28f * fade);
					if (b % 2 == 1) AddNoiseHit(buf, a_rate, cursor + t0, 0.16f, 0.14f * fade, 22.0f, rng);
					AddTone(buf, a_rate, cursor + t0, beat * 0.85f, 392.0f, 0.20f * fade, 4.0f);
					AddTone(buf, a_rate, cursor + t0, beat * 0.9f, 110.0f, 0.12f * fade, 3.0f);
					break;
				}
				}
			}
			// Soft fade at section borders (except transitions) to avoid clicks.
			for (std::size_t i = b0; i < b1 && i < buf.size(); ++i) {
				const float t = static_cast<float>(i - b0) / a_rate;
				const float env = std::min(std::min(1.0f, t / 0.015f),
					std::max(0.0f, dur - t) / 0.015f);
				buf[i] = std::tanh(buf[i] * 1.1f) * env;
			}
			cursor += dur;
		}
		return buf;
	}

	void TestFullStructure()
	{
		std::printf("[test] 7-section song @ 120 BPM\n");
		const std::vector<std::pair<MusicSectionType, float>> layout = {
			{ MusicSectionType::kIntro, 8.0f },
			{ MusicSectionType::kVerse, 8.0f },
			{ MusicSectionType::kChorus, 8.0f },
			{ MusicSectionType::kInterlude, 6.0f },
			{ MusicSectionType::kVerse, 8.0f },
			{ MusicSectionType::kChorus, 8.0f },
			{ MusicSectionType::kOutro, 6.0f },
		};
		const auto pcm = RenderSong(layout, 120.0f);
		const auto cue = MusicAnalyzer::AnalyzeChannels(pcm, {}, 22050.0f, "song_120.wav");
		PrintCue(cue);
		Check(cue.detected, "detected");
		CheckNear(cue.introEnd, 8.0f, 1.0f, "introEnd");
		CheckNear(cue.chorusStart, 16.0f, 1.2f, "chorusStart");
		CheckNear(cue.outroStart, 46.0f, 2.5f, "outroStart");
		Check(cue.Has(MusicSectionType::kIntro), "has Intro");
		Check(cue.Has(MusicSectionType::kVerse), "has Verse");
		Check(cue.Has(MusicSectionType::kChorus), "has Chorus");
		Check(cue.Has(MusicSectionType::kInterlude), "has Interlude");
		Check(cue.Has(MusicSectionType::kOutro), "has Outro");
		if (!cue.sections.empty()) {
			Check(cue.sections.front().type == MusicSectionType::kIntro, "starts with Intro");
			Check(cue.sections.back().type == MusicSectionType::kOutro, "ends with Outro");
		}
	}

	void TestOtherTempo()
	{
		std::printf("[test] 7-section song @ 100 BPM, 5s intro\n");
		const std::vector<std::pair<MusicSectionType, float>> layout = {
			{ MusicSectionType::kIntro, 5.0f },
			{ MusicSectionType::kVerse, 10.0f },
			{ MusicSectionType::kChorus, 10.0f },
			{ MusicSectionType::kInterlude, 6.0f },
			{ MusicSectionType::kVerse, 10.0f },
			{ MusicSectionType::kChorus, 10.0f },
			{ MusicSectionType::kOutro, 5.0f },
		};
		const auto pcm = RenderSong(layout, 100.0f);
		const auto cue = MusicAnalyzer::AnalyzeChannels(pcm, {}, 22050.0f, "song_100.wav");
		PrintCue(cue);
		Check(cue.detected, "detected");
		CheckNear(cue.introEnd, 5.0f, 1.0f, "introEnd");
		Check(cue.Has(MusicSectionType::kVerse) && cue.Has(MusicSectionType::kChorus) &&
			cue.Has(MusicSectionType::kInterlude) && cue.Has(MusicSectionType::kOutro),
			"all non-intro sections detected");
	}

	void TestSilence()
	{
		std::printf("[test] silence\n");
		const std::vector<float> pcm(22050 * 10, 0.0f);
		const auto cue = MusicAnalyzer::AnalyzeChannels(pcm, {}, 22050.0f, "silent.wav");
		Check(!cue.detected, "silent track rejected");
	}

	void TestShowcaseAsset(const char* a_path)
	{
		std::printf("[test] bundled showcase.wav\n");
		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			std::printf("  (file not present, skipped: %s)\n", a_path);
			return;
		}
		const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(f)),
			std::istreambuf_iterator<char>());
		auto u16 = [&](std::size_t o) {
			return static_cast<std::uint16_t>(data[o] | (data[o + 1] << 8));
		};
		auto u32 = [&](std::size_t o) {
			return static_cast<std::uint32_t>(data[o]) |
			       (static_cast<std::uint32_t>(data[o + 1]) << 8) |
			       (static_cast<std::uint32_t>(data[o + 2]) << 16) |
			       (static_cast<std::uint32_t>(data[o + 3]) << 24);
		};
		std::size_t off = 12, dataOff = 0, dataSize = 0;
		float rate = 0.0f;
		std::uint16_t bits = 0;
		while (off + 8 <= data.size()) {
			const std::string id(reinterpret_cast<const char*>(data.data() + off), 4);
			const auto sz = u32(off + 4);
			if (id == "fmt ") {
				rate = static_cast<float>(u32(off + 12));
				bits = u16(off + 22);
			} else if (id == "data") {
				dataOff = off + 8;
				dataSize = sz;
				break;
			}
			off += 8 + sz + (sz & 1u);
		}
		if (!rate || bits != 16) {
			std::printf("  (unexpected WAV format, skipped)\n");
			return;
		}
		std::vector<float> pcm(dataSize / 2);
		for (std::size_t i = 0; i < pcm.size(); ++i) {
			pcm[i] = static_cast<std::int16_t>(u16(dataOff + i * 2)) / 32768.0f;
		}
		const auto cue = MusicAnalyzer::AnalyzeChannels(pcm, {}, rate, "showcase.wav", "VE_ShowcaseMusic");
		PrintCue(cue);
		Check(cue.detected, "detected");
		CheckNear(cue.introEnd, 20.0f, 0.8f, "introEnd (20s build-up)");
	}
}

int main(int argc, char** argv)
{
	TestFullStructure();
	TestOtherTempo();
	TestSilence();
	if (argc > 1) {
		TestShowcaseAsset(argv[1]);
	}
	std::printf("\n%s (%d failure(s))\n", g_failures == 0 ? "ALL PASS" : "FAILED", g_failures);
	return g_failures == 0 ? 0 : 1;
}
