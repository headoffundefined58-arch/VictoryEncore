// Route A SMF 3.x integration: the only TU resolving ImGui exports via
// GetProcAddress. No ImGui library is compiled or linked into this plugin.
#include "SMFMenu.h"

#include "DanceLibrary.h"
#include "I18n.h"
#include "MusicAnalyzer.h"
#include "MusicCatalog.h"
#include "Platform.h"
#include "Settings.h"
#include "Showcase.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace VE
{
	namespace SMFMenu
	{
		namespace
		{
			using namespace VE::I18n;

			struct Vec2 { float x, y; };

			using RenderFn = void(__stdcall*)();

			struct Api
			{
				void (*text)(const char*, ...) = nullptr;                    // igText
				void (*textUnformatted)(const char*, const char*) = nullptr; // igTextUnformatted
				bool (*checkbox)(const char*, bool*) = nullptr;              // igCheckbox
				bool (*beginCombo)(const char*, const char*, int) = nullptr; // igBeginCombo
				void (*endCombo)() = nullptr;                                // igEndCombo
				bool (*selectable)(const char*, bool, int, Vec2) = nullptr; // igSelectable_Bool
				bool (*button)(const char*, Vec2) = nullptr;                 // igButton
				void (*sameLine)(float, float) = nullptr;                    // igSameLine
				void (*separatorText)(const char*) = nullptr;                // igSeparatorText
				void (*separator)() = nullptr;                               // igSeparator
				void (*pushTextWrapPos)(float) = nullptr;
				void (*popTextWrapPos)() = nullptr;
				void (*setNextWindowPos)(Vec2, int, Vec2) = nullptr;         // igSetNextWindowPos
				void (*setNextWindowSize)(Vec2, int) = nullptr;              // igSetNextWindowSize
				void (*getWindowSize)(Vec2*) = nullptr;                      // igGetWindowSize
				void (*setCursorPos)(Vec2) = nullptr;                        // igSetCursorPos
				bool (*begin)(const char*, bool*, int) = nullptr;            // igBegin
				void (*end)() = nullptr;                                     // igEnd
				void* (*getWindowDrawList)() = nullptr;                      // igGetWindowDrawList

				void (*addSectionItem)(const char*, RenderFn) = nullptr;     // AddSectionItem
				std::int64_t (*registerHud)(RenderFn) = nullptr;             // RegisterHudElement
				void (*unregisterHud)(std::int64_t) = nullptr;               // UnregisterHudElement
				bool (*blockingWindowOpen)() = nullptr;                      // IsAnyBlockingWindowOpened
				float (*getVersion)() = nullptr;                             // GetMenuFrameworkVersion

				[[nodiscard]] bool Ready() const noexcept
				{
					return text && textUnformatted && checkbox && beginCombo && endCombo &&
					       selectable && button && separatorText && begin && end &&
					       addSectionItem && registerHud;
				}
			};

			Api                  g_api{};
			bool                 g_registered{ false };
			std::int64_t         g_hudId{ 0 };
			std::atomic<bool>    g_dirty{ false };

			// Long-press Space song wheel state.
			bool                 g_spacePrev{ false };
			bool                 g_wheelOpen{ false };
			std::int64_t         g_spaceDownAt{ 0 };
			int                  g_wheelHover{ -1 };
			int                  g_previewDanceIndex{ 0 };

			constexpr std::int64_t kHoldMS = 320;
			constexpr float        kWheelRadius = 195.0f;

			template <class T>
			T Resolve(const char* a_name)
			{
				static HMODULE mod = ::GetModuleHandleW(L"SKSEMenuFramework");
				if (!mod) return nullptr;
				return reinterpret_cast<T>(::GetProcAddress(mod, a_name));
			}

			bool Bind(Api& a_api)
			{
				if (!::GetModuleHandleW(L"SKSEMenuFramework")) return false;
				a_api.text             = Resolve<decltype(Api::text)>("igText");
				a_api.textUnformatted  = Resolve<decltype(Api::textUnformatted)>("igTextUnformatted");
				a_api.checkbox         = Resolve<decltype(Api::checkbox)>("igCheckbox");
				a_api.beginCombo       = Resolve<decltype(Api::beginCombo)>("igBeginCombo");
				a_api.endCombo         = Resolve<decltype(Api::endCombo)>("igEndCombo");
				a_api.selectable       = Resolve<decltype(Api::selectable)>("igSelectable_Bool");
				a_api.button           = Resolve<decltype(Api::button)>("igButton");
				a_api.sameLine         = Resolve<decltype(Api::sameLine)>("igSameLine");
				a_api.separatorText    = Resolve<decltype(Api::separatorText)>("igSeparatorText");
				a_api.separator        = Resolve<decltype(Api::separator)>("igSeparator");
				a_api.pushTextWrapPos  = Resolve<decltype(Api::pushTextWrapPos)>("igPushTextWrapPos");
				a_api.popTextWrapPos   = Resolve<decltype(Api::popTextWrapPos)>("igPopTextWrapPos");
				a_api.setNextWindowPos = Resolve<decltype(Api::setNextWindowPos)>("igSetNextWindowPos");
				a_api.setNextWindowSize= Resolve<decltype(Api::setNextWindowSize)>("igSetNextWindowSize");
				a_api.getWindowSize    = Resolve<decltype(Api::getWindowSize)>("igGetWindowSize");
				a_api.setCursorPos     = Resolve<decltype(Api::setCursorPos)>("igSetCursorPos");
				a_api.begin            = Resolve<decltype(Api::begin)>("igBegin");
				a_api.end              = Resolve<decltype(Api::end)>("igEnd");
				a_api.getWindowDrawList= Resolve<decltype(Api::getWindowDrawList)>("igGetWindowDrawList");
				a_api.addSectionItem   = Resolve<decltype(Api::addSectionItem)>("AddSectionItem");
				a_api.registerHud      = Resolve<decltype(Api::registerHud)>("RegisterHudElement");
				a_api.unregisterHud    = Resolve<decltype(Api::unregisterHud)>("UnregisterHudElement");
				a_api.blockingWindowOpen = Resolve<decltype(Api::blockingWindowOpen)>("IsAnyBlockingWindowOpened");
				a_api.getVersion       = Resolve<decltype(Api::getVersion)>("GetMenuFrameworkVersion");
				return a_api.Ready();
			}

			void MarkDirty()
			{
				g_dirty.store(true, std::memory_order_relaxed);
			}

			std::int64_t NowMS()
			{
				return std::chrono::duration_cast<std::chrono::milliseconds>(
					std::chrono::steady_clock::now().time_since_epoch()).count();
			}

			std::string StripExt(const std::string& a_name)
			{
				const auto dot = a_name.find_last_of('.');
				return dot == std::string::npos ? a_name : a_name.substr(0, dot);
			}

			void SelectTrack(std::size_t a_index)
			{
				auto& cfg = Settings::Mutable();
				const auto& tracks = MusicCatalog::Get().Tracks();
				if (a_index >= tracks.size()) return;
				const auto& t = tracks[a_index];
				cfg.musicTrack = t.name;
				if (!t.edid.empty()) {
					cfg.musicSound = t.edid;
					cfg.musicFile = t.path;
				} else {
					cfg.musicSound = "VE_ShowcaseMusic";
					cfg.musicFile = t.path;
				}
				cfg.musicDuration = t.cue.duration;
				if (t.cue.detected) {
					cfg.introDuration = t.cue.introEnd;
				}
				Showcase::Get().OnSettingsChanged();
				MarkDirty();
			}

			int LanguageIndex()
			{
				const auto& langs = AvailableLanguages();
				const auto& want = Settings::Get().menuLanguage;
				if (want.empty()) return 0;
				for (std::size_t i = 0; i < langs.size(); ++i) {
					if (langs[i] == want) return static_cast<int>(i) + 1;
				}
				return 0;
			}

			bool HasPartner(const std::string& a_name)
			{
				const auto& list = Settings::Get().dancePartners;
				return std::find(list.begin(), list.end(), a_name) != list.end();
			}

			void __stdcall RenderPage()
			{
				try {
					if (!g_api.Ready()) return;
					auto& cfg = Settings::Mutable();
					const auto& tracks = MusicCatalog::Get().Tracks();

					// Language dropdown (Cinemacam-compatible JSON translations).
					const std::string skyrimLabel =
						std::string(T(Str::SkyrimLanguage)) + " (" + SkyrimLanguage() + ")";
					const std::string preview = cfg.menuLanguage.empty()
						? skyrimLabel : cfg.menuLanguage;
					if (g_api.beginCombo("##ve_language", preview.c_str(), 0)) {
						if (g_api.selectable(skyrimLabel.c_str(), cfg.menuLanguage.empty(), 0, Vec2{ 0.0f, 0.0f })) {
							cfg.menuLanguage.clear();
							LoadTranslations();
							MarkDirty();
						}
						const auto& langs = AvailableLanguages();
						for (std::size_t i = 0; i < langs.size(); ++i) {
							const bool sel = cfg.menuLanguage == langs[i];
							const std::string id = langs[i] + "##ve_lang_" + std::to_string(i);
							if (g_api.selectable(id.c_str(), sel, 0, Vec2{ 0.0f, 0.0f })) {
								cfg.menuLanguage = langs[i];
								LoadTranslations();
								MarkDirty();
							}
						}
						g_api.endCombo();
					}
					g_api.separator();
					if (g_api.checkbox(T(Str::PlayerVictory), &cfg.playerVictory)) MarkDirty();
					if (g_api.checkbox(T(Str::FollowerVictory), &cfg.followerVictory)) MarkDirty();
					if (g_api.checkbox(T(Str::NpcVictory), &cfg.npcVictory)) MarkDirty();

					if (g_api.checkbox(T(Str::DanceWithFollowers), &cfg.danceWithFollowers)) MarkDirty();
					if (cfg.danceWithFollowers) {
						const auto followers = Showcase::Get().GetFollowerNames();
						if (followers.empty()) {
							g_api.textUnformatted(T(Str::NoFollowers), nullptr);
						} else {
							for (std::size_t i = 0; i < followers.size(); ++i) {
								bool on = HasPartner(followers[i]);
								const std::string label = followers[i] + "##ve_partner_" + std::to_string(i);
								if (g_api.checkbox(label.c_str(), &on)) {
									auto& list = Settings::Mutable().dancePartners;
									if (on) {
										if (!HasPartner(followers[i])) list.push_back(followers[i]);
									} else {
										list.erase(std::remove(list.begin(), list.end(), followers[i]), list.end());
									}
									MarkDirty();
								}
							}
						}
					}

					g_api.separatorText(T(Str::MusicList));
					for (std::size_t i = 0; i < tracks.size(); ++i) {
						const std::string stem = StripExt(tracks[i].name);
						const std::string label = stem + "##ve_track_" + std::to_string(i);
						bool sel = cfg.musicTrack == tracks[i].name ||
						           (cfg.musicTrack.empty() && tracks[i].name == "showcase.wav");
						if (g_api.selectable(label.c_str(), sel, 0, Vec2{ 0.0f, 0.0f })) {
							SelectTrack(i);
						}
					}

					if (g_api.checkbox(T(Str::SongWheel), &cfg.songWheel)) MarkDirty();
					if (cfg.songWheel) {
						g_api.pushTextWrapPos(0.0f);
						g_api.textUnformatted(T(Str::SongWheelHint), nullptr);
						g_api.popTextWrapPos();
					}

					const auto& dances = DanceLibrary::Get().Entries();
					if (!dances.empty()) {
						g_api.separatorText(T(Str::DancePreview));
						if (g_previewDanceIndex < 0 ||
							g_previewDanceIndex >= static_cast<int>(dances.size())) {
							g_previewDanceIndex = 0;
						}
						const std::string preview = dances[g_previewDanceIndex].title;
						if (g_api.beginCombo("##ve_dance_preview", preview.c_str(), 0)) {
							for (std::size_t i = 0; i < dances.size(); ++i) {
								const std::string label = dances[i].title +
									"##ve_dance_" + std::to_string(i);
								if (g_api.selectable(label.c_str(),
										static_cast<int>(i) == g_previewDanceIndex,
										0, Vec2{ 0.0f, 0.0f })) {
									g_previewDanceIndex = static_cast<int>(i);
								}
							}
							g_api.endCombo();
						}
						const bool previewing = Showcase::Get().IsPreviewing();
						if (g_api.button(previewing ? T(Str::StopPreview) : T(Str::PreviewDance),
								Vec2{ 140.0f, 0.0f })) {
							if (previewing) {
								Showcase::Get().StopPreview();
							} else {
								Showcase::Get().PreviewDance(dances[g_previewDanceIndex].token);
							}
						}
					}
				} catch (...) {
					// Never let an exception escape into SMF's ImGui frame.
				}
			}

			void __stdcall RenderWheel()
			{
				try {
					if (!g_api.Ready() || !g_registered) return;
					if (g_api.blockingWindowOpen && g_api.blockingWindowOpen()) {
						g_wheelOpen = false;
						return;
					}
					const auto& cfg = Settings::Get();
					const bool down = Platform::IsKeyDown(VK_SPACE);
					const std::int64_t now = NowMS();

					if (down && !g_spacePrev) {
						g_spaceDownAt = now;
					}
					if (!down && g_spacePrev) {
						if (g_wheelOpen && g_wheelHover >= 0) {
							SelectTrack(static_cast<std::size_t>(g_wheelHover));
						}
						g_wheelOpen = false;
						g_wheelHover = -1;
					}
					g_spacePrev = down;

					if (!cfg.songWheel || !down || now - g_spaceDownAt < kHoldMS) {
						g_wheelOpen = false;
						return;
					}
					if (Platform::IsKeyDown(VK_ESCAPE)) {
						g_wheelOpen = false;
						return;
					}
					const auto& tracks = MusicCatalog::Get().Tracks();
					if (tracks.empty()) return;

					g_wheelOpen = true;
					const int cx = ::GetSystemMetrics(SM_CXSCREEN) / 2;
					const int cy = ::GetSystemMetrics(SM_CYSCREEN) / 2;
					POINT mouse{ 0, 0 };
					::GetCursorPos(&mouse);
					const float dx = static_cast<float>(mouse.x - cx);
					const float dy = static_cast<float>(mouse.y - cy);
					const float dist = std::sqrt(dx * dx + dy * dy);
					const float count = static_cast<float>(tracks.size());
					g_wheelHover = -1;
					if (dist > 55.0f && dist < kWheelRadius + 120.0f) {
						float angle = std::atan2(dy, dx) + 1.57079632679f;  // start at 12 o'clock
						while (angle < 0.0f) angle += 6.28318530718f;
						angle = std::fmod(angle, 6.28318530718f);
						g_wheelHover = static_cast<int>(angle / (6.28318530718f / count)) % tracks.size();
					}

					// ImGui window flags: NoDecoration(4)|NoMove(2)|NoResize(8)|NoSavedSettings(1024).
					constexpr int kFlags = 4 | 2 | 8 | 1024;
					g_api.setNextWindowPos(Vec2{ static_cast<float>(cx), static_cast<float>(cy) }, 1, Vec2{ 0.5f, 0.5f });
					g_api.setNextWindowSize(Vec2{ 520.0f, 520.0f }, 1);
					if (g_api.begin("##VE_SongWheel", nullptr, kFlags)) {
						Vec2 winSize{ 520.0f, 520.0f };
						if (g_api.getWindowSize) g_api.getWindowSize(&winSize);
						const Vec2 center{ winSize.x * 0.5f, winSize.y * 0.5f };
						if (g_api.getWindowDrawList) {
							using AddCircleFn = void (*)(void*, Vec2, float, std::uint32_t, int);
							static const auto addCircle = Resolve<AddCircleFn>("ImDrawList_AddCircleFilled");
							if (addCircle) {
								addCircle(g_api.getWindowDrawList(), center,
									kWheelRadius, 0xAA101018u, 48);
							}
						}
						for (std::size_t i = 0; i < tracks.size(); ++i) {
							const float angle = -1.57079632679f +
								static_cast<float>(i) * 6.28318530718f / count;
							const Vec2 pos{ center.x + std::cos(angle) * kWheelRadius * 0.80f,
							                center.y + std::sin(angle) * kWheelRadius * 0.80f };
							g_api.setCursorPos(Vec2{ pos.x - 55.0f, pos.y - 12.0f });
							if (static_cast<int>(i) == g_wheelHover) {
								const std::string hoverLabel = "> " + StripExt(tracks[i].name);
								g_api.button(hoverLabel.c_str(), Vec2{ 110.0f, 24.0f });
							} else {
								g_api.button(StripExt(tracks[i].name).c_str(), Vec2{ 110.0f, 24.0f });
							}
						}
						g_api.end();
					}
				} catch (...) {
				}
			}
		}

		bool Register()
		{
			if (!Bind(g_api)) {
				spdlog::warn("[VictoryEncore] SKSE Menu Framework not available; running without menu");
				return false;
			}
			LoadTranslations();
			if (g_api.getVersion) {
				volatile float v = g_api.getVersion();
				(void)v;
			}
			// Neutral fixed path; language switching only changes labels.
			g_api.addSectionItem("VictoryEncore/Settings", &RenderPage);
			g_hudId = g_api.registerHud(&RenderWheel);
			g_registered = true;
			spdlog::info("[VictoryEncore] SMF menu registered (lang='{}' skyrim='{}' hud={})",
				ActiveLanguageName(), SkyrimLanguage(), g_hudId);
			return true;
		}

		void FlushIfDirty()
		{
			if (!g_registered || !g_dirty.exchange(false, std::memory_order_relaxed)) {
				return;
			}
			try {
				Settings::Save();
				Showcase::Get().OnSettingsChanged();
			} catch (...) {
				spdlog::warn("[VictoryEncore] failed to auto-save settings");
			}
		}

		void Unregister()
		{
			if (g_hudId && g_api.unregisterHud) {
				g_api.unregisterHud(g_hudId);
				g_hudId = 0;
			}
			g_registered = false;
			g_api = Api{};
		}
	}
}
