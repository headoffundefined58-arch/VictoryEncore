#pragma once

#include "PCH.h"

#include <cstdint>
#include <memory>
#include <string_view>

using namespace std::string_view_literals;

// Vendored Open Animation Replacer Conditions API (from
// ersh1/OpenAnimationReplacer src/API, copied per the upstream
// "copy into your own project" instruction). Implemented locally against
// the live interface via GetProcAddress - no import library needed, so
// VictoryEncore owns the dance trigger conditions and DanceStudioData.esl /
// DanceStudio.dll are no longer required.

namespace Components
{
	enum class ActorValueType : int
	{
		kActorValue,
		kBase,
		kMax,
		kPercentage
	};

	enum class GraphVariableType : int
	{
		kFloat,
		kInt,
		kBool
	};
}

class IStateData
{
public:
	virtual ~IStateData() = default;
	virtual bool Update([[maybe_unused]] float a_deltaTime) { return false; }
	virtual void OnLoopOrEcho([[maybe_unused]] RE::hkbClipGenerator* a_clipGenerator,
		[[maybe_unused]] bool a_bIsEcho) {}
	virtual bool ShouldResetOnLoopOrEcho([[maybe_unused]] RE::hkbClipGenerator* a_clipGenerator,
		[[maybe_unused]] bool a_bIsEcho) const { return false; }
};

namespace Conditions
{
	class ConditionSet;
	class ICondition;
	class IConditionComponent;

	using ConditionFactory = ICondition* (*)();
	using ConditionComponentFactory = IConditionComponent* (*)(const ICondition* a_parentCondition,
		const char* a_name, const char* a_description);
	using ConditionStateDataFactory = IStateData* (*)();

	enum class ConditionComponentType : std::uint8_t
	{
		kMulti,
		kForm,
		kNumeric,
		kNiPoint3,
		kKeyword,
		kText,
		kBool,
		kComparison,
		kState,
		kCustom,
		kPreset
	};

	enum class ConditionAPIVersion : std::uint8_t
	{
		kOld_Normal = 0,
		kOld_Custom = 1,
		kOld_Preset = 2,

		V3 = 3,
		V4 = 4,

		Latest = V4
	};

	enum class ConditionType : std::uint8_t
	{
		kNormal = 0,
		kCustom = 1,
		kPreset = 2
	};

	enum class ComparisonOperator : std::uint8_t
	{
		kEqual,
		kNotEqual,
		kGreater,
		kGreaterEqual,
		kLess,
		kLessEqual,

		kInvalid
	};

	enum class EssentialState : std::uint8_t
	{
		kEssential,
		kNonEssential_True,
		kNonEssential_False
	};

	// the parent class of all conditions
	class ICondition
	{
	public:
		virtual ~ICondition() = default;

		[[nodiscard]] virtual bool Evaluate(RE::TESObjectREFR* a_refr,
			RE::hkbClipGenerator* a_clipGenerator, void* a_parentSubMod) const = 0;
		virtual void Initialize(void* a_value) = 0;  // rapidjson::Value* a_value
		virtual void InitializeLegacy([[maybe_unused]] const char* a_argument) {}
		virtual void Serialize(void* a_value, void* a_allocator,
			ICondition* a_outerCustomCondition = nullptr) = 0;
		virtual void PreInitialize() {}
		virtual void PostInitialize() {}

		[[nodiscard]] virtual RE::BSString GetArgument() const = 0;
		[[nodiscard]] virtual RE::BSString GetCurrent(RE::TESObjectREFR* a_refr) const = 0;
		[[nodiscard]] virtual RE::BSString GetName() const = 0;
		[[nodiscard]] virtual RE::BSString GetDescription() const = 0;
		[[nodiscard]] virtual REL::Version GetRequiredVersion() const = 0;
		[[nodiscard]] virtual RE::BSString GetRequiredPluginName() const = 0;
		[[nodiscard]] virtual RE::BSString GetRequiredPluginAuthor() const = 0;

		[[nodiscard]] virtual bool IsDisabled() const = 0;
		virtual void SetDisabled(bool a_bDisabled) = 0;
		[[nodiscard]] virtual bool IsNegated() const = 0;
		virtual void SetNegated(bool a_bNegated) = 0;
		[[nodiscard]] virtual bool IsValid() const { return true; }

		[[nodiscard]] virtual std::uint32_t GetNumComponents() const = 0;
		[[nodiscard]] virtual IConditionComponent* GetComponent(std::uint32_t a_index) const = 0;
		virtual IConditionComponent* AddComponent(ConditionComponentFactory a_factory,
			const char* a_name, const char* a_description = "") = 0;

		[[nodiscard]] virtual ConditionAPIVersion GetConditionAPIVersion() const = 0;
		[[nodiscard]] virtual ICondition* GetWrappedCondition() const = 0;
		[[nodiscard]] virtual bool IsDeprecated() const { return false; }
		[[nodiscard]] virtual RE::TESObjectREFR* GetRefrToEvaluate(RE::TESObjectREFR* a_refr) const { return a_refr; }

		[[nodiscard]] ConditionSet* GetParentConditionSet() const { return _parentConditionSet; }
		void SetParentConditionSet(ConditionSet* a_conditionSet) { _parentConditionSet = a_conditionSet; }

		[[nodiscard]] ConditionType GetConditionType() const;
		[[nodiscard]] EssentialState GetEssential() const;

	protected:
		virtual bool EvaluateImpl(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator,
			void* a_subMod) const = 0;

		ConditionSet* _parentConditionSet = nullptr;

	protected:
		[[nodiscard]] virtual ConditionType GetConditionTypeImpl() const = 0;

	public:
		[[nodiscard]] virtual EssentialState GetEssentialImpl() const = 0;
		virtual void SetEssential(EssentialState a_essentialState) = 0;

		[[nodiscard]] virtual RE::BSString GetComment() const = 0;
		virtual void SetComment(const char* a_comment) = 0;
	};

	// a condition can have many condition components (the configurable
	// variables inside a condition)
	class IConditionComponent
	{
	public:
		IConditionComponent(const ICondition* a_parentCondition, const char* a_name,
			const char* a_description = "")
			: _parentCondition(a_parentCondition), _name(a_name), _description(a_description) {}

		virtual ~IConditionComponent() = default;

		virtual void InitializeComponent(void* a_value) = 0;      // rapidjson::Value*
		virtual void SerializeComponent(void* a_value, void* a_allocator) = 0;
		virtual void PostInitialize() {}
		virtual bool DisplayInUI(bool a_bEditable, float a_firstColumnWidthPercent) = 0;

		[[nodiscard]] virtual ConditionComponentType GetType() const = 0;
		[[nodiscard]] virtual RE::BSString GetArgument() const = 0;
		[[nodiscard]] virtual RE::BSString GetName() const { return _name.data(); }
		[[nodiscard]] virtual RE::BSString GetDescription() const
		{
			if (_description.empty()) {
				return GetDefaultDescription();
			}
			return _description.data();
		}
		[[nodiscard]] virtual RE::BSString GetDefaultDescription() const = 0;
		[[nodiscard]] virtual bool IsValid() const = 0;

		[[nodiscard]] const ICondition* GetParentCondition() const { return _parentCondition; }

	protected:
		const ICondition* _parentCondition = nullptr;
		const std::string _name;
		const std::string _description;
	};

	class IFormConditionComponent : public IConditionComponent
	{
	public:
		inline static constexpr auto CONDITION_COMPONENT_TYPE = ConditionComponentType::kForm;
		inline static constexpr auto DEFAULT_DESCRIPTION = "A reference to a form."sv;

		IFormConditionComponent(const ICondition* a_parentCondition, const char* a_name,
			const char* a_description = "")
			: IConditionComponent(a_parentCondition, a_name, a_description) {}

		[[nodiscard]] ConditionComponentType GetType() const override { return CONDITION_COMPONENT_TYPE; }
		[[nodiscard]] RE::BSString GetDefaultDescription() const override { return DEFAULT_DESCRIPTION; }

		[[nodiscard]] virtual RE::TESForm* GetTESFormValue() const = 0;
		virtual void SetTESFormValue(RE::TESForm* a_form) = 0;
	};

	class INumericConditionComponent : public IConditionComponent
	{
	public:
		inline static constexpr auto CONDITION_COMPONENT_TYPE = ConditionComponentType::kNumeric;
		inline static constexpr auto DEFAULT_DESCRIPTION =
			"A numeric value - a static value, a reference to a global variable, an Actor Value, or a behavior graph variable."sv;

		INumericConditionComponent(const ICondition* a_parentCondition, const char* a_name,
			const char* a_description = "")
			: IConditionComponent(a_parentCondition, a_name, a_description) {}

		[[nodiscard]] ConditionComponentType GetType() const override { return CONDITION_COMPONENT_TYPE; }
		[[nodiscard]] RE::BSString GetDefaultDescription() const override { return DEFAULT_DESCRIPTION; }

		[[nodiscard]] virtual float GetNumericValue(RE::TESObjectREFR* a_refr) const = 0;
		virtual void SetStaticValue(float a_value) = 0;
		virtual void SetGlobalVariable(RE::TESGlobal* a_global) = 0;
		virtual void SetActorValue(RE::ActorValue a_actorValue, Components::ActorValueType a_valueType) = 0;
		virtual void SetGraphVariable(const char* a_graphVariableName,
			Components::GraphVariableType a_valueType) = 0;
	};

	class ITextConditionComponent : public IConditionComponent
	{
	public:
		inline static constexpr auto CONDITION_COMPONENT_TYPE = ConditionComponentType::kText;
		inline static constexpr auto DEFAULT_DESCRIPTION = "A text value."sv;

		ITextConditionComponent(const ICondition* a_parentCondition, const char* a_name,
			const char* a_description = "")
			: IConditionComponent(a_parentCondition, a_name, a_description) {}

		[[nodiscard]] ConditionComponentType GetType() const override { return CONDITION_COMPONENT_TYPE; }
		[[nodiscard]] RE::BSString GetDefaultDescription() const override { return DEFAULT_DESCRIPTION; }

		[[nodiscard]] virtual RE::BSString GetTextValue() const = 0;
		virtual void SetTextValue(const char* a_text) = 0;
		virtual void SetAllowSpaces(bool a_bAllowSpaces) = 0;
	};

	class IBoolConditionComponent : public IConditionComponent
	{
	public:
		inline static constexpr auto CONDITION_COMPONENT_TYPE = ConditionComponentType::kBool;
		inline static constexpr auto DEFAULT_DESCRIPTION = "A boolean value."sv;

		IBoolConditionComponent(const ICondition* a_parentCondition, const char* a_name,
			const char* a_description = "")
			: IConditionComponent(a_parentCondition, a_name, a_description) {}

		[[nodiscard]] ConditionComponentType GetType() const override { return CONDITION_COMPONENT_TYPE; }
		[[nodiscard]] RE::BSString GetDefaultDescription() const override { return DEFAULT_DESCRIPTION; }

		[[nodiscard]] virtual bool GetBoolValue() const = 0;
		virtual void SetBoolValue(bool a_value) = 0;
	};

	// use this class as the parent class for custom conditions
	class CustomCondition : public ICondition
	{
	public:
		CustomCondition();

		bool Evaluate(RE::TESObjectREFR* a_refr, RE::hkbClipGenerator* a_clipGenerator,
			void* a_parentSubMod) const override;
		void Initialize(void* a_value) override { return _wrappedCondition->Initialize(a_value); }
		void Serialize(void* a_value, void* a_allocator,
			[[maybe_unused]] ICondition* a_outerCondition) override
		{
			_wrappedCondition->Serialize(a_value, a_allocator, this);
		}
		void PreInitialize() override { _wrappedCondition->PostInitialize(); }
		void PostInitialize() override { _wrappedCondition->PostInitialize(); }

		[[nodiscard]] RE::BSString GetArgument() const override { return _wrappedCondition->GetArgument(); }
		[[nodiscard]] RE::BSString GetCurrent(RE::TESObjectREFR* a_refr) const override
		{
			return _wrappedCondition->GetCurrent(a_refr);
		}
		[[nodiscard]] RE::BSString GetRequiredPluginName() const override
		{
			return SKSE::PluginDeclaration::GetSingleton()->GetName().data();
		}
		[[nodiscard]] RE::BSString GetRequiredPluginAuthor() const override
		{
			return SKSE::PluginDeclaration::GetSingleton()->GetAuthor().data();
		}

		[[nodiscard]] bool IsDisabled() const override { return _wrappedCondition->IsDisabled(); }
		void SetDisabled(bool a_bDisabled) override { _wrappedCondition->SetDisabled(a_bDisabled); }
		[[nodiscard]] bool IsNegated() const override { return _wrappedCondition->IsNegated(); }
		void SetNegated(bool a_bNegated) override { _wrappedCondition->SetNegated(a_bNegated); }

		[[nodiscard]] std::uint32_t GetNumComponents() const override
		{
			return _wrappedCondition->GetNumComponents();
		}
		[[nodiscard]] IConditionComponent* GetComponent(std::uint32_t a_index) const override
		{
			return _wrappedCondition->GetComponent(a_index);
		}
		IConditionComponent* AddComponent(ConditionComponentFactory a_factory, const char* a_name,
			const char* a_description = "") override
		{
			return _wrappedCondition->AddComponent(a_factory, a_name, a_description);
		}

		[[nodiscard]] ConditionAPIVersion GetConditionAPIVersion() const override
		{
			return ConditionAPIVersion::Latest;
		}
		[[nodiscard]] ICondition* GetWrappedCondition() const override { return _wrappedCondition.get(); }

		IConditionComponent* AddBaseComponent(ConditionComponentType a_componentType,
			const char* a_name, const char* a_description = "");

		template <class T>
		static ICondition* CreateCondition()
		{
			return new T();
		}

		template <class T>
		static ConditionFactory GetFactory()
		{
			return &CreateCondition<T>;
		}

	protected:
		std::unique_ptr<ICondition> _wrappedCondition = nullptr;

	protected:
		[[nodiscard]] ConditionType GetConditionTypeImpl() const override
		{
			return ConditionType::kCustom;
		}

	public:
		[[nodiscard]] EssentialState GetEssentialImpl() const override
		{
			return _wrappedCondition->GetEssentialImpl();
		}
		void SetEssential(EssentialState a_essentialState) override
		{
			_wrappedCondition->SetEssential(a_essentialState);
		}

		[[nodiscard]] RE::BSString GetComment() const override
		{
			return _wrappedCondition->GetComment();
		}
		void SetComment(const char* a_comment) override { _wrappedCondition->SetComment(a_comment); }
	};
}

namespace OAR_API::Conditions
{
	// Available Open Animation Replacer interface versions
	enum class InterfaceVersion : std::uint8_t
	{
		V1,
		V2,
		V3,
		Latest = V3
	};

	// Error types that may be returned by Open Animation Replacer
	enum class APIResult : std::uint8_t
	{
		OK,
		AlreadyRegistered,
		Invalid,
		Failed
	};

	// Open Animation Replacer's conditions interface
	class IConditionsInterface2
	{
	public:
		[[nodiscard]] virtual APIResult AddCustomCondition(SKSE::PluginHandle a_myPluginHandle,
			const char* a_myPluginName, REL::Version a_myPluginVersion, const char* a_conditionName,
			::Conditions::ConditionFactory a_conditionFactory) noexcept = 0;

		[[nodiscard]] virtual ::Conditions::ConditionFactory GetWrappedConditionFactory() noexcept = 0;

		[[nodiscard]] virtual ::Conditions::ConditionComponentFactory GetConditionComponentFactory(
			::Conditions::ConditionComponentType a_componentType) noexcept = 0;
	};

	using IConditionsInterface = IConditionsInterface2;

	using _RequestPluginAPI_Conditions = IConditionsInterface* (*)(InterfaceVersion a_interfaceVersion,
		const char* a_pluginName, REL::Version a_pluginVersion);

	// Implemented locally in OARConditionTypes.cpp (GetProcAddress bridge).
	IConditionsInterface* GetAPI(InterfaceVersion a_interfaceVersion = InterfaceVersion::Latest);
}

extern OAR_API::Conditions::IConditionsInterface* g_oarConditionsInterface;
