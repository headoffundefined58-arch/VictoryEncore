#ifndef VE_STANDALONE_ANALYZER
#include "PCH.h"
#endif

#include "MusicAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numeric>
#include <sstream>
#include <vector>

#ifdef VE_STANDALONE_ANALYZER
// Minimal spdlog shim so the exact analyzer TU can be unit-tested offline.
#include <cstdio>
namespace spdlog
{
	template <class... Args>
	inline void info(const char* fmt, Args&&...) { std::printf("[info] %s\n", fmt); }
	template <class... Args>
	inline void warn(const char* fmt, Args&&...) { std::printf("[warn] %s\n", fmt); }
	template <class... Args>
	inline void error(const char* fmt, Args&&...) { std::printf("[error] %s\n", fmt); }
}
#endif

namespace
{
	constexpr float kHop = 0.05f;          // 20 Hz feature grid
	constexpr float kTwoPi = 6.283185307179586f;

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

	struct MidSideAudio
	{
		std::vector<float> mid{};
		std::vector<float> side{};
		float              sampleRate{ 0.0f };
	};

	MidSideAudio DecodeWav(const std::vector<std::uint8_t>& a_data)
	{
		MidSideAudio out;
		if (a_data.size() < 44 || a_data.size() > 256u * 1024u * 1024u) {
			return out;
		}
		if (std::string(reinterpret_cast<const char*>(a_data.data()), 4) != "RIFF" ||
			std::string(reinterpret_cast<const char*>(a_data.data() + 8), 4) != "WAVE") {
			return out;
		}

		std::uint16_t format = 0;
		std::uint16_t channels = 0;
		std::uint16_t bits = 0;
		std::size_t dataOff = 0;
		std::size_t dataSize = 0;
		std::uint32_t sampleRate = 0;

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
				sampleRate = U32(h + 12);
				bits = U16(h + 22);
				if (format == 0xFFFE && size >= 40) {
					format = U16(h + 8 + 24);
				}
			} else if (id == "data") {
				dataOff = body;
				dataSize = size;
				break;
			}
			off = body + size + (size & 1u);
		}

		constexpr std::uint16_t pcm = 1;
		constexpr std::uint16_t ieeeFloat = 3;
		if ((format != pcm && format != ieeeFloat) || channels < 1 || channels > 8 ||
			sampleRate < 4000 || sampleRate > 192000 ||
			(bits != 8 && bits != 16 && bits != 24 && bits != 32)) {
			return out;
		}
		const std::size_t bytesPerSample = bits / 8;
		const std::size_t blockAlign = bytesPerSample * channels;
		const std::size_t frames = dataSize / blockAlign;
		if (frames == 0) {
			return out;
		}

		out.sampleRate = static_cast<float>(sampleRate);
		out.mid.reserve(frames);
		out.side.reserve(frames);
		const std::uint16_t rCh = channels > 1 ? 1 : 0;
		for (std::size_t f = 0; f < frames; ++f) {
			const std::uint8_t* frame = a_data.data() + dataOff + f * blockAlign;
			double ch[8]{};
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
				ch[c] = v;
			}
			const float l = static_cast<float>(ch[0]);
			const float r = static_cast<float>(ch[rCh]);
			out.mid.push_back((l + r) * 0.5f);
			out.side.push_back((l - r) * 0.5f);
		}
		return out;
	}

	std::vector<float> MovingAverage(const std::vector<float>& a_in, std::size_t a_half)
	{
		std::vector<float> out(a_in.size(), 0.0f);
		if (a_in.empty()) {
			return out;
		}
		std::vector<double> prefix(a_in.size() + 1, 0.0);
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			prefix[i + 1] = prefix[i] + a_in[i];
		}
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			const std::size_t b = i > a_half ? i - a_half : 0;
			const std::size_t e = std::min(a_in.size(), i + a_half + 1);
			out[i] = static_cast<float>((prefix[e] - prefix[b]) / static_cast<double>(e - b));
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

	float Percentile(std::vector<float> a_values, float a_pct)
	{
		if (a_values.empty()) {
			return 0.0f;
		}
		// Callers pass 0..100 percentages.
		const auto clamped = std::clamp(a_pct / 100.0f, 0.0f, 1.0f);
		const auto idx = static_cast<std::size_t>(clamped * (a_values.size() - 1));
		std::nth_element(a_values.begin(), a_values.begin() + idx, a_values.end());
		return a_values[idx];
	}

	std::vector<float> NormalizePercentiles(const std::vector<float>& a_in,
		float a_loPct, float a_hiPct)
	{
		std::vector<float> out(a_in.size(), 0.0f);
		if (a_in.empty()) {
			return out;
		}
		const float lo = Percentile(a_in, a_loPct);
		const float hi = Percentile(a_in, a_hiPct);
		const float span = std::max(1e-5f, hi - lo);
		for (std::size_t i = 0; i < a_in.size(); ++i) {
			out[i] = std::clamp((a_in[i] - lo) / span, 0.0f, 1.0f);
		}
		return out;
	}

	float EstimateBPM(const std::vector<float>& a_onsets, float a_hop, float& a_phase)
	{
		a_phase = 0.0f;
		if (a_onsets.size() < 60) {
			return 120.0f;
		}
		const auto pref = Prefix(a_onsets);
		const double mean = Avg(pref, 0, a_onsets.size());
		if (mean <= 1e-8) {
			return 120.0f;
		}
		std::vector<double> centered(a_onsets.size());
		double var = 0.0;
		for (std::size_t i = 0; i < a_onsets.size(); ++i) {
			centered[i] = a_onsets[i] - mean;
			var += centered[i] * centered[i];
		}
		var /= static_cast<double>(a_onsets.size());
		if (var <= 1e-12) {
			return 120.0f;
		}

		const int minLag = std::max(2, static_cast<int>(60.0f / (180.0f * a_hop)));
		const int maxLag = std::min(static_cast<int>(a_onsets.size() / 4),
			static_cast<int>(60.0f / (70.0f * a_hop)) + 1);
		int bestLag = 0;
		double bestNorm = 0.0;
		for (int lag = minLag; lag <= maxLag; ++lag) {
			const std::size_t l = static_cast<std::size_t>(lag);
			const std::size_t count = a_onsets.size() - l;
			if (count < 20) {
				continue;
			}
			double acc = 0.0;
			for (std::size_t i = 0; i < count; ++i) {
				acc += centered[i] * centered[i + l];
			}
			const double corr = acc / static_cast<double>(count) / var;
			const float bpm = 60.0f / (static_cast<float>(lag) * a_hop);
			const double weight = (bpm >= 90.0f && bpm <= 160.0f) ? 1.08 : 1.0;
			if (corr * weight > bestNorm) {
				bestNorm = corr * weight;
				bestLag = lag;
			}
		}
		if (bestLag == 0 || bestNorm < 0.12) {
			return 120.0f;
		}
		const float bestBPM = 60.0f / (static_cast<float>(bestLag) * a_hop);
		const float bestPeriod = static_cast<float>(bestLag) * a_hop;

		double sx = 0.0;
		double sy = 0.0;
		for (std::size_t i = 0; i < a_onsets.size(); ++i) {
			const float theta = static_cast<float>(i) / bestPeriod * kTwoPi;
			sx += a_onsets[i] * std::cos(theta);
			sy += a_onsets[i] * std::sin(theta);
		}
		const float angle = std::atan2(static_cast<float>(sy), static_cast<float>(sx));
		a_phase = (angle / kTwoPi) * bestPeriod;
		if (a_phase < 0.0f) {
			a_phase += bestPeriod;
		}
		return bestBPM;
	}

	// Autocorrelation BPM + phase on a sub-range only. The dance groove is
	// measured on the body [a_begin, a_end), never on the intro: free-form,
	// rubato or differently-pulsed intros otherwise pull the estimated
	// period and smear the phase, and intro hits get mistaken for the dance
	// start beat. Returns 0 when no reliable pulse is found.
	float EstimateBPMRange(const std::vector<float>& a_onsets, float a_hop,
		std::size_t a_begin, std::size_t a_end, float& a_phaseFrames)
	{
		a_phaseFrames = 0.0f;
		if (a_end <= a_begin) return 0.0f;
		const std::size_t len = a_end - a_begin;
		if (len < 60) return 0.0f;
		double mean = 0.0;
		for (std::size_t i = a_begin; i < a_end; ++i) mean += a_onsets[i];
		mean /= static_cast<double>(len);
		if (mean <= 1e-8) return 0.0f;
		std::vector<double> centered(len);
		double var = 0.0;
		for (std::size_t j = 0; j < len; ++j) {
			centered[j] = a_onsets[a_begin + j] - mean;
			var += centered[j] * centered[j];
		}
		var /= static_cast<double>(len);
		if (var <= 1e-12) return 0.0f;
		const int minLag = std::max(2, static_cast<int>(60.0f / (180.0f * a_hop)));
		const int maxLag = std::min(static_cast<int>(len / 4),
			static_cast<int>(60.0f / (70.0f * a_hop)) + 1);
		int bestLag = 0;
		double bestNorm = 0.0;
		for (int lag = minLag; lag <= maxLag; ++lag) {
			const std::size_t l = static_cast<std::size_t>(lag);
			if (len <= l + 20) continue;
			const std::size_t count = len - l;
			double acc = 0.0;
			for (std::size_t j = 0; j < count; ++j) {
				acc += centered[j] * centered[j + l];
			}
			const double corr = acc / static_cast<double>(count) / var;
			const float bpm = 60.0f / (static_cast<float>(lag) * a_hop);
			const double weight = (bpm >= 90.0f && bpm <= 160.0f) ? 1.08 : 1.0;
			if (corr * weight > bestNorm) {
				bestNorm = corr * weight;
				bestLag = lag;
			}
		}
		if (bestLag == 0 || bestNorm < 0.12) return 0.0f;
		const float bestPeriod = static_cast<float>(bestLag);
		double sx = 0.0, sy = 0.0;
		for (std::size_t j = 0; j < len; ++j) {
			const float theta = static_cast<float>(j) / bestPeriod * kTwoPi;
			const float v = a_onsets[a_begin + j];
			sx += v * std::cos(theta);
			sy += v * std::sin(theta);
		}
		float phaseLocal = static_cast<float>(std::atan2(sy, sx) / kTwoPi) * bestPeriod;
		if (phaseLocal < 0.0f) phaseLocal += bestPeriod;
		a_phaseFrames = static_cast<float>(a_begin) + phaseLocal;
		return 60.0f / (static_cast<float>(bestLag) * a_hop);
	}

	// Snap a detected structural transition to the nearest strong onset within
	// +/- 0.25 s so dance/camera hits land on the audible downbeat.
	std::size_t SnapToOnset(std::size_t a_idx, const std::vector<float>& a_onsets,
		const std::vector<float>& a_fullness, std::size_t a_lo, std::size_t a_hi)
	{
		const std::size_t n = a_onsets.size();
		const std::size_t radius = 5;
		const std::size_t lo = std::max(a_lo, a_idx > radius ? a_idx - radius : 0);
		const std::size_t hi = std::min(a_hi, a_idx + radius + 1);
		std::size_t best = a_idx;
		double bestVal = -1.0;
		for (std::size_t i = lo; i < hi; ++i) {
			const std::size_t p = i > 0 ? i - 1 : 0;
			const std::size_t q = i + 1 < n ? i + 1 : n - 1;
			const double hit = static_cast<double>(a_onsets[i]) +
			                   0.35 * std::abs(static_cast<double>(a_fullness[q] - a_fullness[p]));
			const double penalty = 0.08 * static_cast<double>(i > a_idx ? i - a_idx : a_idx - i);
			if (hit - penalty > bestVal) {
				bestVal = hit - penalty;
				best = i;
			}
		}
		return best;
	}

	float MeanRange(const std::vector<float>& a_curve, std::size_t a_b, std::size_t a_e)
	{
		if (a_e <= a_b || a_curve.empty()) {
			return 0.0f;
		}
		a_b = std::min(a_b, a_curve.size() - 1);
		a_e = std::clamp(a_e, a_b + 1, a_curve.size());
		double sum = 0.0;
		for (std::size_t i = a_b; i < a_e; ++i) {
			sum += a_curve[i];
		}
		return static_cast<float>(sum / static_cast<double>(a_e - a_b));
	}
}

namespace VE
{
	const char* MusicSectionName(MusicSectionType a_type) noexcept
	{
		switch (a_type) {
		case MusicSectionType::kIntro: return "Intro";
		case MusicSectionType::kVerse: return "Verse";
		case MusicSectionType::kChorus: return "Chorus";
		case MusicSectionType::kInterlude: return "Interlude";
		case MusicSectionType::kOutro: return "Outro";
		default: return "Unknown";
		}
	}

	MusicSectionType MusicCue::SectionAt(float a_time) const noexcept
	{
		if (sections.empty()) {
			return MusicSectionType::kIntro;
		}
		for (const auto& s : sections) {
			if (a_time >= s.start && a_time < s.end) {
				return s.type;
			}
		}
		return sections.back().type;
	}

	bool MusicCue::Has(MusicSectionType a_type) const noexcept
	{
		return std::any_of(sections.begin(), sections.end(),
			[a_type](const MusicSegment& s) { return s.type == a_type; });
	}

	MusicAnalyzer& MusicAnalyzer::Get()
	{
		static MusicAnalyzer instance;
		return instance;
	}

	void MusicAnalyzer::SetCue(const MusicCue& a_cue)
	{
		std::scoped_lock lock(cueLock);
		cue = a_cue;
	}

	MusicCue MusicAnalyzer::Cue() const
	{
		std::scoped_lock lock(cueLock);
		return cue;
	}

	void MusicAnalyzer::Analyze(const std::string& a_path, const std::string& a_edid)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			f.open("..\\" + a_path, std::ios::binary);
		}
		if (!f.is_open()) {
			spdlog::error("[VictoryEncore] music file not readable: '{}'", a_path);
			std::scoped_lock lock(cueLock);
			cue = MusicCue{};
			cue.file = a_path;
			cue.edid = a_edid;
			return;
		}
		const std::istreambuf_iterator<char> begin(f);
		const std::istreambuf_iterator<char> end;
		const std::vector<std::uint8_t> data(begin, end);

		const auto audio = DecodeWav(data);
		if (audio.mid.empty() || audio.sampleRate <= 0.0f) {
			spdlog::error("[VictoryEncore] not a supported PCM WAV: '{}'", a_path);
			std::scoped_lock lock(cueLock);
			cue = MusicCue{};
			cue.file = a_path;
			cue.edid = a_edid;
			return;
		}
		auto out = AnalyzeChannels(audio.mid, audio.side, audio.sampleRate, a_path, a_edid);
		std::scoped_lock lock(cueLock);
		cue = std::move(out);
	}

	MusicCue MusicAnalyzer::AnalyzeChannels(const std::vector<float>& a_mid,
		const std::vector<float>& a_side, float a_sampleRate,
		const std::string& a_name, const std::string& a_edid)
	{
		MusicCue out;
		out.file = a_name;
		out.edid = a_edid;
		if (a_mid.empty() || a_sampleRate <= 0.0f) {
			return out;
		}

		const float fs = a_sampleRate;
		const float duration = static_cast<float>(a_mid.size()) / fs;
		if (duration < 4.0f) {
			spdlog::warn("[VictoryEncore] music too short for structure detection: '{}' ({:.2f}s)",
				a_name, duration);
			return out;
		}

		// Feature extraction on a 20 Hz grid:
		//   eNorm  = log-compressed loudness
		//   vNorm  = centered 300-3400 Hz vocal-band presence
		//   oNorm  = positive energy flux (onsets / rhythmic density)
		//   bNorm  = high-frequency brightness
		const std::size_t hopSamples = std::max<std::size_t>(1, static_cast<std::size_t>(fs * kHop));
		const std::size_t n = a_mid.size() / hopSamples;
		if (n < 20) {
			return out;
		}

		const double aHP = fs / (fs + kTwoPi * 300.0);
		const double bVocal = (kTwoPi * 3400.0) / (fs + kTwoPi * 3400.0);
		const double bLow = (kTwoPi * 250.0) / (fs + kTwoPi * 250.0);

		std::vector<float> rms, midR, sideR, vocalR, lowR, hfR;
		rms.reserve(n); midR.reserve(n); sideR.reserve(n);
		vocalR.reserve(n); lowR.reserve(n); hfR.reserve(n);

		double hp = 0.0, prev = 0.0, vocalLP = 0.0, lowLP = 0.0;
		std::size_t prevSample = 0;
		for (std::size_t h = 0; h < n; ++h) {
			const std::size_t start = h * hopSamples;
			const std::size_t stop = start + hopSamples;
			double sqMid = 0.0, sqSide = 0.0, sqVocal = 0.0, sqLow = 0.0, sqDiff = 0.0;
			for (std::size_t i = start; i < stop; ++i) {
				const double m = a_mid[i];
				const double s = i < a_side.size() ? a_side[i] : 0.0;
				hp = aHP * (hp + m - prev);
				prev = m;
				vocalLP = (1.0 - bVocal) * vocalLP + bVocal * hp;
				lowLP = (1.0 - bLow) * lowLP + bLow * m;
				const double d = m - (i > prevSample ? a_mid[i - 1] : 0.0);
				sqMid += m * m;
				sqSide += s * s;
				sqVocal += vocalLP * vocalLP;
				sqLow += lowLP * lowLP;
				sqDiff += d * d;
			}
			prevSample = stop - 1;
			const double inv = 1.0 / static_cast<double>(hopSamples);
			midR.push_back(static_cast<float>(std::sqrt(sqMid * inv)));
			sideR.push_back(static_cast<float>(std::sqrt(sqSide * inv)));
			vocalR.push_back(static_cast<float>(std::sqrt(sqVocal * inv)));
			lowR.push_back(static_cast<float>(std::sqrt(sqLow * inv)));
			hfR.push_back(static_cast<float>(std::sqrt(sqDiff * inv)));
			rms.push_back(midR.back());
		}

		const auto energy = MovingAverage(rms, 5);
		const auto mid = MovingAverage(midR, 5);
		const auto side = MovingAverage(sideR, 5);
		const auto vocal = MovingAverage(vocalR, 7);
		const auto low = MovingAverage(lowR, 7);
		const auto bright = MovingAverage(hfR, 5);
		std::vector<float> flux(n, 0.0f);
		for (std::size_t i = 1; i < n; ++i) {
			flux[i] = std::max(0.0f, rms[i] - rms[i - 1]);
		}
		const auto onsets = MovingAverage(flux, 2);

		std::vector<float> logE(n), presence(n);
		for (std::size_t i = 0; i < n; ++i) {
			logE[i] = std::log10(energy[i] + 1e-5f);
			const float vRatio = vocal[i] / (low[i] + 0.5f * side[i] + 0.005f);
			const float cRatio = mid[i] / (mid[i] + side[i] + 0.005f);
			presence[i] = vRatio * cRatio;
		}
		const auto eNorm = NormalizePercentiles(logE, 5.0f, 95.0f);
		const auto vNorm = NormalizePercentiles(presence, 10.0f, 95.0f);
		const auto oNorm = NormalizePercentiles(onsets, 20.0f, 95.0f);
		const auto bNorm = NormalizePercentiles(bright, 10.0f, 95.0f);

		std::vector<float> fullness(n, 0.0f);
		for (std::size_t i = 0; i < n; ++i) {
			fullness[i] = 0.40f * eNorm[i] + 0.25f * vNorm[i] +
			              0.20f * oNorm[i] + 0.15f * bNorm[i];
		}
		const auto fSmooth = MovingAverage(fullness, 10);
		// Wider smoothing for state transitions so individual percussion hits
		// cannot masquerade as an intro-to-verse step.
		const auto fSlow = MovingAverage(fullness, 12);
		const auto fNorm = NormalizePercentiles(fSmooth, 5.0f, 95.0f);
		const float peakF = *std::max_element(fullness.begin(), fullness.end());
		const float peakE = *std::max_element(energy.begin(), energy.end());
		const float peakV = *std::max_element(presence.begin(), presence.end());
		const float peakO = *std::max_element(onsets.begin(), onsets.end());
		if (peakE <= 1e-5f || peakV <= 1e-6f || peakO <= 1e-6f || peakF <= 1e-5f) {
			spdlog::warn("[VictoryEncore] silent or featureless WAV: '{}'", a_name.c_str());
			return out;
		}

		float phase = 0.0f;
		const float bpm = EstimateBPM(onsets, kHop, phase);
		const float beatSec = 60.0f / std::clamp(bpm, 60.0f, 200.0f);
		const std::size_t sustainFrames = std::max<std::size_t>(
			2, static_cast<std::size_t>(1.2f / kHop));

		const float baseline = Percentile(fSlow, 10.0f);
		const float plateau = Percentile(fSlow, 80.0f);
		const float span = std::max(0.05f, plateau - baseline);
		const float enterThr = baseline + 0.30f * span;
		const float leaveThr = baseline + 0.28f * span;
		const float peakRms = *std::max_element(energy.begin(), energy.end());
		const std::size_t stepWin = std::max<std::size_t>(
			6, static_cast<std::size_t>(0.65f / kHop));

		// 1) Intro end: first strong loudness rise into a body-level plateau.
		//    Minor intro layering (a pad or a soft kick turning on) raises dB
		//    relative to silence but stays far below the song's peak level;
		//    requiring post >= 25% of peak rejects those false positives while
		//    still catching a quiet verse after a quiet intro.
		std::size_t introIdx = 0;
		const std::size_t searchStart = std::min(n - 1, stepWin + 1);
		const std::size_t searchEnd = n > sustainFrames + stepWin
			? n - sustainFrames - stepWin : searchStart;
		for (std::size_t i = searchStart; i < searchEnd; ++i) {
			const float pre = MeanRange(energy, i - stepWin, i);
			const float post = MeanRange(energy, i, i + stepWin);
			if (post >= 0.25f * peakRms && pre > 1e-5f &&
				post >= 1.7f * pre &&
				20.0f * std::log10(post / pre) >= 5.0f) {
				introIdx = SnapToOnset(i, onsets, fNorm,
					static_cast<std::size_t>(0.3f / kHop), n - sustainFrames);
				break;
			}
		}
		if (introIdx == 0) {
			// No pronounced loudness step: fall back to the first sustained
			// rise into the body state, still fully audio-derived.
			for (std::size_t i = searchStart; i + sustainFrames < n; ++i) {
				if (fSlow[i] < enterThr) {
					continue;
				}
				if (MeanRange(fSlow, i, i + sustainFrames) >= enterThr) {
					introIdx = SnapToOnset(i, onsets, fNorm,
						static_cast<std::size_t>(0.3f / kHop), n - sustainFrames);
					break;
				}
			}
		}
		introIdx = std::clamp(introIdx, static_cast<std::size_t>(1),
			std::max<std::size_t>(1, n - static_cast<std::size_t>(2.5f / kHop)));
		bool aligned = onsets[introIdx] > 0.0f;

		// 2) Outro start: trailing sustained decay (if any).
		std::size_t outroIdx = n;
		const std::size_t minOutro = static_cast<std::size_t>(2.0f / kHop);
		if (n > introIdx + minOutro + 2) {
			std::size_t lowStart = n;
			for (std::size_t i = n; i-- > introIdx + 2;) {
				if (fSmooth[i] < leaveThr) {
					lowStart = i;
				} else {
					break;
				}
			}
			if (n - lowStart >= minOutro) {
				outroIdx = lowStart;
				// Walk back to the beginning of the decrescendo.
				const std::size_t lookback = std::min(outroIdx,
					static_cast<std::size_t>(5.0f / kHop));
				for (std::size_t i = outroIdx; i > outroIdx - lookback; --i) {
					// Stop at the body plateau; only walk through the decay.
					if (energy[i - 1] >= 0.60f * peakRms) {
						break;
					}
					if (eNorm[i - 1] <= eNorm[i] + 0.05f) {
						outroIdx = i - 1;
					} else {
						break;
					}
				}
				outroIdx = SnapToOnset(outroIdx, onsets, fNorm,
					introIdx + 1, n - 1);
			}
		}

		// 3) Internal body boundaries from multi-feature novelty, with a
		//    beat-aware minimum section spacing (no fixed seconds).
		const std::size_t bodyLo = introIdx;
		const std::size_t bodyHi = outroIdx;
		const std::size_t win = std::max<std::size_t>(4,
			static_cast<std::size_t>(0.6f / kHop));
		const std::size_t minGap = std::max<std::size_t>(
			static_cast<std::size_t>(4.0f / kHop),
			static_cast<std::size_t>((8.0f * beatSec) / kHop));
		std::vector<float> novelty(n, 0.0f);
		float maxNov = 0.0f;
		for (std::size_t i = bodyLo + win; i + win < bodyHi; ++i) {
			const float dF = MeanRange(fNorm, i, i + win) - MeanRange(fNorm, i - win, i);
			const float dV = MeanRange(vNorm, i, i + win) - MeanRange(vNorm, i - win, i);
			const float dO = MeanRange(oNorm, i, i + win) - MeanRange(oNorm, i - win, i);
			const float val = 0.60f * std::abs(dF) + 0.25f * std::abs(dV) +
			                  0.15f * std::max(0.0f, dO);
			novelty[i] = val;
			maxNov = std::max(maxNov, val);
		}

		std::vector<std::size_t> bounds;
		bounds.push_back(0);
		bounds.push_back(introIdx);
		if (maxNov > 0.06f) {
			const float novThr = 0.32f * maxNov;
			std::size_t last = introIdx;
			for (std::size_t i = introIdx + minGap; i + minGap < bodyHi; ++i) {
				if (novelty[i] < novThr) {
					continue;
				}
				const bool isPeak = novelty[i] >= novelty[i - 1] &&
				                    novelty[i] > novelty[i + 1];
				if (!isPeak || i < last + minGap) {
					continue;
				}
				const auto snapped = SnapToOnset(i, onsets, fNorm, last + 1, bodyHi - 1);
				if (snapped > last + minGap / 2 && snapped < bodyHi - minGap / 2) {
					bounds.push_back(snapped);
					last = snapped;
				}
			}
		}
		if (outroIdx < n) {
			bounds.push_back(outroIdx);
		}
		bounds.push_back(n);
		std::sort(bounds.begin(), bounds.end());
		bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());

		// 4) Segment feature measurement and section classification.
		std::vector<MusicSegment> segments;
		segments.reserve(bounds.size() - 1);
		for (std::size_t s = 0; s + 1 < bounds.size(); ++s) {
			const std::size_t b = bounds[s];
			const std::size_t e = bounds[s + 1];
			if (e <= b) {
				continue;
			}
			MusicSegment seg;
			seg.start = static_cast<float>(b) * kHop;
			seg.end = std::min(duration, static_cast<float>(e) * kHop);
			seg.energy = MeanRange(eNorm, b, e);
			seg.vocal = MeanRange(vNorm, b, e);
			seg.density = MeanRange(oNorm, b, e);
			seg.brightness = MeanRange(bNorm, b, e);
			seg.score = 0.40f * seg.energy + 0.25f * seg.vocal +
			            0.20f * seg.density + 0.15f * seg.brightness;
			seg.confidence = std::min(1.0f, novelty[e < n ? e : n - 1] /
				std::max(0.05f, maxNov));
			seg.type = MusicSectionType::kVerse;
			segments.push_back(seg);
		}
		if (segments.empty()) {
			return out;
		}

		// First segment is the intro when it sits below the body's energy;
		// trailing decay is the outro.
		segments.front().type = MusicSectionType::kIntro;
		if (outroIdx < n && segments.size() >= 2) {
			segments.back().type = MusicSectionType::kOutro;
		}

		const std::size_t bodyBegin = 1;
		const std::size_t bodyEnd = (outroIdx < n && segments.size() >= 2)
			? segments.size() - 1 : segments.size();
		float minScore = 1e9f, maxScore = -1e9f, sumVocal = 0.0f, sumEnergy = 0.0f;
		std::size_t bodyCount = 0;
		for (std::size_t i = bodyBegin; i < bodyEnd; ++i) {
			minScore = std::min(minScore, segments[i].score);
			maxScore = std::max(maxScore, segments[i].score);
			sumVocal += segments[i].vocal;
			sumEnergy += segments[i].energy;
			++bodyCount;
		}
		const float bodyVMax = bodyCount > 0 ? sumVocal / static_cast<float>(bodyCount) : 0.0f;
		const float bodyEMean = bodyCount > 0 ? sumEnergy / static_cast<float>(bodyCount) : 0.0f;
		const float contrast = maxScore - minScore;
		const float split = (minScore + maxScore) * 0.5f;

		for (std::size_t i = bodyBegin; i < bodyEnd; ++i) {
			auto& seg = segments[i];
			const float len = seg.end - seg.start;
			const bool instrumentalBreak = bodyCount >= 2 &&
				seg.vocal < 0.55f * bodyVMax &&
				seg.energy < 0.72f * bodyEMean && len >= 2.0f;
			if (instrumentalBreak) {
				seg.type = MusicSectionType::kInterlude;
			} else if (contrast >= 0.12f && seg.score >= split) {
				seg.type = MusicSectionType::kChorus;
			} else {
				seg.type = MusicSectionType::kVerse;
			}
		}

		// Merge adjacent segments with the same label.
		std::vector<MusicSegment> merged;
		for (auto& seg : segments) {
			if (!merged.empty() && merged.back().type == seg.type) {
				merged.back().end = seg.end;
				merged.back().confidence = std::max(merged.back().confidence, seg.confidence);
				const float w1 = merged.back().end - merged.back().start;
				const float w2 = seg.end - seg.start;
				const float total = std::max(1e-3f, w1 + w2);
				for (auto [dst, src] : {
					std::pair<float*, float>{ &merged.back().energy, seg.energy },
					{ &merged.back().vocal, seg.vocal },
					{ &merged.back().density, seg.density },
					{ &merged.back().brightness, seg.brightness },
					{ &merged.back().score, seg.score } }) {
					*dst = (*dst * w1 + src * w2) / total;
				}
			} else {
				merged.push_back(seg);
			}
		}

		out.sections = std::move(merged);
		out.duration = duration;
		out.bpm = bpm;
		out.beatAligned = aligned;

		// ---- dance beat grid (body only) ---------------------------------
		// Fit the beat grid to the post-intro body [introIdx, bodyEnd) and
		// explicitly exclude the intro. The intro may be free-form, rubato or
		// carry its own unrelated pulse; letting it vote (the old whole-track
		// estimate) smeared the phase and treated intro hits as the dance
		// start beat. The cut-in (danceStart) is the first body beat at/just
		// before the intro->body boundary, refined to the audible onset, so
		// beat detection, cut-in and playback share one downbeat.
		float gridPeriod = 0.0f;
		float gridPhase = 0.0f;
		bool gridValid = false;
		float danceStart = 0.0f;
		const std::size_t bodyEndFrame = std::min(n, outroIdx);
		float bodyPhaseFrames = 0.0f;
		float bodyBpm = EstimateBPMRange(onsets, kHop, introIdx, bodyEndFrame, bodyPhaseFrames);
		if (bodyBpm <= 0.0f && introIdx > 0) {
			bodyBpm = EstimateBPMRange(onsets, kHop, 0, n, bodyPhaseFrames);
		}
		if (bodyBpm > 0.0f) {
			gridValid = true;
			gridPeriod = 60.0f / (std::clamp)(bodyBpm, 60.0f, 200.0f);
			gridPhase = std::fmod(bodyPhaseFrames * kHop, gridPeriod);
			if (gridPhase < 0.0f) gridPhase += gridPeriod;
			out.bpm = bodyBpm;
		}
		out.beatGridValid = gridValid;
		out.beatPeriod = gridValid ? gridPeriod : 60.0f / (std::clamp)(bpm, 60.0f, 200.0f);
		out.beatPhase = gridValid ? gridPhase : 0.0f;

		const bool hasIntro = introIdx > 0 &&
			static_cast<float>(introIdx) * kHop < duration - 0.25f;
		if (gridValid && hasIntro) {
			const float introTime = static_cast<float>(introIdx) * kHop;
			const float tol = 0.35f * gridPeriod;
			const float k = std::ceil((introTime - tol - gridPhase) / gridPeriod);
			float cut = gridPhase + k * gridPeriod;
			// Refine the grid beat to the audible hit inside +/-2 frames
			// (<= 100 ms), weighted toward the beat-grid position.
			const long center = std::lround(cut / kHop);
			float bestScore = 0.0f;
			long bestFrame = center;
			for (long f = center - 2; f <= center + 2; ++f) {
				if (f < 0 || f >= static_cast<long>(n)) continue;
				const float dist = std::abs(static_cast<float>(f) - static_cast<float>(center));
				const float score = onsets[static_cast<std::size_t>(f)] * (1.0f - 0.2f * dist);
				if (score > bestScore) {
					bestScore = score;
					bestFrame = f;
				}
			}
			if (bestScore > 0.0f) {
				const float onsetTime = static_cast<float>(bestFrame) * kHop;
				if (std::abs(onsetTime - cut) <= 0.12f) cut = onsetTime;
			}
			const float maxShift = (std::max)(0.35f, 0.5f * gridPeriod);
			if (cut > 0.05f && cut < duration - 0.25f && std::abs(cut - introTime) <= maxShift) {
				danceStart = cut;
				out.danceStart = cut;
				// Re-anchor the intro section end to the same downbeat so the
				// replay window, stage lights, camera cut and dance clock all
				// switch on one timeline.
				if (!out.sections.empty() && out.sections.front().type == MusicSectionType::kIntro) {
					const float oldEnd = out.sections.front().end;
					out.sections.front().end = cut;
					if (out.sections.size() > 1 && std::abs(out.sections[1].start - oldEnd) <= 0.01f) {
						out.sections[1].start = cut;
					}
				}
			}
		}
		for (const auto& s : out.sections) {
			switch (s.type) {
			case MusicSectionType::kIntro:
				out.introEnd = std::max(out.introEnd, s.end);
				break;
			case MusicSectionType::kVerse:
				if (out.verseStart <= 0.0f) out.verseStart = s.start;
				break;
			case MusicSectionType::kChorus:
				if (out.chorusStart <= 0.0f) out.chorusStart = s.start;
				break;
			case MusicSectionType::kInterlude:
				if (out.interludeStart <= 0.0f) out.interludeStart = s.start;
				break;
			case MusicSectionType::kOutro:
				if (out.outroStart <= 0.0f) out.outroStart = s.start;
				break;
			default: break;
			}
		}

		// The beat-aligned cut-in is the authoritative intro end: every
		// consumer (replay window, stage lights, camera cut, dance clock)
		// starts the dance on this downbeat.
		if (danceStart > 0.0f) {
			out.introEnd = danceStart;
			out.beatAligned = true;
		}

		const float bodyF = out.sections.size() > 1
			? MeanRange(fSmooth, introIdx, std::min(n, outroIdx)) : 0.0f;
		const float introF = MeanRange(fSmooth, 0, introIdx);
		const float stateContrast = std::clamp((bodyF - introF) /
			std::max(0.04f, bodyF), 0.0f, 1.0f);
		out.confidence = std::clamp(0.70f * stateContrast + 0.30f *
			(out.sections.size() > 1 ? out.sections[1].confidence : 0.0f), 0.0f, 1.0f);
		out.detected = out.introEnd > 0.0f && out.introEnd < duration - 0.25f;

		std::ostringstream sheet;
		for (const auto& s : out.sections) {
			sheet << " [" << s.start << "-" << s.end << " "
			      << MusicSectionName(s.type) << "]";
		}
		spdlog::info("[VictoryEncore] music structure '{}' [{}]: duration={:.2f}s bpm={:.1f} "
		             "introEnd={:.2f}s danceStart={:.2f}s beatGrid={} period={:.3f}s "
		             "phase={:.3f}s confidence={:.2f} aligned={}{}",
			a_name, a_edid, out.duration, out.bpm, out.introEnd, out.danceStart,
			out.beatGridValid, out.beatPeriod, out.beatPhase, out.confidence,
			out.beatAligned, sheet.str().c_str());
		return out;
	}
}
