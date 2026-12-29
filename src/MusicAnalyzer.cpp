#include "PCH.h"

#include "MusicAnalyzer.h"
#include "Settings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace
{
	std::uint16_t U16(const std::uint8_t* p)
	{
		return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
	}

	std::uint32_t U32(const std::uint8_t* p)
	{
		return static_cast<std::uint32_t>(p[0]) |
		       (static_cast<std::uint32_t>(p[1]) << 8) |
		       (static_cast<std::uint32_t>(p[2]) << 16) |
		       (static_cast<std::uint32_t>(p[3]) << 24);
	}

	std::vector<float> DecodeWav(const std::vector<std::uint8_t>& a_data, std::uint32_t& a_sampleRate)
	{
		constexpr std::size_t kMaxBytes = 256u * 1024u * 1024u;
		if (a_data.size() < 44 || a_data.size() > kMaxBytes) {
			return {};
		}
		if (std::string(reinterpret_cast<const char*>(a_data.data()), 4) != "RIFF" ||
			std::string(reinterpret_cast<const char*>(a_data.data() + 8), 4) != "WAVE") {
			return {};
		}

		std::uint16_t format = 0;
		std::uint16_t channels = 0;
		std::uint16_t bits = 0;
		std::size_t dataOff = 0;
		std::size_t dataSize = 0;

		std::size_t off = 12;
		while (off + 8 <= a_data.size()) {
			const std::uint8_t* h = a_data.data() + off;
			const std::string id(reinterpret_cast<const char*>(h), 4);
			const auto size = U32(h + 4);
			const std::size_t body = off + 8;
			if (body + size > a_data.size()) {
				break;
			}
			if (id == "fmt " && size >= 16) {
				format = U16(h + 8);
				channels = U16(h + 10);
				a_sampleRate = U32(h + 12);
				bits = U16(h + 22);
				if (format == 0xFFFE && size >= 40) {
					format = U16(h + 8 + 24);  // WAVE_FORMAT_EXTENSIBLE SubFormat
				}
			} else if (id == "data") {
				dataOff = body;
				dataSize = size;
				break;
			}
			off = body + size + (size & 1u);
		}

		const std::uint16_t pcm = 1;
		const std::uint16_t ieeeFloat = 3;
		if ((format != pcm && format != ieeeFloat) || channels < 1 || channels > 8 ||
			a_sampleRate < 4000 || a_sampleRate > 192000 ||
			(bits != 8 && bits != 16 && bits != 24 && bits != 32)) {
			return {};
		}
		const std::size_t bytesPerSample = bits / 8;
		const std::size_t blockAlign = bytesPerSample * channels;
		const std::size_t frames = dataSize / blockAlign;
		if (frames == 0) {
			return {};
		}

		std::vector<float> mono;
		mono.reserve(frames);
		for (std::size_t f = 0; f < frames; ++f) {
			const std::uint8_t* frame = a_data.data() + dataOff + f * blockAlign;
			double acc = 0.0;
			for (std::uint16_t c = 0; c < channels; ++c) {
				const std::uint8_t* s = frame + c * bytesPerSample;
				double v = 0.0;
				if (format == ieeeFloat && bits == 32) {
					std::uint32_t raw = U32(s);
					float fv = 0.0f;
					std::memcpy(&fv, &raw, sizeof(fv));
					v = std::clamp(static_cast<double>(fv), -1.0, 1.0);
				} else if (bits == 8) {
					v = (static_cast<int>(s[0]) - 128) / 128.0;
				} else if (bits == 16) {
					v = static_cast<std::int16_t>(U16(s)) / 32768.0;
				} else if (bits == 24) {
					std::uint32_t raw = static_cast<std::uint32_t>(s[0]) |
					                    (static_cast<std::uint32_t>(s[1]) << 8) |
					                    (static_cast<std::uint32_t>(s[2]) << 16);
					if (raw & 0x800000u) {
						raw |= 0xFF000000u;
					}
					v = static_cast<std::int32_t>(raw) / 8388608.0;
				} else {
					v = static_cast<std::int32_t>(U32(s)) / 2147483648.0;
				}
				acc += v;
			}
			mono.push_back(static_cast<float>(acc / channels));
		}
		return mono;
	}

	std::vector<float> MovingAverage(const std::vector<float>& a_in, std::size_t a_half)
	{
		std::vector<float> out(a_in.size(), 0.0f);
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			const std::size_t b = i > a_half ? i - a_half : 0;
			const std::size_t e = std::min(a_in.size(), i + a_half + 1);
			double sum = 0.0;
			for (std::size_t j = b; j < e; ++j) {
				sum += a_in[j];
			}
			out[i] = static_cast<float>(sum / (e - b));
		}
		return out;
	}

	std::vector<double> Prefix(const std::vector<float>& a_in)
	{
		std::vector<double> p(a_in.size() + 1, 0.0);
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			p[i + 1] = p[i] + a_in[i];
		}
		return p;
	}

	double Avg(const std::vector<double>& a_pref, std::size_t a_b, std::size_t a_e)
	{
		return (a_pref[a_e] - a_pref[a_b]) / static_cast<double>(std::max<std::size_t>(1, a_e - a_b));
	}

	float EstimateBPM(const std::vector<float>& a_flux, float a_hop, float a_fallback)
	{
		if (a_flux.size() < 40) {
			return a_fallback;
		}
		float bestScore = 0.0f;
		float bestBPM = a_fallback;
		for (int bpm = 80; bpm <= 180; ++bpm) {
			const float period = 60.0f / (static_cast<float>(bpm) * a_hop);
			double sum = 0.0;
			std::size_t count = 0;
			for (float pos = period; pos < static_cast<float>(a_flux.size()); pos += period) {
				const auto idx = static_cast<std::size_t>(pos);
				if (idx < a_flux.size()) {
					sum += a_flux[idx];
					++count;
				}
			}
			if (count < 8) {
				continue;
			}
			const float score = static_cast<float>(sum / count);
			if (score > bestScore) {
				bestScore = score;
				bestBPM = static_cast<float>(bpm);
			}
		}
		const double mean = Avg(Prefix(a_flux), 0, a_flux.size());
		return bestScore > mean * 1.8 ? bestBPM : a_fallback;
	}
}

namespace VE
{
	MusicAnalyzer& MusicAnalyzer::Get()
	{
		static MusicAnalyzer instance;
		return instance;
	}

	void MusicAnalyzer::Analyze(const std::string& a_path, const Settings& a_cfg)
	{
		cue = MusicCue{};
		cue.file = a_path;
		cue.introEnd = a_cfg.introDuration;
		cue.duration = a_cfg.musicDuration;
		cue.bpm = a_cfg.bpm;

		if (!a_cfg.autoDetectIntro) {
			spdlog::info("[VictoryEncore] intro auto-detect disabled, using intro={:.2f}s duration={:.2f}s",
				cue.introEnd, cue.duration);
			return;
		}
		if (a_path.empty()) {
			spdlog::warn("[VictoryEncore] no MusicFile configured, using fallback intro={:.2f}s", cue.introEnd);
			return;
		}

		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			f.open("..\\" + a_path, std::ios::binary);
		}
		if (!f.is_open()) {
			spdlog::warn("[VictoryEncore] cannot open music file '{}', using fallback intro={:.2f}s",
				a_path, cue.introEnd);
			return;
		}
		const std::istreambuf_iterator<char> begin(f);
		const std::istreambuf_iterator<char> end;
		const std::vector<std::uint8_t> data(begin, end);

		std::uint32_t sampleRate = 0;
		const auto mono = DecodeWav(data, sampleRate);
		if (mono.empty() || sampleRate == 0) {
			spdlog::warn("[VictoryEncore] music file '{}' is not readable PCM WAV; "
			             "using configured intro={:.2f}s / duration={:.2f}s",
				a_path, cue.introEnd, cue.duration);
			return;
		}

		constexpr float kHop = 0.05f;
		const std::size_t hopSamples = std::max<std::size_t>(1, static_cast<std::size_t>(sampleRate * kHop));
		std::vector<float> rms;
		rms.reserve(mono.size() / hopSamples + 1);
		for (std::size_t i = 0; i < mono.size(); i += hopSamples) {
			const std::size_t n = std::min(hopSamples, mono.size() - i);
			double sum = 0.0;
			for (std::size_t j = 0; j < n; ++j) {
				sum += static_cast<double>(mono[i + j]) * mono[i + j];
			}
			rms.push_back(static_cast<float>(std::sqrt(sum / n)));
		}
		const auto energy = MovingAverage(rms, 5);  // +/- 0.25 s
		std::vector<float> flux(rms.size(), 0.0f);
		for (std::size_t i = 1; i < rms.size(); ++i) {
			flux[i] = std::max(0.0f, rms[i] - rms[i - 1]);
		}
		const auto onsets = MovingAverage(flux, 2);  // +/- 0.10 s

		const double peakE = *std::max_element(energy.begin(), energy.end());
		const double peakO = *std::max_element(onsets.begin(), onsets.end());
		const auto prefE = Prefix(energy);
		const auto prefO = Prefix(onsets);

		const std::size_t pre = std::max<std::size_t>(1, static_cast<std::size_t>(0.9f / kHop));
		const std::size_t post = std::max<std::size_t>(1, static_cast<std::size_t>(1.6f / kHop));
		const float duration = static_cast<float>(mono.size()) / static_cast<float>(sampleRate);

		const std::size_t lo = std::max(pre, static_cast<std::size_t>(std::max(0.0f, a_cfg.introMin) / kHop));
		const std::size_t hi = std::min(energy.size() > post ? energy.size() - post : 0,
			static_cast<std::size_t>(std::min(a_cfg.introMax, duration * 0.75f) / kHop));

		if (hi > lo && peakE > 1e-6 && peakO > 1e-6) {
			std::vector<double> eScore(hi - lo, 0.0);
			std::vector<double> oScore(hi - lo, 0.0);
			for (std::size_t i = lo; i < hi; ++i) {
				const double ePre = Avg(prefE, i - pre, i);
				const double ePost = Avg(prefE, i, i + post);
				const double oPre = Avg(prefO, i - pre, i);
				const double oPost = Avg(prefO, i, i + post);
				const double eJump = std::max(0.0, (ePost - ePre) / (ePre + 0.02 * peakE));
				const double oJump = std::max(0.0, (oPost - oPre) / (oPre + 0.05 * peakO));
				const std::size_t j = i - lo;
				eScore[j] = eJump * std::sqrt(ePost / peakE);
				oScore[j] = oJump * std::sqrt(oPost / peakO);
			}
			const double maxE = *std::max_element(eScore.begin(), eScore.end());
			const double maxO = *std::max_element(oScore.begin(), oScore.end());
			std::vector<double> score(eScore.size(), 0.0);
			for (std::size_t j = 0; j < score.size(); ++j) {
				score[j] = 0.65 * (maxE > 1e-9 ? eScore[j] / maxE : 0.0) +
				           0.35 * (maxO > 1e-9 ? oScore[j] / maxO : 0.0);
			}
			const double best = *std::max_element(score.begin(), score.end());
			float found = -1.0f;
			for (std::size_t j = 0; j < score.size(); ++j) {
				if (score[j] < best * 0.90) {
					continue;
				}
				const std::size_t i = lo + j;
				const double ePre = Avg(prefE, i - pre, i);
				const double ePost = Avg(prefE, i, i + post);
				const double oPre = Avg(prefO, i - pre, i);
				const double oPost = Avg(prefO, i, i + post);
				if ((ePost >= ePre * 1.2 || oPost >= oPre * 1.5) && ePost >= 0.35 * peakE) {
					found = static_cast<float>(i) * kHop;
					break;
				}
			}
			if (found >= 0.0f) {
				cue.introEnd = std::clamp(found, 0.0f, std::max(0.0f, duration - 1.0f));
			} else {
				// Music has no distinct intro; start the dance right after blackout.
				cue.introEnd = 0.0f;
			}
		}
		cue.duration = duration;
		if (a_cfg.autoBPM) {
			cue.bpm = EstimateBPM(onsets, kHop, a_cfg.bpm);
		}
		cue.detected = true;

		spdlog::info("[VictoryEncore] music cue '{}': duration={:.2f}s introEnd={:.2f}s bpm={:.0f}",
			a_path, cue.duration, cue.introEnd, cue.bpm);
	}
}
