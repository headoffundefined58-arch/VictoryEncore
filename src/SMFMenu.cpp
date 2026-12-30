// Route A SMF 3.x integration: the only TU resolving ImGui exports via
// GetProcAddress. No ImGui library is compiled or linked into this plugin.
#include "SMFMenu.h"

#include "DanceLibrary.h"
#include "I18n.h"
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
#include <cstdint>
#include <cstdio>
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
				void (*textUnformatted)(const char*, const char*) = nullptr; // igTextUnformatted
				bool (*checkbox)(const char*, bool*) = nullptr;              // igCheckbox
				bool (*beginCombo)(const char*, const char*, int) = nullptr; // igBeginCombo
				void (*endCombo)() = nullptr;                                // igEndCombo
				bool (*selectable)(const char*, bool, int, Vec2) = nullptr; // igSelectable_Bool
				bool (*button)(const char*, Vec2) = nullptr;                 // igButton
				void (*separatorText)(const char*) = nullptr;                // igSeparatorText
				void (*separator)() = nullptr;                               // igSeparator
				void (*addSectionItem)(const char*, RenderFn) = nullptr;     // AddSectionItem

				[[nodiscard]] bool Ready() const noexcept
				{
					return textUnformatted && checkbox && beginCombo && endCombo &&
					       selectable && button && separatorText && addSectionItem;
				}
			};

			Api               g_api{};
			bool              g_registered{ false };
			std::atomic<bool> g_dirty{ false };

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
				a_api.textUnformatted = Resolve<decltype(Api::textUnformatted)>("igTextUnformatted");
				a_api.checkbox        = Resolve<decltype(Api::checkbox)>("igCheckbox");
				a_api.beginCombo      = Resolve<decltype(Api::beginCombo)>("igBeginCombo");
				a_api.endCombo        = Resolve<decltype(Api::endCombo)>("igEndCombo");
				a_api.selectable      = Resolve<decltype(Api::selectable)>("igSelectable_Bool");
				a_api.button          = Resolve<decltype(Api::button)>("igButton");
				a_api.separatorText   = Resolve<decltype(Api::separatorText)>("igSeparatorText");
				a_api.separator       = Resolve<decltype(Api::separator)>("igSeparator");
				a_api.addSectionItem  = Resolve<decltype(Api::addSectionItem)>("AddSectionItem");
				return a_api.Ready();
			}

			void MarkDirty()
			{
				g_dirty.store(true, std::memory_order_relaxed);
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
					g_api.separator();
					if (g_api.checkbox(T(Str::FinisherPriority), &cfg.finisherPriority)) MarkDirty();
					if (g_api.checkbox(T(Str::ReturnCameraOnVerse), &cfg.returnCameraOnVerse)) MarkDirty();
					if (g_api.checkbox(T(Str::ChorusHighlight), &cfg.chorusHighlight)) MarkDirty();

					if (g_api.checkbox(T(Str::AddPartners), &cfg.addPartners)) MarkDirty();
					if (cfg.addPartners) {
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

					// Dance list: numbered dances (never music filenames).
					// Click a dance to preview it immediately on the player.
					const auto& dances = DanceLibrary::Get().Entries();
					if (!dances.empty()) {
						g_api.separatorText(T(Str::DanceList));
						const int activeToken = Showcase::Get().IsPreviewing()
							? Showcase::Get().PreviewToken() : 0;
						for (std::size_t i = 0; i < dances.size(); ++i) {
							char num[16];
							std::snprintf(num, sizeof(num), "%02zu ", i + 1);
							const std::string label = std::string(num) + dances[i].title +
								"##ve_dance_" + std::to_string(i);
							if (g_api.selectable(label.c_str(), activeToken == dances[i].token,
									0, Vec2{ 0.0f, 0.0f })) {
								Showcase::Get().PreviewDance(dances[i].token);
							}
						}
						if (Showcase::Get().IsPreviewing() &&
							g_api.button(T(Str::StopPreview), Vec2{ 140.0f, 0.0f })) {
							Showcase::Get().StopPreview();
						}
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
			LoadTranslations();
			g_api.addSectionItem("VictoryEncore/Settings", &RenderPage);
			g_registered = true;
			spdlog::info("[VictoryEncore] SMF menu registered (lang='{}' skyrim='{}')",
				ActiveLanguageName(), SkyrimLanguage());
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
			g_registered = false;
			g_api = Api{};
		}
	}
}
