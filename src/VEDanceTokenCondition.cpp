#include "PCH.h"

#include "VEDanceTokenCondition.h"
#include "DancePlayback.h"

namespace VE
{
	VEDanceTokenCondition::VEDanceTokenCondition()
	{
		tokenComponent = static_cast<OAR_API::Conditions::INumericConditionComponent*>(
			AddBaseComponent(OAR_API::Conditions::ConditionComponentType::kNumeric, "Token"));
	}

	bool VEDanceTokenCondition::DanceTriggerMatches(const RE::TESObjectREFR* a_refr) const
	{
		return DanceTrigger::Matches(a_refr, tokenComponent->GetNumericValue(nullptr));
	}

	bool VEDanceTokenCondition::EvaluateImpl(RE::TESObjectREFR* a_refr,
		[[maybe_unused]] RE::hkbClipGenerator* a_clipGenerator,
		[[maybe_unused]] void* a_subMod) const
	{
		return DanceTriggerMatches(a_refr);
	}

	void RegisterOARDanceCondition()
	{
		using namespace OAR_API::Conditions;
		auto* api = GetAPI(InterfaceVersion::Latest);
		if (!api) {
			spdlog::warn("[VictoryEncore] Open Animation Replacer Conditions API unavailable; "
			             "the dance trigger condition could not be registered");
			return;
		}
		auto* plugin = SKSE::PluginDeclaration::GetSingleton();
		const auto result = api->AddCustomCondition(SKSE::GetPluginHandle(),
			plugin->GetName().data(), plugin->GetVersion(),
			VEDanceTokenCondition::CONDITION_NAME.data(),
			OAR_API::Conditions::CustomCondition::GetFactory<VEDanceTokenCondition>());
		switch (result) {
		case APIResult::OK:
			spdlog::info("[VictoryEncore] registered OAR condition '{}'", VEDanceTokenCondition::CONDITION_NAME);
			break;
		case APIResult::AlreadyRegistered:
			spdlog::warn("[VictoryEncore] OAR condition '{}' already registered",
				VEDanceTokenCondition::CONDITION_NAME);
			break;
		default:
			spdlog::error("[VictoryEncore] failed to register OAR condition '{}' ({})",
				VEDanceTokenCondition::CONDITION_NAME, static_cast<int>(result));
			break;
		}
	}
}
