// Route A SMF 3.x integration: the only TU resolving ImGui exports via
// GetProcAddress. No ImGui library is compiled or linked into this plugin.
#include "SMFMenu.h"

#include "DanceLibrary.h"
#include "I18n.h"
#include "MusicAnalyzer.h"
#include "MusicCatalog.h"
#include "Settings.h"
#include "Showcase.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

namespace VE
{
	namespace SMFMenu
	{
		namespace
		{
			using namespace VE::I18n;

			struct Vec2 { float x, y; };
			struct Vec4 { float x, y, z, w; };

			using RenderFn = void(__stdcall*)();

			struct Api
			{
				void (*text)(const char*, ...) = nullptr;                    // igText
				void (*textUnformatted)(const char*, const char*) = nullptr; // igTextUnformatted
				bool (*checkbox)(const char*, bool*) = nullptr;              // igCheckbox
				bool (*radioButton)(const char*, int*, int) = nullptr;       // igRadioButton_IntPtr
				bool (*button)(const char*, Vec2) = nullptr;                 // igButton
				bool (*smallButton)(const char*, Vec2) = nullptr;            // igSmallButton
				bool (*sliderFloat)(const char*, float*, float, float, const char*, int) = nullptr;
				bool (*sliderInt)(const char*, int*, int, int, const char*, int) = nullptr;
				void (*sameLine)(float, float) = nullptr;
				void (*separatorText)(const char*) = nullptr;
				void (*separator)() = nullptr;
				void (*setItemWidth)(float) = nullptr;                       // igSetNextItemWidth
				void (*pushTextWrapPos)(float) = nullptr;
				void (*popTextWrapPos)() = nullptr;
				void (*pushID)(const char*) = nullptr;
				void (*popID)() = nullptr;

				void (*addSectionItem)(const char*, RenderFn) = nullptr;      // AddSectionItem
				float (*getVersion)() = nullptr;                              // GetMenuFrameworkVersion

				[[nodiscard]] bool Ready() const noexcept
				{
					return text && checkbox && radioButton && button && smallButton &&
					       sliderFloat && sliderInt && sameLine && separatorText &&
					       setItemWidth && addSectionItem;
				}
			};

			Api                  g_api{};
			bool                 g_registered{ false };
			std::atomic<bool>    g_dirty{ false };
			std::int64_t         g_saveNoticeAt{ 0 };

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
				a_api.text           = Resolve<decltype(Api::text)>("igText");
				a_api.textUnformatted = Resolve<decltype(Api::textUnformatted)>("igTextUnformatted");
				a_api.checkbox       = Resolve<decltype(Api::checkbox)>("igCheckbox");
				a_api.radioButton    = Resolve<decltype(Api::radioButton)>("igRadioButton_IntPtr");
				a_api.button         = Resolve<decltype(Api::button)>("igButton");
				a_api.smallButton    = Resolve<decltype(Api::smallButton)>("igSmallButton");
				a_api.sliderFloat    = Resolve<decltype(Api::sliderFloat)>("igSliderFloat");
				a_api.sliderInt      = Resolve<decltype(Api::sliderInt)>("igSliderInt");
				a_api.sameLine       = Resolve<decltype(Api::sameLine)>("igSameLine");
				a_api.separatorText  = Resolve<decltype(Api::separatorText)>("igSeparatorText");
				a_api.separator      = Resolve<decltype(Api::separator)>("igSeparator");
				a_api.setItemWidth   = Resolve<decltype(Api::setItemWidth)>("igSetNextItemWidth");
				a_api.pushTextWrapPos = Resolve<decltype(Api::pushTextWrapPos)>("igPushTextWrapPos");
				a_api.popTextWrapPos = Resolve<decltype(Api::popTextWrapPos)>("igPopTextWrapPos");
				a_api.pushID         = Resolve<decltype(Api::pushID)>("igPushID_Str");
				a_api.popID          = Resolve<decltype(Api::popID)>("igPopID");
				a_api.addSectionItem = Resolve<decltype(Api::addSectionItem)>("AddSectionItem");
				a_api.getVersion     = Resolve<decltype(Api::getVersion)>("GetMenuFrameworkVersion");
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

			void CycleTrack(int a_step)
			{
				auto& cfg = Settings::Mutable();
				const auto& tracks = MusicCatalog::Get().Tracks();
				if (tracks.empty()) {
					return;
				}
				std::size_t idx = MusicCatalog::Get().IndexOf(cfg.musicTrack);
				idx = (idx + tracks.size() + static_cast<std::size_t>(a_step)) % tracks.size();
				const auto& t = tracks[idx];
				cfg.musicTrack = t.name;
				if (!t.edid.empty()) {
					cfg.musicSound = t.edid;
					cfg.musicFile = t.path;
				}
				cfg.musicDuration = t.cue.duration;
				if (t.cue.detected) {
					cfg.introDuration = t.cue.introEnd;
				}
				Showcase::Get().OnSettingsChanged();
				MarkDirty();
			}

			int DanceIndexFromToken(int a_token)
			{
				if (a_token <= 0) return 0;
				const auto& entries = DanceLibrary::Get().Entries();
				for (std::size_t i = 0; i < entries.size(); ++i) {
					if (entries[i].token == a_token) return static_cast<int>(i) + 1;
				}
				return 0;
			}

			void __stdcall RenderPage()
			{
				try {
					if (!g_api.Ready()) return;
					auto& cfg = Settings::Mutable();
					const auto& cue = MusicAnalyzer::Get().Cue();

					g_api.setItemWidth(240.0f);
					g_api.separatorText(T(Str::Title));

					// Language selector: fixed section path, live string switch.
					g_api.pushTextWrapPos(0.0f);
					g_api.text("%s", T(Str::Language));
					g_api.popTextWrapPos();
					if (g_api.radioButton("##ve_lang_default", &cfg.menuLanguage, 0)) MarkDirty();
					g_api.sameLine(0.0f, -1.0f);
					g_api.text("%s", T(Str::LangDefault));
					if (g_api.radioButton("##ve_lang_zh", &cfg.menuLanguage, 1)) MarkDirty();
					g_api.sameLine(0.0f, -1.0f);
					g_api.text("%s", T(Str::LangChinese));
					if (g_api.radioButton("##ve_lang_en", &cfg.menuLanguage, 2)) MarkDirty();
					g_api.sameLine(0.0f, -1.0f);
					g_api.text("%s", T(Str::LangEnglish));

					g_api.separator();
					if (g_api.checkbox(T(Str::Enabled), &cfg.enabled)) MarkDirty();
					if (g_api.checkbox(T(Str::Followers), &cfg.includeFollowers)) MarkDirty();
					if (g_api.checkbox(T(Str::KillerShowcase), &cfg.killerVictoryShowcase)) MarkDirty();

					g_api.separatorText(T(Str::Music));
					g_api.pushTextWrapPos(0.0f);
					g_api.text("%s", T(Str::Track));
					g_api.popTextWrapPos();
					g_api.sameLine(0.0f, -1.0f);
					if (g_api.smallButton("<##ve_prev", Vec2{ 0.0f, 0.0f })) CycleTrack(-1);
					g_api.sameLine(0.0f, -1.0f);
					const char* trackName = cfg.musicTrack.empty() ? "showcase.wav" : cfg.musicTrack.c_str();
					g_api.textUnformatted(trackName, nullptr);
					g_api.sameLine(0.0f, -1.0f);
					if (g_api.smallButton(">##ve_next", Vec2{ 0.0f, 0.0f })) CycleTrack(1);

					g_api.pushTextWrapPos(0.0f);
					if (cue.detected) {
						g_api.text(T(Str::DetectInfo), cue.introEnd, cue.duration, cue.bpm, cue.confidence);
					} else if (!cue.edid.empty()) {
						g_api.text("%s (%s)", T(Str::TrackHint), cue.edid.c_str());
					}
					g_api.popTextWrapPos();

					if (g_api.checkbox(T(Str::AutoIntro), &cfg.autoDetectIntro)) MarkDirty();
					if (g_api.sliderFloat(T(Str::IntroFallback), &cfg.introDuration, 1.0f, 90.0f, "%.1f", 0)) MarkDirty();
					if (g_api.sliderFloat(T(Str::IntroMin), &cfg.introMin, 0.0f, 30.0f, "%.1f", 0)) MarkDirty();
					if (g_api.sliderFloat(T(Str::IntroMax), &cfg.introMax, cfg.introMin + 1.0f, 120.0f, "%.1f", 0)) MarkDirty();
					if (g_api.checkbox(T(Str::AutoBPM), &cfg.autoBPM)) MarkDirty();
					if (g_api.sliderFloat(T(Str::Volume), &cfg.musicVolume, 0.0f, 1.0f, "%.2f", 0)) MarkDirty();
					if (g_api.smallButton(T(Str::Rescan), Vec2{ 0.0f, 0.0f })) {
						MusicCatalog::Get().Refresh(cfg);
						MusicCatalog::Get().Select(cfg.musicTrack, cfg);
						MarkDirty();
					}

					g_api.separatorText(T(Str::Showcase));
					if (g_api.sliderFloat(T(Str::SegmentDuration), &cfg.killSegmentDuration, 0.4f, 5.0f, "%.1f", 0)) MarkDirty();
					if (g_api.checkbox(T(Str::Transitions), &cfg.segmentTransitions)) MarkDirty();
					if (g_api.sliderFloat(T(Str::BeatShake), &cfg.beatShakeStrength, 0.0f, 1.5f, "%.2f", 0)) MarkDirty();
					if (g_api.sliderFloat(T(Str::DollyZoom), &cfg.dollyZoomStrength, 0.0f, 2.0f, "%.2f", 0)) MarkDirty();
					if (g_api.sliderFloat(T(Str::OrbitSpeed), &cfg.cameraOrbitSpeed, 0.0f, 60.0f, "%.1f", 0)) MarkDirty();
					if (g_api.sliderInt(T(Str::EncoreKey), &cfg.encoreKey, 0x70, 0x87, "0x%X", 0)) MarkDirty();

					g_api.separatorText(T(Str::Dance));
					if (g_api.checkbox(T(Str::UseCatalog), &cfg.useCatalogDance)) MarkDirty();
					int danceIndex = DanceIndexFromToken(cfg.danceToken);
					const int maxIndex = static_cast<int>(DanceLibrary::Get().Entries().size());
					g_api.pushTextWrapPos(0.0f);
					g_api.text("%s", T(Str::RandomDance));
					g_api.popTextWrapPos();
					if (g_api.sliderInt(T(Str::DanceChoice), &danceIndex, 0, maxIndex, "%d", 0)) {
						const auto& entries = DanceLibrary::Get().Entries();
						cfg.danceToken = (danceIndex > 0 && danceIndex <= maxIndex)
							? entries[static_cast<std::size_t>(danceIndex - 1)].token : 0;
						MarkDirty();
					}

					if (g_api.button(T(Str::Save), Vec2{ 180.0f, 0.0f })) {
						Settings::Save();
						Showcase::Get().OnSettingsChanged();
						g_saveNoticeAt = NowMS();
						g_dirty.store(false, std::memory_order_relaxed);
					}
					if (g_saveNoticeAt != 0 && NowMS() - g_saveNoticeAt < 2500) {
						g_api.sameLine(0.0f, -1.0f);
						g_api.text("%s", T(Str::Saved));
					}
				} catch (...) {
					// Never let an exception escape into SMF's ImGui frame.
				}
			}
		}

		bool Register()
		{
			if (!Bind(g_api)) {
				spdlog::warn("[VictoryEncore] SKSE Menu Framework not available; running without menu");
				return false;
			}
			const LANGID uiLang = ::GetUserDefaultUILanguage();
			I18n::SetSystemChinese(PRIMARYLANGID(uiLang) == LANG_CHINESE);
			if (g_api.getVersion) {
				volatile float v = g_api.getVersion();
				(void)v;
			}
			// Neutral fixed path; language switching only changes labels.
			g_api.addSectionItem("VictoryEncore/Settings", &RenderPage);
			g_registered = true;
			spdlog::info("[VictoryEncore] SMF menu registered (lang={} systemZh={})",
				Settings::Get().menuLanguage, I18n::IsChinese());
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
				spdlog::warn("[VictoryEncore] failed to flush menu settings");
			}
		}

		void Unregister()
		{
			g_registered = false;
			g_api = Api{};
		}
	}
}
