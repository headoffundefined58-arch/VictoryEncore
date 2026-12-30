#include "DanceLibrary.h"
#include "ReplayPlanner.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	int failures = 0;

	void Check(bool a_cond, const char* a_name)
	{
		if (a_cond) {
			std::printf("[    ok ] %s\n", a_name);
		} else {
			std::printf("[   FAIL] %s\n", a_name);
			++failures;
		}
	}

	struct Action
	{
		bool finisher;
	};

	bool IsFinisher(const Action& a_action)
	{
		return a_action.finisher;
	}
}

int main(int argc, char** argv)
{
	const std::string listPath = argc > 1
		? argv[1]
		: "data/SKSE/Plugins/VictoryEncore/FNIS_Lets_dance_again_List.txt";
	std::ifstream f(listPath);
	if (!f.is_open()) {
		std::printf("[   FAIL] cannot open FNIS list: %s\n", listPath.c_str());
		return 1;
	}
	const std::string text((std::istreambuf_iterator<char>(f)),
		std::istreambuf_iterator<char>());

	std::vector<VE::DanceEntry> entries;
	const bool parsed = VE::DanceLibrary::ParseGoroshiList(text, {}, entries);
	Check(parsed, "parse Goroshi LDA FNIS list");
	Check(entries.size() >= 160, "catalog has >= 160 lda dances");
	Check(entries.front().event == "lda001" && entries.front().hkx == "getupandmove.hkx",
		"lda001 maps to getupandmove.hkx");
	Check(entries.front().acyclic && entries.front().headTracking,
		"FNIS flags -a,h parsed");

	bool sorted = true;
	bool unique = true;
	for (std::size_t i = 1; i < entries.size(); ++i) {
		if (entries[i - 1].token >= entries[i].token) {
			sorted = false;
			unique = false;
		}
	}
	Check(sorted && unique, "dance tokens sorted and unique");

	// Replay schedule must span exactly the detected intro length regardless
	// of how many actions were captured or how many finishers occurred.
	const std::vector<float> intros = { 3.5f, 5.0f, 19.5f, 0.0f };
	const std::vector<std::vector<Action>> sets = {
		{},
		{ { false }, { false }, { true } },
		{ { true }, { false }, { true }, { false }, { true }, { false } },
		std::vector<Action>(100, { false }),
	};
	for (float intro : intros) {
		for (std::size_t s = 0; s < sets.size(); ++s) {
			const auto plan = VE::PlanIntroReplay(sets[s], intro, true, IsFinisher);
			const std::string tag = "intro=" + std::to_string(intro) +
				" set=" + std::to_string(s);
			if (sets[s].empty() || intro <= 0.01f) {
				Check(plan.actions.empty(), ("empty plan: " + tag).c_str());
				continue;
			}
			Check(plan.startTimes.size() == plan.actions.size(),
				("segment count matches: " + tag).c_str());
			Check(std::abs(plan.startTimes.front()) < 1e-4f,
				("first segment at 0: " + tag).c_str());
			Check(plan.startTimes.back() < intro,
				("last segment before intro end: " + tag).c_str());
			if (plan.startTimes.size() > 1) {
				bool monotonic = true;
				for (std::size_t i = 1; i < plan.startTimes.size(); ++i) {
					if (plan.startTimes[i] <= plan.startTimes[i - 1]) {
						monotonic = false;
					}
				}
				Check(monotonic, ("segment times monotonic: " + tag).c_str());
			}
			Check(plan.actions.size() <= 64,
				("segment count capped at 64: " + tag).c_str());
			const bool hasFinisher = plan.actions.back().finisher;
			bool capturedFinisher = false;
			for (const auto& a : sets[s]) {
				capturedFinisher = capturedFinisher || a.finisher;
			}
			Check(!capturedFinisher || hasFinisher,
				("finisher climax at intro end: " + tag).c_str());
		}
	}
	std::printf("%s (%d failures)\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
	return failures == 0 ? 0 : 1;
}
