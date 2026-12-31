#ifndef VE_STANDALONE_LDA
#include "PCH.h"
#else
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

#include "LDACatalog.h"

#include "MusicAnalyzer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

namespace
{
	using json = nlohmann::json;

	std::string Str(const json& a_obj, const char* a_key)
	{
		const auto it = a_obj.find(a_key);
		if (it == a_obj.end() || !it->is_string()) {
			return {};
		}
		return it->get<std::string>();
	}

	float Num(const json& a_obj, const char* a_key, float a_default = 0.0f)
	{
		const auto it = a_obj.find(a_key);
		if (it == a_obj.end() || !it->is_number()) {
			return a_default;
		}
		return it->get<float>();
	}

	int Int(const json& a_obj, const char* a_key, int a_default = 0)
	{
		const auto it = a_obj.find(a_key);
		if (it == a_obj.end() || !it->is_number_integer()) {
			return a_default;
		}
		return it->get<int>();
	}

	json ReadJson(const std::filesystem::path& a_path)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f.is_open()) {
			return {};
		}
		try {
			return json::parse(f, nullptr, false);
		} catch (...) {
			return {};
		}
	}

	// Unity-style quaternion (x, y, z, w), normalized slerp.
	std::array<float, 4> Slerp(const std::array<float, 4>& a,
		const std::array<float, 4>& b, float t)
	{
		float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
		std::array<float, 4> end = b;
		if (dot < 0.0f) {
			dot = -dot;
			for (auto& v : end) v = -v;
		}
		if (dot > 0.9995f) {
			std::array<float, 4> out{};
			for (std::size_t i = 0; i < 4; ++i) {
				out[i] = a[i] + (end[i] - a[i]) * t;
			}
			const float len = std::sqrt(out[0]*out[0] + out[1]*out[1] + out[2]*out[2] + out[3]*out[3]);
			if (len > 1e-6f) {
				for (auto& v : out) v /= len;
			}
			return out;
		}
		const float theta = std::acos((std::clamp)(dot, -1.0f, 1.0f));
		const float sinTheta = std::sin(theta);
		const float w1 = std::sin((1.0f - t) * theta) / sinTheta;
		const float w2 = std::sin(t * theta) / sinTheta;
		return { a[0]*w1 + end[0]*w2, a[1]*w1 + end[1]*w2,
		         a[2]*w1 + end[2]*w2, a[3]*w1 + end[3]*w2 };
	}

	float Envelope(const VE::FacialSegment& s, float a_time)
	{
		if (a_time < s.start || a_time > s.end) {
			return 0.0f;
		}
		float env = s.gain;
		if (s.fadeIn > 0.0f) {
			env *= (std::min)(1.0f, (a_time - s.start) / s.fadeIn);
		}
		if (s.fadeOut > 0.0f) {
			env *= (std::min)(1.0f, (s.end - a_time) / s.fadeOut);
		}
		return (std::clamp)(env, 0.0f, 1.0f);
	}
}

namespace VE
{
	LDACatalog& LDACatalog::Get()
	{
		static LDACatalog instance;
		return instance;
	}

	void LDACatalog::Load(const std::string& a_root)
	{
		root = a_root;
		songs.clear();
		std::error_code ec;
		if (!std::filesystem::is_directory(root, ec)) {
			spdlog::warn("[VictoryEncore] LDA:R song directory not found: '{}'", root);
			return;
		}
		for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
			if (!entry.is_directory(ec)) {
				continue;
			}
			const auto name = entry.path().filename().string();
			if (name.rfind("DS_", 0) != 0) {
				continue;
			}
			const auto manifest = ReadJson(entry.path() / "song.json");
			if (manifest.is_discarded() || !manifest.is_object()) {
				continue;
			}
			LDASong song;
			song.token = Int(manifest, "token");
			song.title = Str(manifest, "title");
			if (song.title.empty()) {
				song.title = name;
			}
			song.duration = Num(manifest, "duration");
			song.packageKind = Str(manifest, "packageKind");
			song.folder = name;
			song.musicFile = Str(manifest, "music");
			song.cameraFile = Str(manifest, "cameraSamples");
			song.facialFile = Str(manifest, "facialTimeline");
			song.danceFemale = Str(manifest, "danceFemale");
			song.danceMale = Str(manifest, "danceMale");
			song.oarSubmod = Str(manifest, "oarSubmod");
			if (song.oarSubmod.empty()) {
				song.oarSubmod = "DS_" + std::to_string(song.token);
			}
			if (song.token <= 0 || song.duration <= 1.0f || song.musicFile.empty()) {
				continue;
			}
			songs.push_back(std::move(song));
		}
		std::sort(songs.begin(), songs.end(),
			[](const LDASong& a, const LDASong& b) { return a.token < b.token; });
		spdlog::info("[VictoryEncore] LDA:R catalog loaded: {} songs from '{}'", songs.size(), root);
	}

	const LDASong* LDACatalog::ByToken(int a_token) const noexcept
	{
		for (const auto& s : songs) {
			if (s.token == a_token) {
				return &s;
			}
		}
		return nullptr;
	}

	const LDASong* LDACatalog::PickRandom(int a_lastToken) const noexcept
	{
		if (songs.empty()) {
			return nullptr;
		}
		std::vector<const LDASong*> pool;
		pool.reserve(songs.size());
		for (const auto& s : songs) {
			if (s.token != a_lastToken) {
				pool.push_back(&s);
			}
		}
		if (pool.empty()) {
			return &songs.front();
		}
		static thread_local std::mt19937 rng{ std::random_device{}() };
		std::uniform_int_distribution<std::size_t> dist(0, pool.size() - 1);
		return pool[dist(rng)];
	}

	std::string LDACatalog::MusicPath(const LDASong& a_song) const
	{
		if (root.empty() || a_song.folder.empty() || a_song.musicFile.empty()) {
			return {};
		}
		return (std::filesystem::path(root) / a_song.folder / a_song.musicFile).string();
	}

	CameraTrack LDACatalog::LoadCamera(const LDASong& a_song) const
	{
		CameraTrack out;
		if (!a_song.HasCamera() || root.empty()) {
			return out;
		}
		const auto data = ReadJson(std::filesystem::path(root) / a_song.folder / a_song.cameraFile);
		if (data.is_discarded() || !data.is_object() || !data.contains("samples") ||
			!data["samples"].is_array()) {
			return out;
		}
		out.duration = Num(data, "duration", a_song.duration);
		out.fov = Num(data, "fov", 60.0f);
		out.heightOffset = Num(data, "heightOffset", 0.0f);
		out.yawDegrees = Num(data, "yawDegrees", 0.0f);
		out.bone = Str(data, "bone");
		out.forward = Str(data, "forward");
		const auto& arr = data["samples"];
		out.samples.reserve(arr.size());
		for (const auto& s : arr) {
			if (!s.is_object() || !s.contains("position") || !s.contains("rotation")) {
				continue;
			}
			CameraSample cs;
			cs.time = Num(s, "time");
			const auto& p = s["position"];
			const auto& r = s["rotation"];
			if (p.is_array() && p.size() == 3 && r.is_array() && r.size() == 4) {
				for (std::size_t i = 0; i < 3; ++i) cs.position[i] = p[i].get<float>();
				for (std::size_t i = 0; i < 4; ++i) cs.rotation[i] = r[i].get<float>();
				out.samples.push_back(cs);
			}
		}
		return out;
	}

	FacialTrack LDACatalog::LoadFacial(const LDASong& a_song) const
	{
		FacialTrack out;
		if (!a_song.HasFacial() || root.empty()) {
			return out;
		}
		const auto data = ReadJson(std::filesystem::path(root) / a_song.folder / a_song.facialFile);
		if (data.is_discarded() || !data.is_object() || !data.contains("segments") ||
			!data["segments"].is_array()) {
			return out;
		}
		for (const auto& s : data["segments"]) {
			if (!s.is_object() || !s.contains("morphs") || !s["morphs"].is_array()) {
				continue;
			}
			FacialSegment seg;
			seg.channel = Str(s, "channel");
			seg.start = Num(s, "start");
			seg.end = Num(s, "end");
			seg.gain = Num(s, "gain", 1.0f);
			seg.fadeIn = Num(s, "fadeIn", 0.0f);
			seg.fadeOut = Num(s, "fadeOut", 0.0f);
			for (const auto& m : s["morphs"]) {
				if (!m.is_object()) continue;
				FacialMorph morph;
				morph.id = Str(m, "Id");
				morph.strength = Num(m, "Strength");
				if (!morph.id.empty()) {
					seg.morphs.push_back(std::move(morph));
				}
			}
			if (!seg.morphs.empty() && seg.end > seg.start) {
				out.segments.push_back(std::move(seg));
			}
		}
		return out;
	}

	bool CameraTrack::Sample(float a_time, std::array<float, 3>& a_position,
		std::array<float, 4>& a_rotation) const noexcept
	{
		if (samples.empty()) {
			return false;
		}
		if (a_time <= samples.front().time) {
			a_position = samples.front().position;
			a_rotation = samples.front().rotation;
			return true;
		}
		if (a_time >= samples.back().time) {
			a_position = samples.back().position;
			a_rotation = samples.back().rotation;
			return true;
		}
		std::size_t lo = 0;
		std::size_t hi = samples.size() - 1;
		while (lo + 1 < hi) {
			const auto mid = (lo + hi) / 2;
			if (samples[mid].time <= a_time) lo = mid;
			else hi = mid;
		}
		const auto& a = samples[lo];
		const auto& b = samples[hi];
		const float span = b.time - a.time;
		const float t = span > 1e-6f ? (std::clamp)((a_time - a.time) / span, 0.0f, 1.0f) : 0.0f;
		for (std::size_t i = 0; i < 3; ++i) {
			a_position[i] = a.position[i] + (b.position[i] - a.position[i]) * t;
		}
		a_rotation = Slerp(a.rotation, b.rotation, t);
		return true;
	}

	void FacialTrack::Evaluate(float a_time, float a_expression[32], float a_modifier[32],
		float a_phoneme[32]) const noexcept
	{
		for (int i = 0; i < 32; ++i) {
			a_expression[i] = 0.0f;
			a_modifier[i] = 0.0f;
			a_phoneme[i] = 0.0f;
		}
		for (const auto& seg : segments) {
			const float env = Envelope(seg, a_time);
			if (env <= 0.0f) {
				continue;
			}
			float* target = nullptr;
			if (seg.channel == "emotion") target = a_expression;
			else if (seg.channel == "eyes") target = a_modifier;
			else if (seg.channel == "mouth") target = a_phoneme;
			if (!target) continue;
			for (const auto& m : seg.morphs) {
				const auto colon = m.id.find(':');
				if (colon == std::string::npos) continue;
				const auto idx_str = m.id.substr(colon + 1);
				int idx = -1;
				try {
					idx = std::stoi(idx_str);
				} catch (...) {
					continue;
				}
				if (idx < 0 || idx >= 32) continue;
				const float v = env * (std::clamp)(m.strength, 0.0f, 100.0f) / 100.0f;
				target[idx] = (std::max)(target[idx], v);
			}
		}
	}
}

namespace VE
{
	float LDACatalog::IntroSeconds(const LDASong& a_song, float a_fallback)
	{
		{
			std::scoped_lock lock(introMutex);
			if (const auto it = introCache.find(a_song.token); it != introCache.end()) {
				const float v = it->second;
				return v > 0.01f ? v : a_fallback;
			}
		}
		float intro = 0.0f;
		try {
			const auto path = MusicPath(a_song);
			MusicAnalyzer::Get().Analyze(path, a_song.oarSubmod);
			const auto cue = MusicAnalyzer::Get().Cue();
			if (cue.detected && cue.introEnd > 0.01f && cue.introEnd < a_song.duration - 0.25f) {
				intro = cue.introEnd;
			}
		} catch (...) {
			intro = 0.0f;
		}
		std::scoped_lock lock(introMutex);
		introCache[a_song.token] = intro;
		return intro > 0.01f ? intro : a_fallback;
	}

	void LDACatalog::WarmIntroCache()
	{
		static std::atomic<bool> warmed{ false };
		if (warmed.exchange(true)) return;
		if (songs.empty()) return;
		std::thread([this]() {
			for (const auto& song : songs) {
				{
					std::scoped_lock lock(introMutex);
					if (introCache.count(song.token)) continue;
				}
				IntroSeconds(song, 0.0f);
			}
			std::scoped_lock lock(introMutex);
			spdlog::info("[VictoryEncore] song intro cache warmed: {}/{} analyzed, {} with detected intro",
				introCache.size(), songs.size(),
				std::count_if(introCache.begin(), introCache.end(),
					[](const auto& kv) { return kv.second > 0.01f; }));
		}).detach();
	}
}
