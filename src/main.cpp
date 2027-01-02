#include "PCH.h"

#include "Hooks.h"
#include "MainPump.h"
#include "ScreenReplay.h"
#include "SMFMenu.h"
#include "Settings.h"
#include "Showcase.h"
#include "VEDanceTokenCondition.h"

#include <spdlog/sinks/basic_file_sink.h>

namespace
{
	void SetupLog()
	{
		auto directory = SKSE::log::log_directory();
		if (!directory) {
			return;
		}
		*directory /= "VictoryEncore.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(directory->string(), true);
		sink->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
		auto logger = std::make_shared<spdlog::logger>("victoryencore", std::move(sink));
		logger->set_level(spdlog::level::debug);
		logger->flush_on(spdlog::level::debug);
		spdlog::set_default_logger(std::move(logger));
		spdlog::set_level(spdlog::level::debug);
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (!a_msg) {
			return;
		}
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			// Open Animation Replacer builds its condition factory map right
			// after PostLoad - this is the last chance to register ours.
			VE::RegisterOARDanceCondition();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			VE::Showcase::Get().Initialize();
			// Per-frame main-thread pump (Main::Update call site) must be up
			// before anything relies on Showcase::OnFrame advancing.
			VE::MainPump::Install();
			VE::Hooks::Install();
			VE::ScreenReplay::Install();
			VE::SMFMenu::Register();
			break;
		case SKSE::MessagingInterface::kNewGame:
		case SKSE::MessagingInterface::kPostLoadGame:
			VE::Settings::Get().Load();
			VE::Showcase::Get().Reset();
			break;
		default:
			break;
		}
	}
}

SKSEPluginInfo(
	.Version = REL::Version{ 1, 0, 0, 0 },
	.Name = "VictoryEncore",
	.Author = "Icarus",
	.RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary);

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	spdlog::info("[VictoryEncore] loaded");

	if (const auto* messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnSKSEMessage);
	}
	return true;
}
