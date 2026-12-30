#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace VE
{
	struct PlannedAction
	{
		std::size_t sourceIndex{ 0 };
		bool        finisher{ false };
	};

	struct ReplayPlan
	{
		std::vector<PlannedAction> actions{};
		std::vector<float>         startTimes{};  // seconds from song start
		float                      duration{ 0.0f };  // equals intro length
	};

	// Builds a kill-replay schedule whose total span is exactly a_introLength.
	// Finisher actions are distributed across the intro and the last triggered
	// finisher always lands in the final segment, right before the verse / dance.
	template <class T>
	ReplayPlan PlanIntroReplay(const std::vector<T>& a_captured,
		float a_introLength, bool a_finisherPriority,
		bool (*a_isFinisher)(const T&))
	{
		ReplayPlan out;
		out.duration = std::max(0.0f, a_introLength);
		if (a_captured.empty() || out.duration <= 0.01f) {
			return out;
		}

		std::vector<std::size_t> finishers;
		std::vector<std::size_t> attacks;
		for (std::size_t i = 0; i < a_captured.size(); ++i) {
			(a_isFinisher(a_captured[i]) ? finishers : attacks).push_back(i);
		}

		std::vector<std::size_t> ordered;
		if (!a_finisherPriority || finishers.empty()) {
			for (std::size_t i = 0; i < a_captured.size(); ++i) {
				ordered.push_back(i);
			}
		} else {
			std::size_t a = 0;
			for (std::size_t f = 0; f < finishers.size(); ++f) {
				const std::size_t remaining = attacks.size() - a;
				const std::size_t groupsLeft = finishers.size() - f;
				const std::size_t quota = groupsLeft == 1 ? remaining : remaining / groupsLeft;
				for (std::size_t k = 0; k < quota; ++k) {
					ordered.push_back(attacks[a++]);
				}
				ordered.push_back(finishers[f]);
			}
			while (a < attacks.size()) {
				ordered.push_back(attacks[a++]);
			}
		}
		constexpr std::size_t kMaxSegments = 64;
		if (ordered.size() > kMaxSegments) {
			ordered.erase(ordered.begin(), ordered.end() - kMaxSegments);
		}

		// Finisher replays get extra time so the killmove animation can resolve.
		float totalWeight = 0.0f;
		for (std::size_t src : ordered) {
			totalWeight += a_isFinisher(a_captured[src]) ? 1.6f : 1.0f;
		}
		out.actions.reserve(ordered.size());
		out.startTimes.reserve(ordered.size());
		float cursor = 0.0f;
		for (std::size_t src : ordered) {
			out.actions.push_back({ src, a_isFinisher(a_captured[src]) });
			out.startTimes.push_back(cursor);
			cursor += out.duration * (a_isFinisher(a_captured[src]) ? 1.6f : 1.0f) / totalWeight;
		}
		return out;
	}
}
