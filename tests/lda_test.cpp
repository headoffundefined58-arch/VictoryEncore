#include "LDACatalog.h"
#include "ReplayPlanner.h"

#include <cmath>
#include <cstdio>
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
	const std::string root = argc > 1 ? argv[1] : "tests/fixtures/lda";
	const bool fullPackage = argc > 1;

	auto& catalog = VE::LDACatalog::Get();
	catalog.Load(root);
	const auto& songs = catalog.Entries();
	Check(songs.size() >= (fullPackage ? 90u : 1u), "LDA:R catalog song packages");
	Check(catalog.ByToken(10134021) != nullptr, "song token 10134021 found");

	bool unique = true;
	bool allAudio = true;
	for (std::size_t i = 1; i < songs.size(); ++i) {
		if (songs[i - 1].token >= songs[i].token) unique = false;
	}
	for (const auto& s : songs) {
		if (s.musicFile.empty() || s.duration <= 1.0f) allAudio = false;
	}
	Check(unique, "song tokens sorted and unique");
	Check(allAudio, "every song binds a music.wav and duration");

	const auto* song = catalog.ByToken(10134021);
	if (song) {
		const auto cam = catalog.LoadCamera(*song);
		Check(cam.Valid() && cam.samples.size() >= 3, "camera track loaded with samples");
		std::array<float, 3> pos{};
		std::array<float, 4> rot{};
		Check(cam.Sample(cam.duration * 0.5f, pos, rot), "camera sample at mid-song");
		const float qLen = std::sqrt(rot[0]*rot[0] + rot[1]*rot[1] + rot[2]*rot[2] + rot[3]*rot[3]);
		Check(std::abs(qLen - 1.0f) < 0.01f, "slerp quaternion stays normalized");
		const auto musicPath = catalog.MusicPath(*song);
		Check(!musicPath.empty() && musicPath.find(song->folder) != std::string::npos &&
			musicPath.find(song->musicFile) != std::string::npos,
			"music path resolves inside the song package");
		const auto facial = catalog.LoadFacial(*song);
		Check(facial.Valid(), "facial timeline loaded");
		float expr[32]{}, mod[32]{}, phon[32]{};
		facial.Evaluate(0.5f, expr, mod, phon);
		Check(expr[10] > 0.0f, "facial emotion segment evaluated at 0.5s");
		facial.Evaluate(9999.0f, expr, mod, phon);
		Check(expr[10] == 0.0f, "facial timeline ends cleanly");
	}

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
			Check(plan.actions.size() <= 64,
				("segment count capped at 64: " + tag).c_str());
			const bool hasFinisher = plan.actions.back().finisher;
			bool capturedFinisher = false;
			for (const auto& a : sets[s]) capturedFinisher = capturedFinisher || a.finisher;
			Check(!capturedFinisher || hasFinisher,
				("finisher climax at intro end: " + tag).c_str());
		}
	}
	std::printf("%s (%d failures)\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
	return failures == 0 ? 0 : 1;
}
