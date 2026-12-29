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

	// Normalized integer-lag autocorrelation of the onset envelope.
	// Integer lags avoid the fractional-grid bias of float-period sampling
	// (e.g. 0.05s hop -> exact lag 10 for 120 BPM).
	float EstimateBPM(const std::vector<float>& a_onsets, float a_hop, float a_fallback, float& a_phase)
	{
		a_phase = 0.0f;
		if (a_onsets.size() < 60) {
			return a_fallback;
		}
		const auto pref = Prefix(a_onsets);
		const double mean = Avg(pref, 0, a_onsets.size());
		if (mean <= 1e-8) {
			return a_fallback;
		}
		std::vector<double> centered(a_onsets.size());
		double var = 0.0;
		for (std::size_t i = 0; i < a_onsets.size(); ++i) {
			centered[i] = a_onsets[i] - mean;
			var += centered[i] * centered[i];
		}
		var /= static_cast<double>(a_onsets.size());
		if (var <= 1e-12) {
			return a_fallback;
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
			const double weight = (bpm >= 100.0f && bpm <= 150.0f) ? 1.08 : 1.0;
			if (corr * weight > bestNorm) {
				bestNorm = corr * weight;
				bestLag = lag;
			}
		}
		if (bestLag == 0 || bestNorm < 0.12) {
			return a_fallback;
		}
		const float bestBPM = 60.0f / (static_cast<float>(bestLag) * a_hop);
		const float bestPeriod = static_cast<float>(bestLag) * a_hop;

		// Beat phase: onset-weighted circular mean modulo one beat.
		double sx = 0.0;
		double sy = 0.0;
		for (std::size_t i = 0; i < a_onsets.size(); ++i) {
			const float theta = static_cast<float>(i) / bestPeriod * 6.28318530718f;
			sx += a_onsets[i] * std::cos(theta);
			sy += a_onsets[i] * std::sin(theta);
		}
		const float angle = std::atan2(static_cast<float>(sy), static_cast<float>(sx));
		a_phase = (angle / 6.28318530718f) * bestPeriod;
		if (a_phase < 0.0f) {
			a_phase += bestPeriod;
		}
		return bestBPM;
	}
}

namespace VE
{
	MusicAnalyzer& MusicAnalyzer::Get()
	{
		static MusicAnalyzer instance;
		return instance;
	}

	void MusicAnalyzer::Analyze(const std::string& a_path, const Settings& a_cfg, const std::string& a_edid)
	{
		cue = MusicCue{};
		cue.file = a_path;
		cue.edid = a_edid.empty() ? a_cfg.musicSound : a_edid;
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
		const float duration = static_cast<float>(mono.size()) / static_cast<float>(sampleRate);

		std::vector<float> rms;
		std::vector<float> hf;
		rms.reserve(mono.size() / hopSamples + 1);
		hf.reserve(mono.size() / hopSamples + 1);
		for (std::size_t i = 0; i < mono.size(); i += hopSamples) {
			const std::size_t n = std::min(hopSamples, mono.size() - i);
			double sumSq = 0.0;
			double sumDiff = 0.0;
			for (std::size_t j = 0; j < n; ++j) {
				sumSq += static_cast<double>(mono[i + j]) * mono[i + j];
				const float prev = i + j > 0 ? mono[i + j - 1] : 0.0f;
				const float d = mono[i + j] - prev;  // high-pass proxy for brightness
				sumDiff += static_cast<double>(d) * d;
			}
			rms.push_back(static_cast<float>(std::sqrt(sumSq / n)));
			hf.push_back(static_cast<float>(std::sqrt(sumDiff / n)));
		}
		const auto energy = MovingAverage(rms, 5);   // +/- 0.25 s
		const auto bright = MovingAverage(hf, 5);
		std::vector<float> flux(rms.size(), 0.0f);
		for (std::size_t i = 1; i < rms.size(); ++i) {
			flux[i] = std::max(0.0f, rms[i] - rms[i - 1]);
		}
		const auto onsets = MovingAverage(flux, 2);  // +/- 0.10 s

		const auto prefE = Prefix(energy);
		const auto prefO = Prefix(onsets);
		const auto prefH = Prefix(bright);
		const double peakE = *std::max_element(energy.begin(), energy.end());
		const double peakO = *std::max_element(onsets.begin(), onsets.end());
		const double peakH = *std::max_element(bright.begin(), bright.end());

		const std::size_t pre = std::max<std::size_t>(1, static_cast<std::size_t>(0.9f / kHop));
		const std::size_t post = std::max<std::size_t>(1, static_cast<std::size_t>(1.6f / kHop));
		const std::size_t lo = std::max(pre, static_cast<std::size_t>(std::max(0.0f, a_cfg.introMin) / kHop));
		const std::size_t hi = std::min(energy.size() > post ? energy.size() - post : 0,
			static_cast<std::size_t>(std::min(a_cfg.introMax, duration * 0.75f) / kHop));

		auto scoreAt = [&](std::size_t i) -> double {
			const double ePre = Avg(prefE, i - pre, i);
			const double ePost = Avg(prefE, i, i + post);
			const double oPre = Avg(prefO, i - pre, i);
			const double oPost = Avg(prefO, i, i + post);
			const double hPre = Avg(prefH, i - pre, i);
			const double hPost = Avg(prefH, i, i + post);
			const double eJump = std::max(0.0, (ePost - ePre) / (ePre + 0.02 * peakE));
			const double oJump = std::max(0.0, (oPost - oPre) / (oPre + 0.05 * peakO));
			const double hJump = std::max(0.0, (hPost - hPre) / (hPre + 0.04 * peakH));
			return 0.50 * eJump * std::sqrt(std::max(0.0, ePost / peakE)) +
			       0.30 * oJump * std::sqrt(std::max(0.0, oPost / peakO)) +
			       0.20 * hJump * std::sqrt(std::max(0.0, hPost / peakH));
		};

		if (hi > lo && peakE > 1e-6 && peakO > 1e-6) {
			std::vector<double> score(hi - lo, 0.0);
			for (std::size_t i = lo; i < hi; ++i) {
				score[i - lo] = scoreAt(i);
			}
			const double best = *std::max_element(score.begin(), score.end());
			std::size_t bestIdx = lo;
			for (std::size_t j = 0; j < score.size(); ++j) {
				if (score[j] >= best * 0.995) {
					bestIdx = lo + j;
					break;
				}
			}

			float phase = 0.0f;
			const float bpm = EstimateBPM(onsets, kHop, a_cfg.bpm, phase);
			const float beatSec = 60.0f / bpm;
			float found = static_cast<float>(bestIdx) * kHop;
			bool aligned = false;

			// Snap to the nearest beat / bar boundary when the beat grid is
			// reliable. Bar boundaries get a bonus (the typical drop point).
			if (best > 1e-6 && duration > beatSec * 4.0f) {
				const float barSec = beatSec * 4.0f;
				float bestGrid = found;
				double bestGridScore = -1.0;
				for (float grid = phase; grid < duration - 2.0f; grid += beatSec * 0.5f) {
					if (grid < a_cfg.introMin || grid > std::min(a_cfg.introMax, duration * 0.75f)) {
						continue;
					}
					if (std::fabs(grid - found) > 0.12f) {
						continue;
					}
					const auto idx = static_cast<std::size_t>(grid / kHop);
					if (idx < pre || idx + post >= energy.size()) {
						continue;
					}
					const double barDist = std::fabs(std::fmod(grid + barSec * 0.5f, barSec) - barSec * 0.5f);
					const double bonus = barDist < 0.12f ? 1.20 : (barDist < beatSec * 0.12f ? 1.05 : 1.0);
					const double s = scoreAt(idx) * bonus;
					if (s > bestGridScore) {
						bestGridScore = s;
						bestGrid = grid;
					}
				}
				if (bestGridScore >= best * 0.75) {
					found = bestGrid;
					aligned = true;
				}
			}

			const auto idx = static_cast<std::size_t>(found / kHop);
			const double ePre = idx >= pre ? Avg(prefE, idx - pre, idx) : 0.0;
			const double ePost = idx + post <= energy.size() ? Avg(prefE, idx, idx + post) : 0.0;
			const double oPre = idx >= pre ? Avg(prefO, idx - pre, idx) : 0.0;
			const double oPost = idx + post <= onsets.size() ? Avg(prefO, idx, idx + post) : 0.0;
			// Accept only a real sustained step up in loudness or onset density.
			const bool sustained = (ePost >= ePre * 1.15 || oPost >= oPre * 1.35) &&
			                       ePost >= 0.20 * peakE;
			const float confidence = static_cast<float>(std::clamp(best / 1.5, 0.0, 1.0));
			if (sustained && confidence >= 0.18f) {
				cue.introEnd = std::clamp(found, 0.0f, std::max(0.0f, duration - 1.0f));
				cue.confidence = confidence;
				cue.detected = true;
				cue.beatAligned = aligned;
				if (a_cfg.autoBPM) {
					cue.bpm = bpm;
				}
			} else {
				spdlog::warn("[VictoryEncore] low-confidence intro cue ({:.2f}) for '{}', keeping fallback {:.2f}s",
					confidence, a_path, cue.introEnd);
				if (a_cfg.autoBPM) {
					cue.bpm = bpm;
				}
			}
		}
		cue.duration = duration;

		spdlog::info("[VictoryEncore] music cue '{}' [{}]: duration={:.2f}s introEnd={:.2f}s "
		             "bpm={:.0f} confidence={:.2f} beatAligned={}",
			a_path, cue.edid, cue.duration, cue.introEnd, cue.bpm,
			cue.confidence, cue.beatAligned);
	}
}
