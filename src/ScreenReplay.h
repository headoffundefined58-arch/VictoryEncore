#pragma once

namespace VE::ScreenReplay
{
	// Hooks IDXGISwapChain::Present and keeps a small ring buffer of the last
	// seconds of rendered frames (downscaled on the GPU, read back at 30 fps).
	// Safe to call once on the main thread; all failures disable the feature
	// quietly without affecting the game.
	void Install();

	// QPC seconds — the same timebase the frame ring is stamped with.
	[[nodiscard]] double Now();

	// Marks the winning side's fatal blow (QPC timestamps). Only frames in
	// [a_start, a_end] become the intro replay: the lethal attack / killmove
	// itself, never the earlier fight. The render thread freezes the window as
	// soon as a_end has been recorded (or ClampPendingClip() cuts it short).
	void MarkFatalBlow(double a_start, double a_end, const char* a_label = nullptr);
	// Closes a pending fatal-blow window at the current time; call before the
	// scene is swapped (teleport / overlay) so no unrelated frames leak in.
	void ClampPendingClip();
	void ClearFatalBlow();

	// Starts the darkened intro overlay on the frozen fatal clip. The clip is
	// mapped onto the whole intro span: its playback duration equals
	// a_introDuration seconds (slowed down when it is shorter, trimmed from
	// the front when longer, never sped up).
	void BeginIntroReplay(float a_introDuration);

	// Advances the replay playhead (seconds since the intro started).
	void SetIntroTime(float a_seconds);

	// Removes the overlay and resumes ring-buffer recording.
	void EndIntroReplay();

	// True when the capture pipeline is running (diagnostics).
	[[nodiscard]] bool Available();

	// Length in seconds of the frozen replay clip (0 until it is frozen).
	[[nodiscard]] float ClipSeconds();
}
