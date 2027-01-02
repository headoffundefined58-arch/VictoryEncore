#pragma once

namespace VE::ScreenReplay
{
	// Hooks IDXGISwapChain::Present and keeps a small ring buffer of the last
	// seconds of rendered frames (downscaled on the GPU, read back at 30 fps).
	// Safe to call once on the main thread; all failures disable the feature
	// quietly without affecting the game.
	void Install();

	// Freezes the most recent seconds of recorded frames as the kill-replay
	// clip and shows the dark screen + replay footage overlay until
	// EndIntroReplay() is called. a_introDuration is the intended span of the
	// intro (the clip is played in slow motion across it).
	void BeginIntroReplay(float a_introDuration);

	// Advances the replay playhead (seconds since the intro started).
	void SetIntroTime(float a_seconds);

	// Removes the overlay and resumes ring-buffer recording.
	void EndIntroReplay();

	// True when the capture pipeline is running (diagnostics).
	[[nodiscard]] bool Available();

	// Length in seconds of the frozen replay clip.
	[[nodiscard]] float ClipSeconds();
}
