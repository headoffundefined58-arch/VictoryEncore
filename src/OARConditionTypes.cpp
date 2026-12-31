#include "PCH.h"

#include "OARConditionTypes.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// Local implementations of the OAR Conditions API bridge pieces (mirrors
// ersh1's example plugin src/API/*.cpp). Everything routes through the live
// OpenAnimationReplacer.dll interface obtained via GetProcAddress.

OAR_API::Conditions::IConditionsInterface* g_oarConditionsInterface = nullptr;

namespace Conditions
{
	CustomCondition::CustomCondition()
	{
		const auto factory = g_oarConditionsInterface->GetWrappedConditionFactory();
		_wrappedCondition = std::unique_ptr<ICondition>(factory());
		_wrappedCondition->PreInitialize();
	}

	bool CustomCondition::Evaluate(RE::TESObjectREFR* a_refr,
		RE::hkbClipGenerator* a_clipGenerator, void* a_parentSubMod) const
	{
		if (IsDisabled()) {
			return true;
		}
		// do not call wrapped function's EvaluateImpl, but our own instead
		return IsNegated() ? !EvaluateImpl(a_refr, a_clipGenerator, a_parentSubMod)
		                   : EvaluateImpl(a_refr, a_clipGenerator, a_parentSubMod);
	}

	IConditionComponent* CustomCondition::AddBaseComponent(ConditionComponentType a_componentType,
		const char* a_name, const char* a_description /* = ""*/)
	{
		return AddComponent(g_oarConditionsInterface->GetConditionComponentFactory(a_componentType),
			a_name, a_description);
	}

	ConditionType ICondition::GetConditionType() const
	{
		// workaround for not having a versioning system for conditions in earlier versions
		const ConditionAPIVersion apiVersion = GetConditionAPIVersion();
		if (apiVersion < ConditionAPIVersion::V3) {
			return static_cast<ConditionType>(apiVersion);
		}
		return GetConditionTypeImpl();
	}

	EssentialState ICondition::GetEssential() const
	{
		if (GetConditionAPIVersion() < ConditionAPIVersion::V3) {
			return EssentialState::kEssential;
		}
		return GetEssentialImpl();
	}
}

namespace OAR_API::Conditions
{
	IConditionsInterface* GetAPI(const InterfaceVersion a_interfaceVersion /* = Latest */)
	{
		if (g_oarConditionsInterface) {
			return g_oarConditionsInterface;
		}
		const HMODULE pluginHandle = ::GetModuleHandleW(L"OpenAnimationReplacer.dll");
		if (!pluginHandle) {
			return nullptr;
		}
		const auto requestAPIFunction = reinterpret_cast<_RequestPluginAPI_Conditions>(
			::GetProcAddress(pluginHandle, "RequestPluginAPI_Conditions"));
		if (!requestAPIFunction) {
			return nullptr;
		}
		const auto plugin = SKSE::PluginDeclaration::GetSingleton();
		g_oarConditionsInterface = requestAPIFunction(a_interfaceVersion,
			plugin->GetName().data(), plugin->GetVersion());
		return g_oarConditionsInterface;
	}
}
