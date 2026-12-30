#pragma once

#include "PCH.h"

// Open Animation Replacer Animations API V1 (copied from LDA:R runtime/OARAnimations.h).
namespace OAR_API::Animations
{
	enum class InterfaceVersion : std::uint8_t
	{
		V1,
		Latest = V1
	};

	struct ReplacementAnimationInfo
	{
		RE::BSString animationPath{};
		RE::BSString projectName{};
		RE::BSString variantFilename{};
		RE::BSString subModName{};
		RE::BSString modName{};
	};

	class IAnimationsInterface1
	{
	public:
		[[nodiscard]] virtual ReplacementAnimationInfo GetCurrentReplacementAnimationInfo(RE::hkbClipGenerator* a_clipGenerator) noexcept = 0;
		virtual void ClearConditionStateData(RE::hkbClipGenerator* a_clipGenerator) noexcept = 0;
		virtual void ClearConditionStateData(RE::TESObjectREFR* a_refr) noexcept = 0;
	};

	using IAnimationsInterface = IAnimationsInterface1;

	using _RequestPluginAPI_Animations = IAnimationsInterface* (*)(InterfaceVersion a_interfaceVersion,
		const char* a_pluginName, REL::Version a_pluginVersion);
}
