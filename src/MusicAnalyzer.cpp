#include "PCH.h"

#include "MusicAnalyzer.h"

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

	struct MidSideAudio
	{
		std::vector<float> mid{};
		std::vector<float> side{};
		std::uint32_t      sampleRate{ 0 };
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

		out.sampleRate = sampleRate;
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
			const double weight = (bpm >= 100.0f && bpm <= 150.0f) ? 1.08 : 1.0;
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

	void MusicAnalyzer::Analyze(const std::string& a_path, const std::string& a_edid)
	{
		cue = MusicCue{};
		cue.file = a_path;
		cue.edid = a_edid;

		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			f.open("..\\" + a_path, std::ios::binary);
		}
		if (!f.is_open()) {
			spdlog::error("[VictoryEncore] music file not readable: '{}'", a_path);
			return;
		}
		const std::istreambuf_iterator<char> begin(f);
		const std::istreambuf_iterator<char> end;
		const std::vector<std::uint8_t> data(begin, end);

		const auto audio = DecodeWav(data);
		if (audio.mid.empty() || audio.sampleRate == 0) {
			spdlog::error("[VictoryEncore] not a supported PCM WAV: '{}'", a_path);
			return;
		}
		const float fs = static_cast<float>(audio.sampleRate);
		const float duration = static_cast<float>(audio.mid.size()) / fs;
		if (duration < 4.0f) {
			spdlog::warn("[VictoryEncore] music too short for state detection: '{}' ({:.2f}s)", a_path, duration);
			return;
		}

		// State model: intro = instrumental / no lead vocal; the intro ends when
		// vocal presence and the accompanying rhythmic content turn on. Vocals
		// are centered (mid channel) and concentrated in 300-3400 Hz, while
		// bass/percussion/side ambience are suppressed in that ratio.
		const double twoPi = 6.283185307179586;
		const double aHP = fs / (fs + twoPi * 300.0);
		const double bVocal = (twoPi * 3400.0) / (fs + twoPi * 3400.0);
		const double bLow = (twoPi * 250.0) / (fs + twoPi * 250.0);

		constexpr float kHop = 0.05f;
		const std::size_t hopSamples = std::max<std::size_t>(1, static_cast<std::size_t>(fs * kHop));

		std::vector<float> rms, midR, sideR, vocalR, lowR, hfR;
		const std::size_t hops = audio.mid.size() / hopSamples;
		rms.reserve(hops); midR.reserve(hops); sideR.reserve(hops);
		vocalR.reserve(hops); lowR.reserve(hops); hfR.reserve(hops);

		double hp = 0.0, prev = 0.0, vocalLP = 0.0, lowLP = 0.0;
		for (std::size_t h = 0; h < hops; ++h) {
			const std::size_t start = h * hopSamples;
			double sqMid = 0.0, sqSide = 0.0, sqVocal = 0.0, sqLow = 0.0, sqDiff = 0.0;
			for (std::size_t i = start; i < start + hopSamples; ++i) {
				const double m = audio.mid[i];
				const double s = audio.side[i];
				hp = aHP * (hp + m - prev);
				prev = m;
				vocalLP = (1.0 - bVocal) * vocalLP + bVocal * hp;
				lowLP = (1.0 - bLow) * lowLP + bLow * m;
				const double d = m - (i > 0 ? audio.mid[i - 1] : 0.0);
				sqMid += m * m;
				sqSide += s * s;
				sqVocal += vocalLP * vocalLP;
				sqLow += lowLP * lowLP;
				sqDiff += d * d;
			}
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
		std::vector<float> flux(rms.size(), 0.0f);
		for (std::size_t i = 1; i < rms.size(); ++i) {
			flux[i] = std::max(0.0f, rms[i] - rms[i - 1]);
		}
		const auto onsets = MovingAverage(flux, 2);

		const std::size_t n = rms.size();
		std::vector<float> presence(n, 0.0f);
		for (std::size_t i = 0; i < n; ++i) {
			const float vRatio = vocal[i] / (low[i] + 0.5f * side[i] + 0.005f);
			const float cRatio = mid[i] / (mid[i] + side[i] + 0.005f);
			presence[i] = vRatio * cRatio;
		}
		const auto vocalPresence = MovingAverage(presence, 7);

		const auto prefE = Prefix(energy);
		const auto prefV = Prefix(vocalPresence);
		const auto prefO = Prefix(onsets);
		const auto prefH = Prefix(bright);
		const float peakE = *std::max_element(energy.begin(), energy.end());
		const float peakV = *std::max_element(vocalPresence.begin(), vocalPresence.end());
		const float peakO = *std::max_element(onsets.begin(), onsets.end());
		if (peakE <= 1e-6 || peakV <= 1e-6 || peakO <= 1e-6) {
			spdlog::warn("[VictoryEncore] silent or featureless WAV: '{}'", a_path);
			return;
		}

		// Comparison windows only (~0.8s before vs ~1.4s after a candidate).
		// No hardcoded intro length and no search bounds in seconds.
		const std::size_t pre = std::max<std::size_t>(1, static_cast<std::size_t>(0.8f / kHop));
		const std::size_t post = std::max<std::size_t>(1, static_cast<std::size_t>(1.4f / kHop));
		const std::size_t lo = pre + 4;
		const std::size_t hi = n > post + 4 ? n - post - 4 : lo;
		if (hi <= lo) {
			spdlog::warn("[VictoryEncore] WAV too short for state detection: '{}'", a_path);
			return;
		}

		auto scoreAt = [&](std::size_t i) -> double {
			const double vPre = Avg(prefV, i - pre, i);
			const double vPost = Avg(prefV, i, i + post);
			const double ePre = Avg(prefE, i - pre, i);
			const double ePost = Avg(prefE, i, i + post);
			const double oPre = Avg(prefO, i - pre, i);
			const double oPost = Avg(prefO, i, i + post);
			const double vJump = std::max(0.0, (vPost - vPre) / (vPre + 0.05 * peakV));
			const double eJump = std::max(0.0, (ePost - ePre) / (ePre + 0.02 * peakE));
			const double oJump = std::max(0.0, (oPost - oPre) / (oPre + 0.05 * peakO));
			return 0.55 * vJump * std::sqrt(std::max(0.0, vPost / peakV)) +
			       0.25 * eJump * std::sqrt(std::max(0.0, ePost / peakE)) +
			       0.20 * oJump * std::sqrt(std::max(0.0, oPost / peakO));
		};

		double best = -1.0;
		std::size_t bestIdx = lo;
		for (std::size_t i = lo; i < hi; ++i) {
			const double s = scoreAt(i);
			if (s > best) {
				best = s;
				bestIdx = i;
			}
		}
		float found = static_cast<float>(bestIdx) * kHop;

		float phase = 0.0f;
		const float bpm = EstimateBPM(onsets, kHop, phase);
		bool aligned = false;

		// The intro ends with an audible cue ("明显的内容") just as the vocal
		// state turns on. Snap to the strongest onset within +/- 0.25 s of the
		// state transition so the dance starts on that exact hit.
		const std::size_t radius = 5;
		const std::size_t a = bestIdx > radius ? bestIdx - radius : 0;
		const std::size_t bIdx = std::min(hi, bestIdx + radius + 1);
		std::size_t peakIdx = bestIdx;
		for (std::size_t i = a; i < bIdx; ++i) {
			if (onsets[i] > onsets[peakIdx] && scoreAt(i) >= best * 0.80) {
				peakIdx = i;
			}
		}
		if (peakIdx != bestIdx && onsets[peakIdx] > 0.0f) {
			found = static_cast<float>(peakIdx) * kHop;
			aligned = true;
		}

		cue.introEnd = std::clamp(found, 0.5f, std::max(0.5f, duration - 0.5f));
		cue.duration = duration;
		cue.bpm = bpm;
		cue.confidence = static_cast<float>(std::clamp(best / 0.8, 0.0, 1.0));
		cue.beatAligned = aligned;
		cue.detected = true;

		spdlog::info("[VictoryEncore] vocal-state cue '{}' [{}]: duration={:.2f}s "
		             "introEnd={:.2f}s bpm={:.0f} confidence={:.2f} transition={:.2f}s cueHit={}",
			a_path, cue.edid, cue.duration, cue.introEnd, cue.bpm,
			cue.confidence, static_cast<float>(bestIdx) * kHop, aligned);
	}
}
