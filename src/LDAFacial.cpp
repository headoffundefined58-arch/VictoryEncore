#include "PCH.h"

#include "LDAFacial.h"

namespace VE
{
	LDAFacialController& LDAFacialController::Get()
	{
		static LDAFacialController instance;
		return instance;
	}

	void LDAFacialController::Start(const FacialTrack* a_track)
	{
		Stop();
		track = a_track;
		active = track && track->Valid();
	}

	void LDAFacialController::Update(float a_musicTime, RE::Actor* a_actor)
	{
		if (!active || !a_actor) {
			return;
		}
		auto* character = static_cast<RE::Character*>(a_actor);
		auto* face = character ? character->GetFaceGenAnimationData() : nullptr;
		if (!face) {
			return;
		}
		float expr[32]{};
		float mod[32]{};
		float phon[32]{};
		track->Evaluate(a_musicTime, expr, mod, phon);
		for (int i = 0; i < 32; ++i) {
			if (static_cast<std::uint32_t>(i) < face->expressionKeyFrame.count) {
				face->expressionKeyFrame.SetValue(i, expr[i]);
			}
			if (static_cast<std::uint32_t>(i) < face->modifierKeyFrame.count) {
				face->modifierKeyFrame.SetValue(i, mod[i]);
			}
			if (static_cast<std::uint32_t>(i) < face->phenomeKeyFrame.count) {
				face->phenomeKeyFrame.SetValue(i, phon[i]);
			}
		}
	}

	void LDAFacialController::Stop()
	{
		if (auto* player = RE::PlayerCharacter::GetSingleton()) {
			if (auto* face = static_cast<RE::Character*>(player)->GetFaceGenAnimationData()) {
				for (int i = 0; i < 32; ++i) {
					if (static_cast<std::uint32_t>(i) < face->expressionKeyFrame.count) {
						face->expressionKeyFrame.SetValue(i, 0.0f);
					}
					if (static_cast<std::uint32_t>(i) < face->modifierKeyFrame.count) {
						face->modifierKeyFrame.SetValue(i, 0.0f);
					}
					if (static_cast<std::uint32_t>(i) < face->phenomeKeyFrame.count) {
						face->phenomeKeyFrame.SetValue(i, 0.0f);
					}
				}
				face->ClearExpressionOverride();
			}
		}
		track = nullptr;
		active = false;
	}
}
