// Route A SMF 3.x integration: the only TU resolving ImGui exports via
// GetProcAddress. No ImGui library is compiled or linked into this plugin.
#include "SMFMenu.h"

#include "I18n.h"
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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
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
			struct ImGuiIOView { int configFlags; int backendFlags; Vec2 displaySize; };
			struct ImDrawList; // opaque; only ever handed back to ImGui exports

			using RenderFn = void(__stdcall*)();

			// ImGuiWindowFlags: NoBackground | NoDecoration | AlwaysAutoResize |
			// NoSavedSettings | NoInputs | NoFocusOnAppearing |
			// NoBringToFrontOnFocus | NoDocking
			constexpr int kToastFlags = 0x80 | 0x2F | 0x40 | 0x100 |
				0xC0A00 | 0x1000 | 0x2000 | 0x800000;
			constexpr int kCondAlways = 1;

			struct Api
			{
				void (*textUnformatted)(const char*, const char*) = nullptr;        // igTextUnformatted
				bool (*checkbox)(const char*, bool*) = nullptr;                     // igCheckbox
				bool (*beginCombo)(const char*, const char*, int) = nullptr;        // igBeginCombo
				void (*endCombo)() = nullptr;                                       // igEndCombo
				bool (*selectable)(const char*, bool, int, Vec2) = nullptr;         // igSelectable_Bool
				bool (*button)(const char*, Vec2) = nullptr;                        // igButton
				bool (*sliderFloat)(const char*, float*, float, float, const char*, int) = nullptr; // igSliderFloat
				bool (*sliderInt)(const char*, int*, int, int, const char*, int) = nullptr;         // igSliderInt
				void (*separatorText)(const char*) = nullptr;                       // igSeparatorText
				void (*separator)() = nullptr;                                      // igSeparator
				void (*sameLine)(float, float) = nullptr;                           // igSameLine
				float (*windowWidth)() = nullptr;                                   // igGetWindowWidth
				void (*addSectionItem)(const char*, RenderFn) = nullptr;            // AddSectionItem
				bool (*begin)(const char*, bool*, int) = nullptr;                   // igBegin
				void (*end)() = nullptr;                                            // igEnd
				void (*setNextWindowPos)(Vec2, int, Vec2) = nullptr;                // igSetNextWindowPos
				void (*setNextWindowBgAlpha)(float) = nullptr;                      // igSetNextWindowBgAlpha
				void (*setWindowFontScale)(float) = nullptr;                        // igSetWindowFontScale
			void* (*getIO)() = nullptr;                                         // igGetIO
			ImDrawList* (*getForegroundDrawList)() = nullptr;                   // igGetForegroundDrawList_Nil
			void (*drawListAddText)(ImDrawList*, Vec2, unsigned int, const char*, const char*) = nullptr; // ImDrawList_AddText_Vec2
			void (*calcTextSize)(Vec2*, const char*, const char*, bool, float) = nullptr; // igCalcTextSize
			bool (*beginChild)(const char*, Vec2, bool, int) = nullptr;         // igBeginChild_Str
				void (*endChild)() = nullptr;                                       // igEndChild
				std::int64_t (*registerHud)(RenderFn) = nullptr;                    // RegisterHudElement
				void (*unregisterHud)(std::uint64_t) = nullptr;                     // UnregisterHudElement

				[[nodiscard]] bool Ready() const noexcept
				{
					return textUnformatted && checkbox && beginCombo && endCombo &&
					       selectable && button && sliderFloat && sliderInt &&
					       separatorText && addSectionItem;
				}
			};

			Api               g_api{};
			bool              g_registered{ false };
			std::atomic<bool> g_dirty{ false };
			std::atomic<int>  g_toastPercent{ 85 };
			std::atomic<double> g_toastUntil{ 0.0 };
			std::mutex        g_titleLock{};
			std::string       g_nowPlaying{};
			std::atomic<bool> g_nowPlayingActive{ false };
			std::atomic<double> g_nowPlayingUntil{ 0.0 };
			std::atomic<bool> g_closeMenuRequested{ false };
			std::atomic<std::int64_t> g_lastMenuRenderMs{ 0 };
			bool              g_closeMenuExport{ false };
			bool (*g_closeMainMenu)() = nullptr;
			void* (*g_getMainWindow)() = nullptr;
			std::int64_t      g_hudId{ 0 };
			int               g_dancerIndex{ 0 };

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
				a_api.sliderFloat     = Resolve<decltype(Api::sliderFloat)>("igSliderFloat");
				a_api.sliderInt       = Resolve<decltype(Api::sliderInt)>("igSliderInt");
				a_api.separatorText   = Resolve<decltype(Api::separatorText)>("igSeparatorText");
				a_api.separator       = Resolve<decltype(Api::separator)>("igSeparator");
				a_api.sameLine        = Resolve<decltype(Api::sameLine)>("igSameLine");
				a_api.windowWidth     = Resolve<decltype(Api::windowWidth)>("igGetWindowWidth");
				a_api.addSectionItem  = Resolve<decltype(Api::addSectionItem)>("AddSectionItem");
				a_api.begin           = Resolve<decltype(Api::begin)>("igBegin");
				a_api.end             = Resolve<decltype(Api::end)>("igEnd");
				a_api.setNextWindowPos = Resolve<decltype(Api::setNextWindowPos)>("igSetNextWindowPos");
				a_api.setNextWindowBgAlpha = Resolve<decltype(Api::setNextWindowBgAlpha)>("igSetNextWindowBgAlpha");
				a_api.setWindowFontScale = Resolve<decltype(Api::setWindowFontScale)>("igSetWindowFontScale");
				a_api.getIO           = Resolve<decltype(Api::getIO)>("igGetIO");
				a_api.getForegroundDrawList = Resolve<decltype(Api::getForegroundDrawList)>("igGetForegroundDrawList_Nil");
				a_api.drawListAddText = Resolve<decltype(Api::drawListAddText)>("ImDrawList_AddText_Vec2");
				a_api.calcTextSize    = Resolve<decltype(Api::calcTextSize)>("igCalcTextSize");
				a_api.beginChild      = Resolve<decltype(Api::beginChild)>("igBeginChild_Str");
				a_api.endChild        = Resolve<decltype(Api::endChild)>("igEndChild");
				a_api.registerHud     = Resolve<decltype(Api::registerHud)>("RegisterHudElement");
				a_api.unregisterHud   = Resolve<decltype(Api::unregisterHud)>("UnregisterHudElement");
				g_closeMainMenu = Resolve<bool (*)()>("CloseMainMenu");
				g_getMainWindow = Resolve<void* (*)()>("GetMainWindow");
				g_closeMenuExport = g_closeMainMenu != nullptr;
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

			double NowSeconds() noexcept
			{
				using namespace std::chrono;
				return duration<double>(steady_clock::now().time_since_epoch()).count();
			}

			// HUD: pure foreground draw-list text (volume toast at screen
			// center, now-playing title at top-left). Deliberately windowless
			// — the old igBegin-based HUD crashed inside SMF's render hook
			// (null ImGui window), so this path never creates a window.
			void __stdcall RenderHud()
			{
				if (!g_api.getForegroundDrawList || !g_api.drawListAddText ||
					!g_api.calcTextSize) return;
				float w = 1280.0f;
				float h = 720.0f;
				if (g_api.getIO) {
					if (const auto* io = static_cast<const ImGuiIOView*>(g_api.getIO())) {
						w = io->displaySize.x;
						h = io->displaySize.y;
						if (w <= 1.0f || h <= 1.0f) return;
					}
				}
				auto* dl = g_api.getForegroundDrawList();
				if (!dl) return;
				constexpr unsigned int kWhite = 0xFFFFFFFFu;

				if (g_nowPlayingActive.load(std::memory_order_acquire) &&
					NowSeconds() < g_nowPlayingUntil.load(std::memory_order_acquire)) {
					std::string title;
					{
						std::scoped_lock lock(g_titleLock);
						title = g_nowPlaying;
					}
					if (!title.empty()) {
						g_api.drawListAddText(dl, Vec2{ 18.0f, 12.0f }, kWhite,
							title.c_str(), nullptr);
					}
				}
				if (NowSeconds() > g_toastUntil.load(std::memory_order_acquire)) return;
				char buf[64];
				std::snprintf(buf, sizeof(buf), "%s %d%%",
					T(Str::Volume), g_toastPercent.load(std::memory_order_acquire));
				Vec2 size{};
				g_api.calcTextSize(&size, buf, nullptr, false, 0.0f);
				const Vec2 pos{ (w - size.x) * 0.5f, (h - size.y) * 0.5f };
				g_api.drawListAddText(dl, pos, kWhite, buf, nullptr);
			}

			std::string FormationLabel(int a_slot)
			{
				if (a_slot == 0) return T(Str::FormationDefault);
				return std::string(T(Str::FormationSlot)) + " " + std::to_string(a_slot);
			}

			void RenderMusicList()
			{
				const auto& songs = Showcase::Get().Songs();
				if (songs.empty()) {
					g_api.textUnformatted(T(Str::None), nullptr);
					return;
				}
				const int activeToken = Showcase::Get().IsPreviewing()
					? Showcase::Get().PreviewToken() : 0;
				const auto preview = activeToken > 0
					? Showcase::Get().ByTokenTitle(activeToken)
					: std::string();

				if (g_api.beginCombo(T(Str::SelectDance), preview.c_str(), 0)) {
					if (g_api.beginChild && g_api.endChild) {
						if (g_api.beginChild("##ve_song_scroll", Vec2{ 0.0f, 320.0f }, false, 0)) {
							g_api.textUnformatted(T(Str::DanceList), nullptr);
							for (std::size_t i = 0; i < songs.size(); ++i) {
								char num[48];
								std::snprintf(num, sizeof(num), "%03zu.  %4.0fs",
									i + 1, songs[i].duration);
							const std::string title = songs[i].classic
								? std::string("[") + T(Str::ClassicTag) + "] " + songs[i].title
								: songs[i].title;
							const std::string label = std::string(num) + "  " + title +
								"##ve_song_" + std::to_string(i);
								if (g_api.selectable(label.c_str(), activeToken == songs[i].token,
										0, Vec2{ 0.0f, 0.0f })) {
									Showcase::Get().RequestPreview(songs[i].token);
									RequestCloseMainMenu();
								}
							}
							g_api.endChild();
						}
					} else {
						for (std::size_t i = 0; i < songs.size(); ++i) {
							char num[24];
							std::snprintf(num, sizeof(num), "%03zu. ", i + 1);
							const std::string title = songs[i].classic
								? std::string("[") + T(Str::ClassicTag) + "] " + songs[i].title
								: songs[i].title;
							const std::string label = std::string(num) + title +
								"##ve_song_" + std::to_string(i);
						if (g_api.selectable(label.c_str(), activeToken == songs[i].token,
								0, Vec2{ 0.0f, 0.0f })) {
							Showcase::Get().RequestPreview(songs[i].token);
							RequestCloseMainMenu();
						}
					}
				}
				g_api.endCombo();
				}
			}

			void RenderTroupe()
			{
				auto& cfg = Settings::Mutable();
				g_api.separatorText(T(Str::Troupe));

				if (g_api.sliderInt(T(Str::MaxDancers), &cfg.maxDancers, 1,
						static_cast<int>(Settings::kMaxDancerSlots), "%d", 0)) {
					cfg.maxDancers = (std::clamp)(cfg.maxDancers, 1,
						static_cast<int>(Settings::kMaxDancerSlots));
					MarkDirty();
				}

				char dismiss[96];
				std::snprintf(dismiss, sizeof(dismiss), "%s %d %s",
					T(Str::Dismiss), Showcase::Get().ActiveDancerCount(), T(Str::DancersSuffix));
				if (g_api.button(dismiss, Vec2{ -1.0f, 0.0f })) {
					Showcase::Get().RequestDismiss();
				}

				const int slot = (std::clamp)(cfg.formationSlot, 0,
					static_cast<int>(Settings::kFormationSlots) - 1);
				if (g_api.beginCombo(T(Str::SaveFormation), FormationLabel(slot).c_str(), 0)) {
					for (int s = 0; s < static_cast<int>(Settings::kFormationSlots); ++s) {
						const std::string id = FormationLabel(s) + "##ve_save_" + std::to_string(s);
						if (g_api.selectable(id.c_str(), slot == s, 0, Vec2{ 0.0f, 0.0f })) {
							Showcase::Get().SaveFormation(s);
							MarkDirty();
						}
					}
					g_api.endCombo();
				}
				if (g_api.beginCombo(T(Str::LoadFormation), FormationLabel(slot).c_str(), 0)) {
					for (int s = 0; s < static_cast<int>(Settings::kFormationSlots); ++s) {
						const std::string id = FormationLabel(s) + "##ve_load_" + std::to_string(s);
						if (g_api.selectable(id.c_str(), slot == s, 0, Vec2{ 0.0f, 0.0f })) {
							Showcase::Get().RequestLoadFormation(s);
							MarkDirty();
						}
					}
					g_api.endCombo();
				}

				// Formation add-order casting lives in the dedicated
				// "Formation (1-10)" section.
			}

			// 1-10 person battle formation preset.
			// Slot order = add order: the player is fixed at C; companions
			// approach C in add order and arrange around it. No per-dancer
			// placement and no camera anchor — dancing is treated as vanilla
			// idle so Skyrim / Cinemacam owns the camera.
			// Render callbacks only read a published snapshot and send
			// deferred requests; all live game-object work happens on the
			// engine update thread in Showcase::OnFrame.
			void __stdcall RenderActorManager()
			{
				try {
					if (!g_api.Ready()) return;
					const auto snap = Showcase::Get().ActorManagementSnapshot();
					char summary[64];
					std::snprintf(summary, sizeof(summary), "%s %d / %d",
						T(Str::Performers), snap.count, Showcase::kActorSlots);
					g_api.textUnformatted(summary, nullptr);
					if (g_api.separator) g_api.separator();

					const bool horizontal = g_api.sameLine && g_api.windowWidth &&
						g_api.windowWidth() >= 850.0f;
					const float w = horizontal ? g_api.windowWidth() : 0.0f;
					const auto candidates = Showcase::Get().SlotCandidates();

					for (int i = 0; i < Showcase::kActorSlots; ++i) {
						char title[128];
						std::snprintf(title, sizeof(title), "%d. %s", i + 1, snap.names[i].c_str());
						g_api.textUnformatted(title, nullptr);
						const char* status = snap.assigned[i]
							? (i == snap.centerSlot ? T(Str::CenterSlot) : T(Str::AroundCenter))
							: T(Str::Empty);
						g_api.textUnformatted(status, nullptr);

						if (snap.assigned[i]) {
							if (horizontal && g_api.sameLine) g_api.sameLine(w * 0.45f, -12.0f);
							const std::string removeLabel = std::string(T(Str::Unassign)) +
								"##ve_act_rm_" + std::to_string(i);
							if (g_api.button(removeLabel.c_str(), Vec2{ horizontal ? w * 0.16f : -1.0f, 0.0f })) {
								Showcase::Get().RequestActorAction(Showcase::ActorAction::Remove, i);
							}
						} else {
							const std::string assignLabel = std::string(T(Str::AssignNPC)) +
								"##ve_act_asg_" + std::to_string(i);
							if (!candidates.empty() && g_api.beginCombo(assignLabel.c_str(),
								T(Str::AssignNPC), 0)) {
								for (const auto& c : candidates) {
									const std::string label = c.name + "##ve_asg_" +
										std::to_string(i) + "_" + std::to_string(
											c.handle.get() ? c.handle.get()->GetFormID() : 0);
									if (g_api.selectable(label.c_str(), false, 0, Vec2{ 0.0f, 0.0f })) {
										Showcase::Get().AssignSlot(i, c.handle.get().get());
									}
								}
								g_api.endCombo();
							}
							if (!snap.hasPlayer) {
								if (horizontal && g_api.sameLine) g_api.sameLine(0.0f, -1.0f);
								const std::string playerLabel = std::string(T(Str::AssignPlayer)) +
									"##ve_act_plr_" + std::to_string(i);
								if (g_api.button(playerLabel.c_str(), Vec2{ -1.0f, 0.0f })) {
									Showcase::Get().RequestActorAction(Showcase::ActorAction::Player, i);
								}
							}
						}
						if (g_api.separator) g_api.separator();
					}
				} catch (...) {
				}
			}

			void RenderStageSettings()
			{
				auto& cfg = Settings::Mutable();
				g_api.separatorText(T(Str::StageSettings));
				if (g_api.checkbox(T(Str::UnequipWeapons), &cfg.unequipWeapons)) MarkDirty();
				if (g_api.checkbox(T(Str::UnequipShield), &cfg.unequipShield)) MarkDirty();
				if (g_api.checkbox(T(Str::UseTCL), &cfg.useTCL)) MarkDirty();
				if (g_api.checkbox(T(Str::ToggleAI), &cfg.toggleAI)) MarkDirty();
				if (g_api.checkbox(T(Str::ToggleMenus), &cfg.toggleMenus)) MarkDirty();
				if (g_api.checkbox(T(Str::ToggleNotifications), &cfg.toggleNotifications)) MarkDirty();
			}

			void __stdcall RenderPage()
			{
				// Presence marker: SMF only calls this while its main menu is
				// open, so this is the authoritative menu-open signal (reading
				// SMF window internals from outside is unreliable).
				g_lastMenuRenderMs.store(static_cast<std::int64_t>(NowSeconds() * 1000.0), std::memory_order_release);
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
					if (g_api.checkbox(T(Str::UseCustomMusic), &cfg.useCustomMusic)) MarkDirty();
					if (cfg.useCustomMusic) {
						// Pick from Data\Sound\SFX\VictoryEncore; empty = random.
						const auto& tracks = MusicCatalog::Get().Tracks();
						const std::string current = cfg.customMusicFile.empty()
							? std::string(T(Str::None))
							: cfg.customMusicFile;
						if (g_api.beginCombo(T(Str::CustomMusicTrack), current.c_str(), 0)) {
							if (g_api.selectable(T(Str::None), cfg.customMusicFile.empty(), 0, Vec2{ 0.0f, 0.0f })) {
								cfg.customMusicFile.clear();
								MarkDirty();
							}
							for (const auto& t : tracks) {
								const bool sel = cfg.customMusicFile == t.name;
								const std::string id = t.name + "##ve_music_" + std::to_string(static_cast<int>(&t - tracks.data()));
								if (g_api.selectable(id.c_str(), sel, 0, Vec2{ 0.0f, 0.0f })) {
									cfg.customMusicFile = t.name;
									MarkDirty();
								}
							}
							g_api.endCombo();
						}
					}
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
					g_api.separator();

					g_api.separatorText(T(Str::DanceAndMusic));
					RenderMusicList();

					RenderTroupe();
					// Dancer casting for the 1-10 formation preset lives in the
					// same settings panel under one "Dance Formation" heading;
					// it only appears when the troupe allows more than 2 dancers.
					if (cfg.maxDancers > 2) {
						g_api.separatorText(T(Str::ActorManagementTitle));
						RenderActorManager();
					}
					RenderStageSettings();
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
			// Section and item names must stay alive; SMF keeps the pointer.
			static std::string sectionPath;
			sectionPath = std::string(I18n::T(I18n::Str::MenuTitle)) + "/" +
				I18n::T(I18n::Str::StageSettings);
			g_api.addSectionItem(sectionPath.c_str(), &RenderPage);
			if (g_api.registerHud && g_api.getForegroundDrawList &&
				g_api.drawListAddText && g_api.calcTextSize) {
				g_hudId = g_api.registerHud(&RenderHud);
			}
			g_registered = true;
			spdlog::info("[VictoryEncore] SMF menu registered (lang='{}' skyrim='{}' hud={})",
				ActiveLanguageName(), SkyrimLanguage(), g_hudId);
			return true;
		}

		void ShowVolumeToast(int a_percent)
		{
			g_toastPercent.store(std::clamp(a_percent, 0, 100), std::memory_order_release);
			g_toastUntil.store(NowSeconds() + 1.6, std::memory_order_release);
		}

		void SetNowPlaying(const char* a_title)
		{
			{
				std::scoped_lock lock(g_titleLock);
				g_nowPlaying = (a_title && *a_title) ? a_title : "";
			}
			const bool active = a_title && *a_title;
			g_nowPlayingUntil.store(active ? NowSeconds() + 3.0 : 0.0, std::memory_order_release);
			g_nowPlayingActive.store(active, std::memory_order_release);
		}

		void RequestCloseMainMenu() noexcept
		{
			g_closeMenuRequested.store(true, std::memory_order_release);
		}

		bool IsMainMenuOpen() noexcept
		{
			// Render-presence: RenderPage is called every frame while the SMF
			// main menu is open and not at all when it is closed. Probing SMF
			// window internals from outside proved unreliable, so the menu is
			// "open" while a render frame was seen within the last 250 ms.
			const auto last = g_lastMenuRenderMs.load(std::memory_order_acquire);
			return last != 0 && static_cast<std::int64_t>(NowSeconds() * 1000.0) - last < 250;
		}

		bool CloseMainMenuIfRequested()
		{
			if (!g_closeMenuRequested.exchange(false, std::memory_order_acq_rel)) return false;
			if (!g_closeMenuExport || !g_closeMainMenu) {
				spdlog::warn("[VictoryEncore] SMF main menu close unavailable "
				             "(export={})", g_closeMenuExport != nullptr);
				return false;
			}
			if (!IsMainMenuOpen()) return false;
			const bool closed = g_closeMainMenu();
			// Render presence lags a real close by the full 250 ms window
			// (the menu's last frame is still "recent"). Reset the marker;
			// if the menu is genuinely still open, the next RenderPage
			// refreshes it immediately and the poll below proves it.
			g_lastMenuRenderMs.store(0, std::memory_order_release);
			bool gone = !IsMainMenuOpen();
			for (int i = 0; !gone && i < 8; ++i) {
				::Sleep(30);
				gone = !IsMainMenuOpen();
			}
			spdlog::info("[VictoryEncore] SMF main menu auto-closed: call={} gone={} "
			             "(export={})", closed, gone, g_closeMenuExport != nullptr);
			return gone;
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
			if (g_api.unregisterHud && g_hudId != 0) {
				g_api.unregisterHud(static_cast<std::uint64_t>(g_hudId));
				g_hudId = 0;
			}
			g_registered = false;
			g_api = Api{};
		}
	}
}
