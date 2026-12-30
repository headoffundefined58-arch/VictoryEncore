#pragma once

#include "LDACatalog.h"

namespace VE
{
	// Applies LDA:R facial.timeline.json (emotion/eyes/mouth morph clips) to the
	// performer's FaceGen animation data, synchronized to the song clock.
	class LDAFacialController
	{
	public:
		static LDAFacialController& Get();

		void Start(const FacialTrack* a_track);
		void Update(float a_musicTime, RE::Actor* a_actor);
		void Stop();

		[[nodiscard]] bool IsActive() const noexcept { return active; }

	private:
		LDAFacialController() = default;
		LDAFacialController(const LDAFacialController&) = delete;
		LDAFacialController& operator=(const LDAFacialController&) = delete;

		const FacialTrack* track{ nullptr };
		bool active{ false };
	};
}
