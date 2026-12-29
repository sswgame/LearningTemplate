/**
 * @file UserSettingsSchema.h
 * @brief 사용자 설정(옵션 메뉴)의 스키마와 그 XML 로더를 정의합니다. 스키마는 카테고리, 설정 정의, 그래픽 품질 프리셋, 사용자 파일 버전 올리기 단계로 이루어집니다.
 *
 * 스키마는 사람이 편집하는 데이터(`*.settings.xml`)입니다. 엔진 파일(`engine/settings/engine.settings.xml`) 위에 게임 파일(팩 설정의
 * `_userSettingsSchema`)을 덧붙입니다. 코드가 가진 것은 이름으로 고르는 핸들러 레지스트리(`UserSettingsHandlerRegistry`)뿐입니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/BitUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class ReflectBuiltinType : uint8;
    struct HardwareDetectionResult;
    class ValidationContext;

    class CommandLine;
    class DataPath;
    struct EngineDefaultAssets;
    class GlobalVariableManager;
    class UserSettingsHandlerRegistry;
    class XMLNode;

    /**
     * @brief 설정 값의 종류입니다. 값은 늘 정규화한 글(`UserSettingsSchema::normalizeValue`)로 다닙니다.
     * @details 종류를 더하면 여기와 성질 표(`UserSettingsSchema::getTypeTraits`) 한 줄입니다(줄이 빠지면 컴파일되지 않습니다).
     */
    ENUM()
    enum class UserSettingType : uint8
    {
        Bool,       ///< `true` · `false`
        Int,        ///< 정수입니다. min, max, step 이 있습니다.
        Float,      ///< 실수입니다. min, max, step 이 있습니다.
        Enum,       ///< 선택지 이름 하나(`<Option value=…>` 또는 `optionsFrom` 공급자)
        KeyBinding, ///< 입력 슬롯 글(`InputKey`). 빈 글은 "입력 맵의 기본 바인딩" 입니다.
        String,     ///< 자유 텍스트입니다.
        Count,      ///< 끝 표식(종류 수). 값으로 쓰지 않는다
    };

    /** @brief 값이 대상에 닿는 때입니다. */
    ENUM()
    enum class UserSettingApplyTiming : uint8
    {
        Immediate,    ///< 보류 값을 넣는 즉시 대상에 미리 적용합니다(볼륨 슬라이더). `revertPending` 이 되돌립니다.
        OnConfirm,    ///< `applyPending` 때 적용합니다.
        NeedsRestart, ///< `applyPending` 때 저장만 하고, 다음 실행의 기동 적용에서 닿습니다(`isRestartRequired`).
    };

    /** @brief 값을 받는 대상의 종류입니다. */
    ENUM()
    enum class UserSettingTargetType : uint8
    {
        None,           ///< 대상이 없습니다. 게임 코드가 `UserSettingsSubsystem::getValue` 와 변경 통보로 읽습니다(난이도 등).
        GlobalVariable, ///< 전역 변수(`target="gv_<이름>"`)입니다. `GlobalVariableInfo::setValueFromString` 으로 넣습니다.
        Handler,        ///< 이름 붙은 핸들러(`target="<이름>"`)입니다. `UserSettingsHandlerRegistry` 에서 찾습니다.
        Count,          ///< 끝 표식(종류 수). 값으로 쓰지 않는다
    };

    /** @brief 사용자 파일 버전 올리기 단계의 동작입니다. */
    ENUM()
    enum class UserSettingsUpgradeOperation : uint8
    {
        Rename,   ///< 키 이름을 바꿉니다(`key` → `to`).
        Remove,   ///< 키를 버립니다.
        MapValue, ///< 키의 값이 `from` 이면 `to` 로 바꿉니다(선택지 이름 바꾸기).
        Scale,    ///< 숫자 값에 `scale` 을 곱합니다(0~100 → 0~1).
    };

    /**
     * @brief 설정이 보이고 적용되는 플랫폼입니다(`platforms="Windows, Linux"`).
     * @details 빌드 플랫폼(`build::Platform`)과 같은 목록에서 나와 값이 같다 — `UserSettingsSchema::getCurrentPlatform` 이 그대로 옮긴다.
     */
    ENUM()
    enum class UserSettingPlatform : uint8
    {
#define SW_USER_SETTING_PLATFORM_ENUMERATOR( id, text, macro ) id,
        SW_BUILD_PLATFORM_LIST( SW_USER_SETTING_PLATFORM_ENUMERATOR )
#undef SW_USER_SETTING_PLATFORM_ENUMERATOR
    };

    /** @brief `<EnabledWhen setting value notEqual>` 조건 하나 — "설정 @p _settingID 의 값이 @p _value 와 같다(다르다)" 입니다. 값은 어떤 글이든 된다(구분자 문법이 없다). */
    REFLECT()
    struct UserSettingCondition
    {
        REFLECT_BODY();

        PROPERTY( Name = "setting", Required )
        hashed_string _settingID{};
        PROPERTY( Required )
        string _value{};
        PROPERTY()
        bool _bNotEqual{ false }; ///< NOLINT(sw-bool-flag): 집합체다(리플렉션이 칸마다 읽는다). 값은 글이라 같음 · 다름만 있어 `CompareOp` 를 쓰지 않는다
    };

    /** @brief 열거형 설정의 선택지 하나입니다. */
    REFLECT()
    struct SW_API UserSettingOption
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _value{}; ///< 저장하고 비교하는 이름입니다.
        PROPERTY( Name = "text" )
        string _textKey{}; ///< 메뉴에 보일 로컬라이제이션 키(비면 `_value` 를 그대로 보입니다)
        PROPERTY()
        string _targetValue{}; ///< 전역 변수 대상에 넘길 글. 비면 선택지 순번(0 부터)입니다.

        /** @brief @p listOption 에서 이름(`_value`)이 @p value 와 같은 선택지입니다(철자 그대로 견준다). 없으면 nullptr 입니다. */
        [[nodiscard]] static const UserSettingOption* find( const vector<UserSettingOption>& listChoice, string_view value );
    };

    /**
     * @brief 설정 하나의 정의입니다. 스키마 XML 의 `<Setting>` 한 줄입니다.
     * @details 값은 정규화한 텍스트로 다룬다. bool 은 `true`/`false`, 숫자는 가장 짧은 왕복 표기, 열거형은 선택지 이름, 키는 `InputKey` 텍스트다.
     */
    REFLECT()
    struct SW_API UserSettingDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< `category.name` 형태의 id 입니다(사용자 파일의 키).
        PROPERTY()
        hashed_string _category{}; ///< 소속 카테고리 id
        PROPERTY( Name = "text" )
        string _textKey{}; ///< 메뉴 이름의 현지화 키입니다.
        PROPERTY( Name = "description" )
        string _descriptionKey{}; ///< 설명 로컬라이제이션 키(없으면 빈 글)
        PROPERTY( Name = "default" )
        string _defaultValue{}; ///< 정규화한 기본값입니다(게임 프리셋 덮어쓰기 전).
        PROPERTY( XMLForm = Repeated, Name = "Option" )
        vector<UserSettingOption> _listChoice{}; ///< 열거형 선택지(공급자를 쓰면 빈 목록)
        PROPERTY( Name = "optionsFrom" )
        hashed_string _optionProvider{}; ///< 런타임 선택지 공급자 이름(`optionsFrom`)
        PROPERTY( Name = "target" )
        hashed_string _targetName{}; ///< 대상 이름(전역 변수 이름 또는 핸들러 이름). 종류는 `targetType` 칸이 정한다
        PROPERTY( Name = "param" )
        string _targetParam{}; ///< 핸들러에 넘기는 인자입니다(`param`, 예: 버스 이름, 액션 이름).
        PROPERTY( XMLForm = Repeated, Name = "EnabledWhen" )
        vector<UserSettingCondition> _listEnabledCondition{}; ///< 모두 참일 때만 켜집니다(`<EnabledWhen setting value/>` 자식)
        PROPERTY( Name = "platforms" )
        vector<UserSettingPlatform> _listPlatform{}; ///< 그 플랫폼에서만 보이고 적용됩니다. 비면 모든 플랫폼이다
        PROPERTY()
        hashed_string _action{}; ///< 키 바인딩의 입력 맵 액션입니다.
        PROPERTY()
        hashed_string _context{}; ///< 키 바인딩: 겹침을 보는 범위(입력 맵 레이어). 비면 바인딩의 레이어입니다.
        PROPERTY( Name = "min" )
        float64 _minValue{ 0.0 }; ///< 숫자의 아래 끝입니다.
        PROPERTY( Name = "max" )
        float64 _maxValue{ 0.0 }; ///< 숫자의 위 끝입니다.
        PROPERTY( Name = "step", Min = 0.0 )
        float64 _step{ 0.0 }; ///< 숫자의 눈금입니다(0 이면 연속).
        PROPERTY( Min = 0.0, Units = s )
        Duration _confirm{}; ///< 0 보다 크면 바뀐 값을 그 시간 안에 확인하지 않으면 되돌립니다(화면 모드).
        PROPERTY( Max = 15 )
        uint32 _bindIndex{ 0 }; ///< 키 바인딩에서 액션의 몇 번째 바인딩인지입니다.
        uint32 _order{ 0 };     ///< 스키마에 적힌 순서(카테고리 안 표시 순서)
        PROPERTY( Required )
        UserSettingType _type{ UserSettingType::Bool };
        PROPERTY( Name = "apply" )
        UserSettingApplyTiming _applyTiming{ UserSettingApplyTiming::OnConfirm };
        PROPERTY( Name = "targetType" )
        UserSettingTargetType _targetType{ UserSettingTargetType::None }; ///< `target` 이름의 종류입니다. 키 바인딩은 적지 않으면 입력 맵 리바인딩 핸들러다

        /** @brief 플랫폼 @p platform 에서 보이고 적용되면 true 입니다(`platforms` 를 적지 않으면 모든 플랫폼). */
        [[nodiscard]] bool isOnPlatform( UserSettingPlatform platform ) const;
    };

    /** @brief 설정 카테고리(메뉴 탭) 하나입니다. */
    REFLECT()
    struct SW_API UserSettingCategoryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "text" )
        string _textKey{};
        uint32 _order{ 0 };
    };

    /** @brief 프리셋 하나가 정하는 값 하나입니다. */
    REFLECT()
    struct SW_API ScalabilityPresetValue
    {
        REFLECT_BODY();

        PROPERTY( Name = "setting", Required )
        hashed_string _settingID{};
        PROPERTY()
        string _value{};
    };

    /** @brief 그래픽 품질 프리셋 하나(Low, Medium, High, Ultra)입니다. 묶인 설정마다 값 하나를 가집니다. */
    REFLECT()
    struct SW_API ScalabilityPresetDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{}; ///< 번들 설정(`graphics.quality`)의 선택지 이름입니다.
        PROPERTY( XMLForm = Repeated, Name = "Value" )
        vector<ScalabilityPresetValue> _listValue{};
    };

    /** @brief 첫 실행에 프리셋을 고르는 규칙 하나입니다. 조건을 모두 넘는 첫 규칙이 이깁니다. */
    REFLECT()
    struct SW_API ScalabilityAutoDetectRule
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _preset{};
        PROPERTY( Name = "minCores", Max = 4096 )
        uint32 _minLogicalCoreCount{ 0 };
        PROPERTY( Name = "minMemoryMb", Max = 1073741824 )
        uint32 _minSystemMemoryMb{ 0 };
        PROPERTY( Name = "minGPUMemoryMb", Max = 1073741824 )
        uint32 _minGPUMemoryMb{ 0 }; ///< 기본 어댑터의 전용 비디오 메모리 하한. 0 이면 보지 않는다. 메모리를 못 읽은 기계(0)는 하한이 있는 규칙에 맞지 않는다.
        PROPERTY( Name = "platform" )
        string _platform{}; ///< 이 플랫폼(`build::kPlatformName`)에서만 맞는다. 비면 모든 플랫폼이다 — 휴대 기기 줄을 데스크톱 줄보다 앞에 둔다
        PROPERTY( Name = "requireNativeBindless" )
        bool _bRequireNativeBindless{ false }; ///< NOLINT(sw-bool-flag): 집합체다(리플렉션이 칸마다 읽는다) — C++17 비트필드는 기본값을 둘 수 없다
        PROPERTY( Name = "requireMultiDrawIndirect" )
        bool _bRequireMultiDrawIndirect{ false }; ///< NOLINT(sw-bool-flag): 집합체다(리플렉션이 칸마다 읽는다) — C++17 비트필드는 기본값을 둘 수 없다
        PROPERTY( Name = "requireGPUCulling" )
        bool _bRequireGPUCulling{ false }; ///< NOLINT(sw-bool-flag): 집합체다(리플렉션이 칸마다 읽는다) — C++17 비트필드는 기본값을 둘 수 없다

        /** @brief @p probe 가 이 규칙의 하한 · 플랫폼 · RHI 능력을 모두 넘으면 true 입니다(언리얼 Scalability 의 장치 프로필 · 유니티 Quality 의 플랫폼 기본과 같은 자리, 기억). */
        [[nodiscard]] bool matches( const HardwareDetectionResult& probe ) const;
    };

    /**
     * @brief 그래픽 품질 번들입니다(언리얼 Scalability, 유니티 Quality Settings 에 해당).
     * @details 번들 설정(`_settingID`, 열거형)을 프리셋 이름으로 바꾸면 묶인 설정들이 그 프리셋 값이 되고, 묶인 설정을 하나라도 프리셋과 다르게 바꾸면
     *          번들 설정이 `_customValue`("custom")가 된다.
     */
    REFLECT()
    struct SW_API ScalabilityGroupDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "setting", Required )
        hashed_string _settingID{};
        PROPERTY( Name = "custom" )
        string _customValue{};
        PROPERTY( XMLForm = Repeated, Name = "Preset" )
        vector<ScalabilityPresetDef> _listPreset{};
        PROPERTY( XMLForm = Repeated, Name = "AutoDetect" )
        vector<ScalabilityAutoDetectRule> _listAutoDetectRule{}; ///< 적은 차례대로 본다(조건을 모두 넘는 첫 규칙이 이긴다)
        PROPERTY()
        hashed_string _autoDetectFallback{}; ///< 어느 규칙에도 맞지 않을 때의 프리셋입니다.
    };

    /** @brief 사용자 파일 버전 올리기 한 단계입니다. 단계를 적은 스키마 주인의 판이 `_fromVersion` 인 파일에 적용해 다음 판으로 만듭니다. */
    REFLECT()
    struct SW_API UserSettingsUpgradeStep
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _key{};
        PROPERTY( Name = "to" )
        string _newKey{};
        PROPERTY( Name = "valueFrom" )
        string _fromValue{};
        PROPERTY( Name = "valueTo" )
        string _toValue{};
        PROPERTY()
        float64 _scale{ 1.0 };
        PROPERTY( Name = "version", Max = 1048576 )
        uint32 _fromVersion{ 0 };
        PROPERTY( Name = "op", Required )
        UserSettingsUpgradeOperation _operation{ UserSettingsUpgradeOperation::Rename };
    };

    /** @brief 스키마 파일 루트(`<UserSettingsSchema owner version>`)의 칸입니다. 판을 적지 않으면 0 이다. */
    REFLECT()
    struct SW_API UserSettingsSchemaRootParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _owner{}; ///< 판 번호의 주인(`engine` · `game` · `debughud`). 사용자 파일의 `versions` 키다.
        PROPERTY( Max = 1048576 )
        uint32 _version{ 0 };
    };

    /**
     * @brief `<Override>` 하나입니다. 뒤에 덧붙이는 스키마(게임)가 앞서 읽은 설정 항목을 메뉴에서 숨기거나 숫자 범위를 바꿉니다. 기본값은 `_mapUserSettingDefault` 가 바꿉니다.
     * @details 숨긴 항목도 저장된 값과 기본값은 그대로 적용된다(메뉴에서만 뺀다).
     */
    REFLECT()
    struct SW_API UserSettingOverrideDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "setting", Required )
        hashed_string _settingID{};
        PROPERTY( Name = "hidden" )
        bool _bHidden{ false };
        PROPERTY( Name = "min" )
        optional<float64> _minValue{}; ///< 숫자 설정의 좁힌 범위입니다. `max` 와 함께 적는다
        PROPERTY( Name = "max" )
        optional<float64> _maxValue{};
    };

    /**
     * @brief 스키마 파일 하나(판 번호의 주인 하나)의 판과 올림 단계입니다.
     * @details 판은 주인마다 따로 센다(언리얼 `FCustomVersion` 과 같은 이유) — 번호 하나를 여러 스키마가 나눠 쓰면 큰 쪽이 작은 쪽의 올림을 가린다.
     */
    struct UserSettingsSchemaOwner
    {
        hashed_string                   _owner{};
        uint32                          _version{ 0 };
        vector<UserSettingsUpgradeStep> _listUpgradeStep{};
    };

    /**
     * @brief 설정 값 하나를 넣거나 정규화한 결과입니다.
     * @details 정규화(`UserSettingsSchema::normalizeValue`)는 값만 보므로 `Accepted` · `Clamped` · `Rejected` 만 낸다. 나머지는 보류 값을 넣는 쪽(`UserSettingsSubsystem`)이 설정 상태를 보고 낸다.
     *          받은 결과를 앞에, 받지 못한 까닭을 `Rejected` 부터 뒤에 둔다 — `UserSettingsSchema::isTaken` 이 이 차례로 가른다.
     */
    ENUM()
    enum class UserSettingSetResult : uint8
    {
        Accepted  ENUMERATOR( Text = "accepted" ),        ///< 그대로 받았습니다.
        Clamped   ENUMERATOR( Text = "clamped" ),         ///< 범위나 눈금으로 보정해 받았습니다.
        Unchanged ENUMERATOR( Text = "unchanged" ),       ///< 이미 그 값입니다.
        Rejected  ENUMERATOR( Text = "value rejected" ),  ///< 형식이 틀리거나 선택지에 없습니다.
        Unknown   ENUMERATOR( Text = "unknown setting" ), ///< 그런 설정이 없습니다.
        Disabled  ENUMERATOR( Text = "disabled" ),        ///< 의존 조건이나 플랫폼 때문에 지금 바꿀 수 없습니다.
        Conflict  ENUMERATOR( Text = "key conflict" ),    ///< 키 바인딩이 다른 액션과 겹침(맞바꾸기를 고르지 않았거나 맞바꿀 수 없음)
    };

    /**
     * @brief 설정 종류 하나의 성질입니다. 종류마다 다른 데이터와 코드(값 정규화 · 값의 모양 · 전역 변수 대상 · 옵션 메뉴의 행)는 이 표의 한 줄에서 읽습니다.
     * @details 표는 `UserSettingsSchema::getTypeTraits` 가 돌려줍니다.
     */
    struct UserSettingTypeTraits
    {
        /** @brief 앞뒤 공백을 뗀 글 @p value 를 정규화합니다(`UserSettingsSchema::normalizeValue` 가 부릅니다). */
        UserSettingSetResult ( *_pNormalize )( const UserSettingDef& def, string_view value, string& outValue );
        uint32             _globalVariableTypeMask; ///< 대상으로 받을 수 있는 전역 변수 타입 비트(`BitUtil::bit( GlobalVariableType )`)입니다.
        ReflectBuiltinType _valueType;              ///< 값의 모양(`Bool` · `Number` · `Text`) — 사용자 파일(JSON)과 UI 바인딩이 따른다. `Number` 는 min · max · step 이 있다
        bool               _bInteger;               ///< 값이 정수입니다.
        bool               _bChoices;               ///< 선택지(공급자나 `<Option>`) 가운데 하나를 고릅니다.
        const utf8*        _pRowValueProperty;      ///< 옵션 메뉴 행의 값 위젯 필드(설정 바인딩 규약)입니다. 키 바인딩은 버튼이라 nullptr 입니다.
        /** @brief 옵션 메뉴의 행 문서(엔진 기본 에셋 표의 칸)입니다. @p bNavigation 은 패드 탐색 모드의 행입니다. */
        const DataPath& ( *_pGetRowDocument )( const EngineDefaultAssets& assets, bool bNavigation );
    };

    /** @brief 값 하나를 대상에 넣는 데 드는 것입니다. */
    struct UserSettingTargetApplyParams
    {
        const UserSettingDef&              _def;
        const string&                      _value; ///< 정규화한 값
        GlobalVariableManager*             _pGlobalVariableManager;
        const CommandLine*                 _pCommandLine;
        const UserSettingsHandlerRegistry& _registry;
        bool                               _bStartup; ///< 기동이나 다시 적용이면 true 이고, 메뉴에서 바꾼 값이면 false 입니다.
        bool                               _bDefault; ///< 값이 기본값과 같으면 true
    };

    /** @brief 대상 종류 하나의 성질입니다. 검사와 적용을 함께 두어 대상 종류를 더할 때 고치는 곳이 표의 한 줄입니다(`UserSettingsSchema::getTargetTraits`). */
    struct UserSettingTargetTraits
    {
        /** @brief 설정 @p def 의 대상이 맞는지 봅니다. 문제가 있으면 로그를 남기고 false 입니다. */
        bool ( *_pValidate )( const UserSettingDef& def, const UserSettingsHandlerRegistry& registry, GlobalVariableManager* pGlobalVariableManager );
        /** @brief 값을 대상에 넣습니다. 넣지 못하면 false 입니다. */
        bool ( *_pApply )( const UserSettingTargetApplyParams& params );
    };

    /**
     * @class UserSettingsSchema
     * @brief 엔진 스키마 위에 게임 스키마를 덧붙인 설정 정의 전체입니다.
     * @details 덧붙이기는 새 카테고리, 새 설정, 새 품질 번들, 새 판 주인(자기 판 · 올림 단계)만 더한다. 이미 있는 id · 주인을 다시 정의하면 로드 오류다.
     *          게임마다 다른 기본값은 팩 설정(`PackEngineSettings::_mapUserSettingDefault`)이 준다. 모르는 요소, 속성, 열거자 이름도 로드 오류다.
     */
    class SW_API UserSettingsSchema
    {
    public:
        /** @brief 키 바인딩 설정이 대상을 적지 않았을 때 쓰는 핸들러입니다(입력 맵 리바인딩). */
        static constexpr utf8 kKeyBindingHandler[] = "input.keyBinding";

        UserSettingsSchema();

        /** @brief 모든 정의를 비웁니다. */
        void clear();

        /** @brief 에셋 경로의 스키마 XML 을 읽어 덧붙입니다. 실패하면 아무것도 더하지 않습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 스키마 XML 글을 읽어 덧붙입니다. 실패하면 아무것도 더하지 않습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );

        /**
         * @brief 정의 전체를 검사합니다. 범위, 기본값, 선택지, 의존 대상, 품질 번들, 핸들러와 전역 변수 이름을 확인합니다.
         * @param registry 핸들러와 선택지 공급자 이름을 대조할 레지스트리입니다.
         * @param pGlobalVariableManager 전역 변수 대상을 대조할 테이블입니다. nullptr 이면 전역 변수 검사를 건너뜁니다.
         * @return 문제가 하나라도 있으면 false 입니다(모두 오류로 알립니다).
         */
        [[nodiscard]] bool validate( const UserSettingsHandlerRegistry& registry, GlobalVariableManager* pGlobalVariableManager ) const;

        /**
         * @brief @p text 를 @p def 의 정규화한 텍스트로 바꿉니다. 숫자는 범위와 눈금에 맞춰 고칩니다(Clamped).
         * @details 선택지를 공급자에서 받는 열거형은 여기서 선택지를 보지 않는다(`UserSettingsSubsystem` 가 공급자로 확인한다). 키 바인딩의 빈 텍스트는
         *          "기본 바인딩" 으로 받는다.
         */
        static UserSettingSetResult normalizeValue( const UserSettingDef& def, string_view text, string& outValue );
        /** @brief 값을 받은 결과면 true 입니다(고쳐 받음 · 이미 그 값 포함). 받은 결과는 열거에서 `Rejected` 앞에 선다. */
        static constexpr bool isTaken( UserSettingSetResult result ) { return result < UserSettingSetResult::Rejected; }

        /** @brief @p type 의 성질 표 한 줄입니다. */
        static const UserSettingTypeTraits& getTypeTraits( UserSettingType type );
        /** @brief @p type 대상의 성질 표 한 줄입니다. */
        static const UserSettingTargetTraits& getTargetTraits( UserSettingTargetType type );
        /** @brief 이 빌드의 플랫폼입니다(`UserSettingDef::isOnPlatform` 에 넘긴다). */
        [[nodiscard]] static UserSettingPlatform getCurrentPlatform();

        /** @brief 읽은 스키마 파일마다 판 번호의 주인 · 판 · 올림 단계입니다(읽은 순서). */
        const vector<UserSettingsSchemaOwner>& getOwners() const { return _listOwner; }
        /** @brief 주인 @p owner 를 찾습니다. 없으면 nullptr 입니다. */
        const UserSettingsSchemaOwner*        findOwner( const hashed_string& owner ) const;
        const vector<UserSettingCategoryDef>& getCategories() const { return _listCategory; }
        const vector<UserSettingDef>&         getSettings() const { return _listSetting; }
        const vector<ScalabilityGroupDef>&    getScalabilityGroups() const { return _listScalabilityGroup; }

        /** @brief id 로 설정을 찾습니다. 없으면 nullptr 입니다. */
        const UserSettingDef* findSetting( const hashed_string& id ) const;
        /** @brief `<Override hidden="true">` 로 메뉴에서 뺀 설정이면 true 입니다. */
        bool isHidden( const hashed_string& id ) const;
        /** @brief id 로 설정의 순번(`getSettings` 안)을 찾습니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findSettingIndex( const hashed_string& id ) const;
        /** @brief id 로 카테고리를 찾습니다. 없으면 nullptr 입니다. */
        const UserSettingCategoryDef* findCategory( const hashed_string& id ) const;
        /** @brief @p settingID 가 번들 설정이거나 묶인 설정인 품질 번들입니다. 없으면 nullptr 입니다. */
        const ScalabilityGroupDef* findScalabilityGroupOf( const hashed_string& settingID ) const;

    private:
        [[nodiscard]] bool loadRoot( const XMLNode& root, ValidationContext& context );
        void               rebuildIndex();

    private:
        vector<UserSettingCategoryDef>       _listCategory;
        vector<UserSettingDef>               _listSetting;
        vector<ScalabilityGroupDef>          _listScalabilityGroup;
        vector<UserSettingsSchemaOwner>      _listOwner;
        vector<hashed_string>                _listHiddenSetting;
        unordered_map<hashed_string, uint32> _mapSettingIndex; ///< id 에서 `_listSetting` 인덱스를 찾는 맵입니다.
    };
} // namespace sw
