#pragma once

#include "OARConditionTypes.h"

#include <format>
#include <string_view>

namespace VE
{
	// VictoryEncore's own dance trigger condition. The Dance Studio package
	// configs reference it with a per-song token:
	//   "conditions": [ { "condition": "VEDanceToken",
	//                     "Token": { "value": <song token> } } ]
	// It passes only while that song is the active dance and the evaluated
	// reference is one of its performers - replacing the upstream
	// IsInFaction(DanceStudioData.esl) + CompareValues(GLOB) pair, so neither
	// the esl nor DanceStudio.dll is needed.
	class VEDanceTokenCondition final : public OAR_API::Conditions::CustomCondition
	{
	public:
		constexpr static inline std::string_view CONDITION_NAME = "VEDanceToken"sv;

		VEDanceTokenCondition();

		[[nodiscard]] RE::BSString GetName() const override { return CONDITION_NAME.data(); }
		[[nodiscard]] RE::BSString GetDescription() const override
		{
			return "True while the evaluated actor performs the VictoryEncore dance with the given song token."sv.data();
		}
		[[nodiscard]] REL::Version GetRequiredVersion() const override { return { 1, 0, 0, 0 }; }
		[[nodiscard]] RE::BSString GetArgument() const override
		{
			return std::format("== {}", tokenComponent->GetNumericValue(nullptr)).data();
		}
		[[nodiscard]] RE::BSString GetCurrent(RE::TESObjectREFR* a_refr) const override
		{
			const bool on = a_refr ? DanceTriggerMatches(a_refr) : false;
			return on ? "performing"sv.data() : "idle"sv.data();
		}

	protected:
		bool EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator,
			void* a_subMod) const override;

	private:
		[[nodiscard]] bool DanceTriggerMatches(const RE::TESObjectREFR* a_refr) const;

		OAR_API::Conditions::INumericConditionComponent* tokenComponent{ nullptr };
	};

	// Registers the condition with Open Animation Replacer. Call inside the
	// SKSE kPostLoad message: afterwards OAR has already built its condition
	// factory map and the registration has no effect.
	void RegisterOARDanceCondition();
}
