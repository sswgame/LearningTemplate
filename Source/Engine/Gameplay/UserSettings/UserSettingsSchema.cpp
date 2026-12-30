#include "pch.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/EnumUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/UserSettings/HardwareDetectionResult.h"
#include "Engine/Gameplay/UserSettings/UserSettingsHandlerRegistry.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 스키마 파일 루트(`<UserSettingsSchema owner version>`)의 칸입니다. 판을 적지 않으면 0 이다. */
    REFLECT()
    struct UserSettingsSchemaRootParams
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
    struct UserSettingOverrideDef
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

    bool ScalabilityAutoDetectRule::matches( const HardwareDetectionResult& probe ) const
    {
        const bool             bHardware     = probe._logicalCoreCount >= _minLogicalCoreCount && probe._systemMemoryMb >= _minSystemMemoryMb && probe._gpuMemoryMb >= _minGPUMemoryMb;
        const bool             bPlatform     = _platform.empty() || StringUtil::equals( _platform, probe._platformName );
        const RHICapabilities& caps          = probe._rhiCapabilities;
        const bool             bCapabilities = ( _bRequireNativeBindless == false || caps._bNativeBindless != SW_FALSE ) && ( _bRequireMultiDrawIndirect == false || caps._bMultiDrawIndirect != SW_FALSE ) &&
                                               ( _bRequireGPUCulling == false || caps._bGPUCulling != SW_FALSE );
        return bHardware && bPlatform && bCapabilities;
    }

    namespace
    {
        struct UserSettingsSchemaInternal
        {
            static constexpr float64 kClampTolerance = MathUtil::kEpsilon; ///< 범위에 맞춘 값이 원래 값과 달라졌는가
            static constexpr float64 kRoundTolerance = 1.0e-9;             ///< 정수로 맞춘 값이 원래 값과 달라졌는가

            static constexpr uint32 kBooleanVariable = EnumUtil::bit<uint32>( GlobalVariableType::Boolean );
            static constexpr uint32 kInt32Variable   = EnumUtil::bit<uint32>( GlobalVariableType::Int32 );
            static constexpr uint32 kFloatVariable   = EnumUtil::bit<uint32>( GlobalVariableType::Float );
            static constexpr uint32 kStringVariable  = EnumUtil::bit<uint32>( GlobalVariableType::String );
            static constexpr uint32 kEnumVariable    = EnumUtil::bit<uint32>( GlobalVariableType::Enum );

            /** @brief 숫자를 범위와 눈금에 맞춥니다. 바뀌었으면 true 입니다. */
            static bool fitNumber( const UserSettingDef& def, float64& inoutValue )
            {
                const float64 original = inoutValue;
                if ( def._step > 0.0 )
                    inoutValue = def._minValue + MathUtil::snapToStep( inoutValue - def._minValue, def._step );
                inoutValue = MathUtil::clamp( inoutValue, def._minValue, def._maxValue );
                return MathUtil::abs( inoutValue - original ) > kClampTolerance;
            }

            // ------------------------------------------------------------------------------
            // 종류별 값 정규화 — 성질 표의 칸이다. 받는 @p value 는 앞뒤 공백을 뗀 글이다.
            // ------------------------------------------------------------------------------

            [[nodiscard]] static UserSettingSetResult normalizeBool( const UserSettingDef& /*def*/, string_view value, string& outValue )
            {
                bool bValue{ false };
                if ( StringUtil::tryParseBool( value, bValue ) == false )
                    return UserSettingSetResult::Rejected;
                outValue = bValue ? "true" : "false";
                return UserSettingSetResult::Accepted;
            }

            [[nodiscard]] static UserSettingSetResult normalizeInteger( const UserSettingDef& def, string_view value, string& outValue )
            {
                float64 number{ 0.0 };
                if ( StringUtil::parseDouble( value, number ) == false )
                    return UserSettingSetResult::Rejected;
                const float64 rounded  = MathUtil::round( number );
                float64       fitted   = rounded;
                const bool    bClamped = fitNumber( def, fitted ) || MathUtil::abs( rounded - number ) > kRoundTolerance;
                outValue               = to_string( MathUtil::roundToInt<int64>( fitted ) );
                return bClamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;
            }

            [[nodiscard]] static UserSettingSetResult normalizeReal( const UserSettingDef& def, string_view value, string& outValue )
            {
                float64 number{ 0.0 };
                if ( StringUtil::parseDouble( value, number ) == false )
                    return UserSettingSetResult::Rejected;
                const bool bClamped = fitNumber( def, number );
                outValue            = to_string( static_cast<float32>( number ) ); // float32 를 거쳐 `0.15000000000000002` 같은 꼬리를 없앤다(최단 왕복 표기)
                return bClamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;
            }

            [[nodiscard]] static UserSettingSetResult normalizeChoice( const UserSettingDef& def, string_view value, string& outValue )
            {
                if ( def._listChoice.empty() || def._optionProvider.empty() == false )
                {
                    // 선택지를 공급자에서 받는 열거형은 여기서 형식만 본다(빈 텍스트는 "자동"). 공급자와 고정 선택지를 함께 적은 설정의 고정 선택지는
                    // 공급자가 비었을 때의 대체 목록이라, 공급자가 주는 값(모니터 해상도)을 막지 않는다.
                    outValue = string( value );
                    return UserSettingSetResult::Accepted;
                }
                const UserSettingOption* const pOption = UserSettingOption::find( def._listChoice, value );
                if ( pOption == nullptr )
                    return UserSettingSetResult::Rejected;
                outValue = pOption->_value;
                return UserSettingSetResult::Accepted;
            }

            [[nodiscard]] static UserSettingSetResult normalizeKeyBinding( const UserSettingDef& /*def*/, string_view value, string& outValue )
            {
                if ( value.empty() )
                {
                    outValue.clear();
                    return UserSettingSetResult::Accepted;
                }
                InputKey slot;
                if ( InputKey::tryParse( value, slot ) == false )
                    return UserSettingSetResult::Rejected;
                outValue = InputKey::toText( slot );
                return UserSettingSetResult::Accepted;
            }

            [[nodiscard]] static UserSettingSetResult normalizeText( const UserSettingDef& /*def*/, string_view value, string& outValue )
            {
                outValue = string( value );
                return UserSettingSetResult::Accepted;
            }

            // ------------------------------------------------------------------------------
            // 스키마 읽기 — `loadRoot` 가 요소마다 부른다. 반환값은 "오류 없음"이다(false 여도 읽기는 이어 가 모든 오류를 로그로 보인다).
            // ------------------------------------------------------------------------------

            /** @brief `readElement` 의 결과 — 읽은 정의와 오류 없음. */
            template <typename T>
            struct ElementRead
            {
                T    _def;
                bool _bOk;
            };

            /**
             * @brief 자식 원소 칸이 없는 원소 하나를 스키마 @p T(정의 구조체 자체)로 읽고, 자식 원소가 없는지 봅니다. 자식 원소 칸이 있는 형식(`<Setting>` · `<Scalability>`)은 칸 읽기가 자식까지 본다.
             * @details 값으로 돌려준다 — 출력 인자로 받으면 부르는 쪽이 먼저 넣은 칸(표시 순서)을 읽은 값이 덮어썼다.
             */
            template <typename T>
            [[nodiscard]] static ElementRead<T> readElement( const XMLNode& node, ValidationContext& context )
            {
                auto [def, bOk] = XMLFields::readProperties<T>( node, context );
                bOk             = XMLFields::hasOnlyFieldChildren<T>( node, context ) && bOk;
                return ElementRead<T>{ std::move( def ), bOk };
            }

            /** @brief `<Category>` 하나를 읽습니다. id 가 비면 @p outCategory 의 id 가 비어 있어 호출한 쪽이 목록에 넣지 않습니다. */
            [[nodiscard]] static bool readCategory( const XMLNode& node, uint32 order, ValidationContext& context, UserSettingCategoryDef& outCategory )
            {
                auto [category, bOk] = readElement<UserSettingCategoryDef>( node, context );
                outCategory          = std::move( category );
                outCategory._order   = order;
                return bOk;
            }

            /**
             * @brief `<Setting>` 하나(`<Option>` · `<EnabledWhen>` 자식 포함)를 읽습니다. id 가 비면 @p outDef 는 목록에 넣지 않습니다. 기본값은 정규화해 둡니다.
             * @details 칸은 모두 `UserSettingDef` 의 PROPERTY 가 읽는다. 여기는 칸끼리 걸린 규칙(대상의 종류와 이름 · 숫자 설정의 범위)만 본다.
             */
            [[nodiscard]] static bool readSetting( const XMLNode& node, uint32 order, ValidationContext& context, UserSettingDef& outDef )
            {
                PropertyWrittenSet written;
                auto [def, bOk] = XMLFields::readProperties<UserSettingDef>( node, context, written );
                outDef          = std::move( def );
                outDef._order   = order;
                // 대상은 종류와 이름을 함께 적는다 — 하나만 적으면 값이 갈 곳이 정해지지 않는다.
                const bool bTargetType = outDef._targetType != UserSettingTargetType::None;
                if ( bTargetType != ( outDef._targetName.empty() == false ) )
                {
                    context.addError( "UserSettingsSchema.SettingTargetHalf", "setting '%#' needs targetType (GlobalVariable | Handler) and target together", outDef._id.c_str() );
                    bOk = false;
                }
                if ( outDef._type == UserSettingType::KeyBinding && outDef._targetType == UserSettingTargetType::None )
                {
                    outDef._targetType = UserSettingTargetType::Handler;
                    outDef._targetName = hashed_string( UserSettingsSchema::kKeyBindingHandler );
                }
                // 숫자 설정의 범위는 필수다. 빠지면 칸 기본값 [0, 0] 이 되어 어떤 값이든 0 으로 접히고, `min <= max` 검사는 그것을 걸러 내지 못한다.
                const bool bRangeWritten = written.isWritten( outDef, outDef._minValue ) && written.isWritten( outDef, outDef._maxValue );
                if ( UserSettingsSchema::getTypeTraits( outDef._type )._valueType == ReflectBuiltinType::Number && bRangeWritten == false )
                {
                    context.addError( "UserSettingsSchema.NumericSettingNeedsRange", "numeric setting '%#' needs both min and max", outDef._id.c_str() );
                    bOk = false;
                }

                // 기본값을 정규화해 둔다(`0.50` → `0.5`). 범위 밖이나 형식 오류는 그대로 두어 검사(`validate`)가 알린다.
                string normalized;
                if ( UserSettingsSchema::normalizeValue( outDef, outDef._defaultValue, normalized ) == UserSettingSetResult::Accepted )
                    outDef._defaultValue = normalized;
                return bOk;
            }

            // ------------------------------------------------------------------------------
            // 스키마 검사 — `validate` 가 설정 · 품질 번들마다 부른다. 반환값은 "문제 없음"이다(문제가 있어도 이어 가 모두 알린다).
            // ------------------------------------------------------------------------------

            /** @brief 열거형 설정의 선택지(공급자나 `<Option>` 이 있는지, 공급자 이름, 겹침)를 검사합니다. */
            [[nodiscard]] static bool validateEnumSetting( const UserSettingDef& def, const UserSettingsHandlerRegistry& registry )
            {
                bool              bOk          = true;
                const utf8* const pID          = def._id.c_str();
                const bool        bHasProvider = def._optionProvider.empty() == false;
                if ( bHasProvider == false && def._listChoice.empty() )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.EnumSettingNeitherOption", "enum setting '%#' has neither <Option> children nor optionsFrom", pID );
                    bOk = false;
                }
                if ( bHasProvider && registry.hasOptionProvider( def._optionProvider ) == false )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingNamesUnknownOption", "setting '%#' names an unknown option provider '%#'", pID, def._optionProvider.c_str() );
                    bOk = false;
                }
                for ( size_t optionIndex = 0; optionIndex < def._listChoice.size(); ++optionIndex )
                {
                    for ( size_t otherIndex = optionIndex + 1; otherIndex < def._listChoice.size(); ++otherIndex )
                    {
                        if ( StringUtil::equals( def._listChoice[optionIndex]._value, def._listChoice[otherIndex]._value ) )
                        {
                            SW_LOG_ERROR_ID( "UserSettingsSchema.SettingListsOptionTwice", "setting '%#' lists option '%#' twice", pID, def._listChoice[optionIndex]._value );
                            bOk = false;
                        }
                    }
                }
                return bOk;
            }

            /** @brief 전역 변수 대상(이름, 종류 일치, 실수 변수를 모는 열거형의 targetValue)을 검사합니다. @p pGlobalVariableManager 가 없으면 건너뜁니다. */
            [[nodiscard]] static bool validateGlobalVariableTarget( const UserSettingDef&  def, const UserSettingsHandlerRegistry& /*registry*/,
                                                                    GlobalVariableManager* pGlobalVariableManager )
            {
                if ( pGlobalVariableManager == nullptr )
                    return true;
                const utf8* const         pID       = def._id.c_str();
                const GlobalVariableInfo* pVariable = pGlobalVariableManager->findVariable( def._targetName.c_str() );
                if ( pVariable == nullptr )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingTargetsUnknownGlobal", "setting '%#' targets an unknown global variable '%#'", pID, def._targetName.c_str() );
                    return false;
                }
                if ( ( UserSettingsSchema::getTypeTraits( def._type )._globalVariableTypeMask & EnumUtil::bit<uint32>( pVariable->_type ) ) == 0 )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingCannotDriveGlobal", "setting '%#' cannot drive global variable '%#' (type mismatch)", pID, def._targetName.c_str() );
                    return false;
                }
                bool bOk = true;
                if ( def._type == UserSettingType::Enum && pVariable->_type == GlobalVariableType::Float )
                {
                    // 실수 변수는 선택지 순번으로 채울 수 없다 — 모든 선택지가 수인 targetValue 를 가져야 한다(순번으로 떨어지는 길이 없다).
                    for ( const UserSettingOption& option : def._listChoice )
                    {
                        float32 parsed{ 0.0f };
                        if ( StringUtil::parseFloat( option._targetValue, parsed ) == false )
                        {
                            SW_LOG_ERROR_ID( "UserSettingsSchema.SettingDrivesFloatVariable", "setting '%#' drives float variable '%#' - option '%#' needs a numeric targetValue", pID, def._targetName.c_str(), option._value.c_str() );
                            bOk = false;
                        }
                    }
                }
                return bOk;
            }

            /** @brief 핸들러 대상(이름, 기본값과 선택지를 핸들러가 받는지)을 검사합니다. 핸들러가 받는 값을 아는 경우에는 지금 대조한다. 실행 중에 처음 알면 늦다. */
            [[nodiscard]] static bool validateHandlerTarget( const UserSettingDef& def, const UserSettingsHandlerRegistry& registry, GlobalVariableManager* /*pGlobalVariableManager*/ )
            {
                const utf8* const pID = def._id.c_str();
                if ( registry.hasHandler( def._targetName ) == false )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingTargetsUnknownHandler", "setting '%#' targets an unknown handler '%#'", pID, def._targetName.c_str() );
                    return false;
                }
                bool bOk = true;
                if ( registry.canAcceptValue( def._targetName, def._defaultValue ) == false )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingHandlerDoesNot", "setting '%#': handler '%#' does not accept the default '%#'", pID, def._targetName.c_str(), def._defaultValue );
                    bOk = false;
                }
                for ( const UserSettingOption& option : def._listChoice )
                {
                    if ( registry.canAcceptValue( def._targetName, option._value ) == false )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingHandlerDoesNot2", "setting '%#': handler '%#' does not accept option '%#'", pID, def._targetName.c_str(), option._value );
                        bOk = false;
                    }
                }
                return bOk;
            }

            [[nodiscard]] static bool validateNoTarget( const UserSettingDef& /*def*/, const UserSettingsHandlerRegistry& /*registry*/, GlobalVariableManager* /*pGlobalVariableManager*/ )
            {
                return true;
            }

            /** @brief 대상이 없는 설정은 게임 코드가 값을 읽어 가므로 넣을 것이 없습니다. */
            [[nodiscard]] static bool applyNoTarget( const UserSettingsSchema::SettingTargetTraits::ApplyParams& /*params*/ ) { return true; }

            [[nodiscard]] static bool applyGlobalVariableTarget( const UserSettingsSchema::SettingTargetTraits::ApplyParams& params )
            {
                const UserSettingDef& def       = params._def;
                GlobalVariableInfo*   pVariable = params._pGlobalVariableManager != nullptr ? params._pGlobalVariableManager->findVariable( def._targetName.c_str() ) : nullptr;
                if ( pVariable == nullptr )
                    return false;
                // 기동이나 다시 만들 때의 적용은 명령줄로 준 변수를 덮지 않는다. 실행 한 번의 값(명령줄)이 저장된 값(사용자 설정)을 이긴다(화면 설정과 같은 순서).
                // 메뉴에서 바꾼 값(_bStartup 이 false)은 덮는다. 플레이어가 지금 고른 값이기 때문이다.
                const bool bKeepCommandLineValue = params._bStartup && params._pCommandLine != nullptr && params._pCommandLine->isGlobalVariableProvided( def._targetName.view() );
                if ( bKeepCommandLineValue )
                    return true;
                if ( UserSettingsSchema::getTypeTraits( def._type )._bChoices == false )
                    return pVariable->setValueFromString( params._value );

                // 선택지 설정은 선택지의 `targetValue`, 없으면 선택지 순번을 넘긴다. 문자열 변수면 선택지 이름 그대로다.
                const UserSettingOption* const pOption = UserSettingOption::find( def._listChoice, params._value );
                if ( pVariable->isTextType() || pOption == nullptr )
                    return pVariable->setValueFromString( params._value );
                if ( pOption->_targetValue.empty() == false )
                    return pVariable->setValueFromString( pOption->_targetValue );
                return pVariable->setValue<int32>( static_cast<int32>( pOption - def._listChoice.data() ) );
            }

            [[nodiscard]] static bool applyHandlerTarget( const UserSettingsSchema::SettingTargetTraits::ApplyParams& params )
            {
                UserSettingApplyParams context;
                context._pDef     = &params._def;
                context._value    = params._value;
                context._param    = params._def._targetParam;
                context._bStartup = params._bStartup;
                context._bDefault = params._bDefault;
                return params._registry.invokeHandler( params._def._targetName, context );
            }

            /** @brief `enabledWhen` 조건이 가리키는 설정이 있고 그 값이 그 설정의 올바른 값인지 검사합니다. */
            [[nodiscard]] static bool validateConditions( const UserSettingsSchema& schema, const UserSettingDef& def )
            {
                bool   bOk = true;
                string normalized;
                for ( const UserSettingCondition& condition : def._listEnabledCondition )
                {
                    const UserSettingDef* pOther = schema.findSetting( condition._settingID );
                    if ( pOther == nullptr )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingDependsUnknownSetting", "setting '%#' depends on an unknown setting '%#'", def._id.c_str(), condition._settingID.c_str() );
                        bOk = false;
                        continue;
                    }
                    if ( UserSettingsSchema::normalizeValue( *pOther, condition._value, normalized ) != UserSettingSetResult::Accepted )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingDependsWhichNot", "setting '%#' depends on '%#' = '%#', which is not a valid value of it", def._id.c_str(), condition._settingID.c_str(), condition._value );
                        bOk = false;
                    }
                }
                return bOk;
            }

            /** @brief 설정 하나(카테고리, 범위, 선택지, 키 바인딩 액션, 기본값, 대상, 의존 조건)를 검사합니다. */
            [[nodiscard]] static bool validateSetting( const UserSettingsSchema& schema, const UserSettingDef& def, const UserSettingsHandlerRegistry& registry,
                                                       GlobalVariableManager* pGlobalVariableManager )
            {
                bool              bOk = true;
                const utf8* const pID = def._id.c_str();
                if ( schema.findCategory( def._category ) == nullptr )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingNamesUnknownCategory", "setting '%#' names an unknown category '%#'", pID, def._category.c_str() );
                    bOk = false;
                }
                if ( UserSettingsSchema::getTypeTraits( def._type )._valueType == ReflectBuiltinType::Number )
                {
                    const bool bRangeValid = def._minValue <= def._maxValue && def._step >= 0.0;
                    if ( bRangeValid == false )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingInvalidRangeStep", "setting '%#' has an invalid range [%#, %#] step %#", pID, def._minValue, def._maxValue, def._step );
                        bOk = false;
                    }
                }
                if ( def._type == UserSettingType::Enum )
                    bOk = validateEnumSetting( def, registry ) && bOk;
                const bool bUnboundKey = def._action.empty() || def._binding.empty();
                if ( def._type == UserSettingType::KeyBinding && bUnboundKey )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.KeyBindingSettingNo", "key binding setting '%#' needs both action and binding", pID );
                    bOk = false;
                }

                string normalized;
                if ( UserSettingsSchema::normalizeValue( def, def._defaultValue, normalized ) != UserSettingSetResult::Accepted )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingDefaultNotValid", "setting '%#' has a default '%#' that is not a valid value", pID, def._defaultValue );
                    bOk = false;
                }

                bOk = UserSettingsSchema::getTargetTraits( def._targetType )._pValidate( def, registry, pGlobalVariableManager ) && bOk;
                return validateConditions( schema, def ) && bOk;
            }

            /** @brief 품질 번들 하나(묶인 설정이 열거형인지, custom 값, 선택지마다 프리셋, 프리셋 값, 자동 감지 규칙)를 검사합니다. */
            [[nodiscard]] static bool validateScalabilityGroup( const UserSettingsSchema& schema, const ScalabilityGroupDef& group )
            {
                const UserSettingDef* pGroupSetting = schema.findSetting( group._settingID );
                if ( pGroupSetting == nullptr || pGroupSetting->_type != UserSettingType::Enum )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilitySettingNotEnum", "<Scalability> setting '%#' is not an enum setting", group._settingID.c_str() );
                    return false;
                }
                bool   bOk = true;
                string normalized;
                if ( UserSettingsSchema::normalizeValue( *pGroupSetting, group._customValue, normalized ) != UserSettingSetResult::Accepted )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityCustomValueNot", "<Scalability> '%#': custom value '%#' is not an option", group._settingID.c_str(), group._customValue );
                    bOk = false;
                }
                // 선택지 하나하나(custom 제외)가 프리셋 하나다. 프리셋이 없는 선택지를 고르면 묶인 설정이 아무것도 바뀌지 않는다.
                for ( const UserSettingOption& option : pGroupSetting->_listChoice )
                {
                    if ( StringUtil::equals( option._value, group._customValue ) )
                        continue;
                    bool bHasPreset = false;
                    for ( const ScalabilityPresetDef& preset : group._listPreset )
                    {
                        bHasPreset = bHasPreset || StringUtil::equals( preset._name.c_str(), option._value );
                    }
                    if ( bHasPreset == false )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityOptionNoPreset", "<Scalability> '%#': option '%#' has no <Preset>", group._settingID.c_str(), option._value );
                        bOk = false;
                    }
                }
                for ( const ScalabilityPresetDef& preset : group._listPreset )
                {
                    if ( UserSettingsSchema::normalizeValue( *pGroupSetting, preset._name.c_str(), normalized ) != UserSettingSetResult::Accepted )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityPresetNotOption", "<Scalability> '%#': preset '%#' is not an option", group._settingID.c_str(), preset._name.c_str() );
                        bOk = false;
                    }
                    for ( const ScalabilityPresetValue& value : preset._listValue )
                    {
                        const UserSettingDef* pMember = schema.findSetting( value._settingID );
                        if ( pMember == nullptr || pMember == pGroupSetting )
                        {
                            SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityPresetSetsUnknown", "<Scalability> preset '%#' sets an unknown setting '%#'", preset._name.c_str(), value._settingID.c_str() );
                            bOk = false;
                            continue;
                        }
                        if ( UserSettingsSchema::normalizeValue( *pMember, value._value, normalized ) != UserSettingSetResult::Accepted )
                        {
                            SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityPresetSetsInvalid", "<Scalability> preset '%#' sets '%#' to an invalid value '%#'", preset._name.c_str(), value._settingID.c_str(), value._value );
                            bOk = false;
                        }
                    }
                }
                for ( const ScalabilityAutoDetectRule& rule : group._listAutoDetectRule )
                {
                    if ( UserSettingsSchema::normalizeValue( *pGroupSetting, rule._preset.c_str(), normalized ) != UserSettingSetResult::Accepted )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.AutoDetectNamesUnknownPreset", "<AutoDetect> names an unknown preset '%#'", rule._preset.c_str() );
                        bOk = false;
                    }
                }
                if ( group._autoDetectFallback.empty() == false &&
                     UserSettingsSchema::normalizeValue( *pGroupSetting, group._autoDetectFallback.c_str(), normalized ) != UserSettingSetResult::Accepted )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.ScalabilityAutoDetectFallbackNotOption", "<Scalability> '%#': autoDetectFallback '%#' is not an option", group._settingID.c_str(), group._autoDetectFallback.c_str() );
                    bOk = false;
                }
                return bOk;
            }

            /** @brief 옵션 메뉴 행 문서 칸을 고릅니다 — 마우스 · 키보드 행과 패드 탐색 행. */
            template <DataPath EngineDefaultAssets::* kPointerRow, DataPath EngineDefaultAssets::* kNavigationRow>
            static const DataPath& getRowDocument( const EngineDefaultAssets& assets, const bool bNavigation )
            {
                return assets.*( bNavigation ? kNavigationRow : kPointerRow );
            }
        };

        using Internal = UserSettingsSchemaInternal;

        /** @brief 설정 종류의 성질 표입니다. 줄 순서가 열거자 순서입니다(순서 · 줄 수가 틀리면 컴파일되지 않는다). */
        constexpr EnumArray<UserSettingType, UserSettingsSchema::SettingTypeTraits> kArrTypeTrait = EnumArray<UserSettingType, UserSettingsSchema::SettingTypeTraits>::makeKeyed( {
            {      UserSettingType::Bool,                                                                                         { &Internal::normalizeBool, Internal::kBooleanVariable, ReflectBuiltinType::Bool, false, false, "_bChecked", &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowBool, &EngineDefaultAssets::_uiOptionsRowBool> }},
            {       UserSettingType::Int,                                                            { &Internal::normalizeInteger, Internal::kInt32Variable | Internal::kEnumVariable, ReflectBuiltinType::Number, true, false, "_value", &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowNumber, &EngineDefaultAssets::_uiOptionsRowNumber> }},
            {     UserSettingType::Float,                                                                                        { &Internal::normalizeReal, Internal::kFloatVariable, ReflectBuiltinType::Number, false, false, "_value", &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowNumber, &EngineDefaultAssets::_uiOptionsRowNumber> }},
            {      UserSettingType::Enum, { &Internal::normalizeChoice, Internal::kInt32Variable | Internal::kEnumVariable | Internal::kStringVariable | Internal::kFloatVariable, ReflectBuiltinType::Text, false, true, "_selectedIndex", &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowEnum, &EngineDefaultAssets::_uiOptionsRowEnumPad> }},
            {UserSettingType::KeyBinding,                                                                                                    { &Internal::normalizeKeyBinding, 0, ReflectBuiltinType::Text, false, false, nullptr, &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowKeyBinding, &EngineDefaultAssets::_uiOptionsRowKeyBinding> }},
            {    UserSettingType::String,                                                                                          { &Internal::normalizeText, Internal::kStringVariable, ReflectBuiltinType::Text, false, false, "_text", &Internal::getRowDocument<&EngineDefaultAssets::_uiOptionsRowString, &EngineDefaultAssets::_uiOptionsRowString> }},
        } );

        /** @brief 대상 종류의 성질 표입니다. 줄 순서가 열거자 순서입니다(순서 · 줄 수가 틀리면 컴파일되지 않는다). */
        constexpr EnumArray<UserSettingTargetType, UserSettingsSchema::SettingTargetTraits> kArrTargetTrait = EnumArray<UserSettingTargetType, UserSettingsSchema::SettingTargetTraits>::makeKeyed( {
            {          UserSettingTargetType::None,                         { &Internal::validateNoTarget, &Internal::applyNoTarget }},
            {UserSettingTargetType::GlobalVariable, { &Internal::validateGlobalVariableTarget, &Internal::applyGlobalVariableTarget }},
            {       UserSettingTargetType::Handler,               { &Internal::validateHandlerTarget, &Internal::applyHandlerTarget }},
        } );
    } // namespace

    UserSettingPlatform UserSettingsSchema::getCurrentPlatform()
    {
        return static_cast<UserSettingPlatform>( build::kPlatform );
    }

    bool UserSettingDef::isOnPlatform( UserSettingPlatform platform ) const
    {
        return _listPlatform.empty() || VectorUtil::contains( _listPlatform, platform );
    }

    const UserSettingOption* UserSettingOption::find( const vector<UserSettingOption>& listChoice, string_view value )
    {
        return VectorUtil::findIf( listChoice, [value]( const UserSettingOption& option )
        { return StringUtil::equals( option._value, value ); } );
    }

    UserSettingsSchema::UserSettingsSchema()
        : _listCategory{}
        , _listSetting{}
        , _listScalabilityGroup{}
        , _listOwner{}
        , _listHiddenSetting{}
        , _mapSettingIndex{}
    {
    }

    bool UserSettingsSchema::isHidden( const hashed_string& id ) const
    {
        return VectorUtil::contains( _listHiddenSetting, id );
    }

    void UserSettingsSchema::clear()
    {
        _listCategory.clear();
        _listSetting.clear();
        _listScalabilityGroup.clear();
        _listOwner.clear();
        _listHiddenSetting.clear();
        _mapSettingIndex.clear();
    }

    bool UserSettingsSchema::loadFromAsset( const AssetID& assetID )
    {
        return DataDocumentUtil::loadAssetDocument( assetID, "UserSettingsSchema", *this, &UserSettingsSchema::loadRoot );
    }

    bool UserSettingsSchema::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return DataDocumentUtil::loadDetachedDocument( xmlText, sourceName, "UserSettingsSchema", *this, &UserSettingsSchema::loadRoot );
    }

    bool UserSettingsSchema::loadRoot( const XMLNode& root, ValidationContext& context )
    {
        using Internal = UserSettingsSchemaInternal;
        // 다 읽은 뒤에만 합친다. 반쯤 읽은 덧붙이기가 남으면 다음 검사가 엉뚱한 줄을 탓하기 때문이다.
        UserSettingsSchema overlay;
        auto [rootParams, bOk] = XMLFields::readProperties<UserSettingsSchemaRootParams>( root, context );
        Owner owner{ rootParams._owner, rootParams._version, {} };

        // `<Override>` 는 앞서 읽은 설정을 고치므로 다 읽고 검사한 뒤에 적용한다.
        vector<UserSettingOverrideDef> listOverride;

        const uint32 orderBase = static_cast<uint32>( _listSetting.size() );
        for ( const XMLNode child : root.children() )
        {
            const utf8* pName = child.getName();
            if ( XMLNode::isSameName( pName, "Category" ) )
            {
                UserSettingCategoryDef category;
                bOk = Internal::readCategory( child, static_cast<uint32>( _listCategory.size() + overlay._listCategory.size() ), context, category ) && bOk;
                if ( category._id.empty() == false )
                    overlay._listCategory.push_back( category );
            }
            else if ( XMLNode::isSameName( pName, "Setting" ) )
            {
                UserSettingDef def;
                bOk = Internal::readSetting( child, orderBase + static_cast<uint32>( overlay._listSetting.size() ), context, def ) && bOk;
                if ( def._id.empty() == false )
                    overlay._listSetting.push_back( def );
            }
            else if ( XMLNode::isSameName( pName, "Scalability" ) )
            {
                // `<Preset>`(과 그 `<Value>`) · `<AutoDetect>` 자식도 칸 읽기가 읽는다.
                auto [group, bGroupOk] = XMLFields::readProperties<ScalabilityGroupDef>( child, context );
                bOk                    = bGroupOk && bOk;
                overlay._listScalabilityGroup.push_back( std::move( group ) );
            }
            else if ( XMLNode::isSameName( pName, "Upgrade" ) )
            {
                auto [step, bStepOk] = Internal::readElement<UserSettingsUpgradeStep>( child, context );
                bOk                  = bStepOk && bOk;
                owner._listUpgradeStep.push_back( std::move( step ) );
            }
            else if ( XMLNode::isSameName( pName, "Override" ) )
            {
                auto [def, bDefOk]              = Internal::readElement<UserSettingOverrideDef>( child, context );
                bOk                             = bDefOk && bOk;
                const UserSettingDef* pDef      = findSetting( def._settingID );
                const bool            bMin      = def._minValue.has_value();
                const bool            bMax      = def._maxValue.has_value();
                const bool            bBadRange = pDef != nullptr && ( bMin != bMax || ( bMin && getTypeTraits( pDef->_type )._valueType != ReflectBuiltinType::Number ) );
                if ( pDef == nullptr )
                {
                    context.addError( "UserSettingsSchema.OverrideUnknownSetting", "<Override> 의 설정 '%#' 이 앞서 읽은 스키마에 없다", def._settingID.c_str() );
                    bOk = false;
                }
                else if ( bBadRange )
                {
                    context.addError( "UserSettingsSchema.OverrideBadRange", "<Override> '%#' 의 min · max 는 숫자 설정에 둘 다 적는다", def._settingID.c_str() );
                    bOk = false;
                }
                else
                {
                    listOverride.push_back( def );
                }
            }
            else
            {
                context.addError( "UserSettingsSchema.UnknownElement", "unknown element <%#>", pName );
                bOk = false;
            }
        }

        // 겹치는 id 는 덧붙이기에서도 오류다. 게임마다 다른 값은 기본값 덮어쓰기(게임 프리셋)로 준다.
        for ( const UserSettingDef& def : overlay._listSetting )
        {
            bool bDuplicate = findSetting( def._id ) != nullptr;
            for ( const UserSettingDef& other : overlay._listSetting )
            {
                bDuplicate = bDuplicate || ( &other != &def && other._id == def._id );
            }
            if ( bDuplicate )
            {
                context.addError( "UserSettingsSchema.SettingDefinedTwice", "setting '%#' is defined twice", def._id.c_str() );
                bOk = false;
            }
        }
        for ( const UserSettingCategoryDef& category : overlay._listCategory )
        {
            bool bDuplicate = findCategory( category._id ) != nullptr;
            for ( const UserSettingCategoryDef& other : overlay._listCategory )
            {
                bDuplicate = bDuplicate || ( &other != &category && other._id == category._id );
            }
            if ( bDuplicate )
            {
                context.addError( "UserSettingsSchema.CategoryDefinedTwice", "category '%#' is defined twice", category._id.c_str() );
                bOk = false;
            }
        }
        // 판은 주인마다 따로 센다 — 같은 주인이 둘이면 사용자 파일의 판 하나를 두 스키마가 나눠 쓰게 된다.
        if ( owner._owner.empty() == false && findOwner( owner._owner ) != nullptr )
        {
            context.addError( "UserSettingsSchema.OwnerDefinedTwice", "version owner '%#' is defined twice", owner._owner.c_str() );
            bOk = false;
        }
        if ( bOk == false )
            return false;

        _listOwner.push_back( owner );
        _listCategory.insert( _listCategory.end(), overlay._listCategory.begin(), overlay._listCategory.end() );
        _listSetting.insert( _listSetting.end(), overlay._listSetting.begin(), overlay._listSetting.end() );
        _listScalabilityGroup.insert( _listScalabilityGroup.end(), overlay._listScalabilityGroup.begin(), overlay._listScalabilityGroup.end() );
        rebuildIndex();

        for ( const UserSettingOverrideDef& pending : listOverride )
        {
            UserSettingDef& def = _listSetting[_mapSettingIndex.find( pending._settingID )->second];
            if ( pending._bHidden )
                _listHiddenSetting.push_back( def._id );
            // 범위는 둘을 함께 적은 것만 받았다(위의 `OverrideBadRange`).
            if ( pending._minValue.has_value() == false || pending._maxValue.has_value() == false )
                continue;
            def._minValue = *pending._minValue;
            def._maxValue = *pending._maxValue;
            // 좁힌 범위 밖의 기본값은 끝값으로 옮긴다.
            string normalized;
            if ( normalizeValue( def, def._defaultValue, normalized ) != UserSettingSetResult::Rejected )
                def._defaultValue = normalized;
        }
        return true;
    }

    void UserSettingsSchema::rebuildIndex()
    {
        _mapSettingIndex.clear();
        for ( uint32 settingIndex = 0; settingIndex < static_cast<uint32>( _listSetting.size() ); ++settingIndex )
        {
            _mapSettingIndex[_listSetting[settingIndex]._id] = settingIndex;
        }
    }

    const UserSettingsSchema::Owner* UserSettingsSchema::findOwner( const hashed_string& owner ) const
    {
        return VectorUtil::findBy<&Owner::_owner>( _listOwner, owner );
    }

    const UserSettingDef* UserSettingsSchema::findSetting( const hashed_string& id ) const
    {
        const optional<uint32> settingIndex = findSettingIndex( id );
        return settingIndex.has_value() ? &_listSetting[*settingIndex] : nullptr;
    }

    optional<uint32> UserSettingsSchema::findSettingIndex( const hashed_string& id ) const
    {
        const auto iter = _mapSettingIndex.find( id );
        if ( iter == _mapSettingIndex.end() )
            return nullopt;
        return iter->second;
    }

    const UserSettingCategoryDef* UserSettingsSchema::findCategory( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&UserSettingCategoryDef::_id>( _listCategory, id );
    }

    const ScalabilityGroupDef* UserSettingsSchema::findScalabilityGroupOf( const hashed_string& settingID ) const
    {
        for ( const ScalabilityGroupDef& group : _listScalabilityGroup )
        {
            if ( group._settingID == settingID )
                return &group;
            for ( const ScalabilityPresetDef& preset : group._listPreset )
            {
                if ( VectorUtil::containsBy<&ScalabilityPresetValue::_settingID>( preset._listValue, settingID ) )
                    return &group;
            }
        }
        return nullptr;
    }

    const UserSettingsSchema::SettingTypeTraits& UserSettingsSchema::getTypeTraits( UserSettingType type )
    {
        return kArrTypeTrait[type];
    }

    const UserSettingsSchema::SettingTargetTraits& UserSettingsSchema::getTargetTraits( UserSettingTargetType type )
    {
        return kArrTargetTrait[type];
    }

    UserSettingSetResult UserSettingsSchema::normalizeValue( const UserSettingDef& def, string_view text, string& outValue )
    {
        return getTypeTraits( def._type )._pNormalize( def, StringUtil::trim( text ), outValue );
    }

    bool UserSettingsSchema::validate( const UserSettingsHandlerRegistry& registry, GlobalVariableManager* pGlobalVariableManager ) const
    {
        using Internal = UserSettingsSchemaInternal;
        bool bOk       = true;
        for ( const UserSettingDef& def : _listSetting )
        {
            bOk = Internal::validateSetting( *this, def, registry, pGlobalVariableManager ) && bOk;
        }
        for ( const ScalabilityGroupDef& group : _listScalabilityGroup )
        {
            bOk = Internal::validateScalabilityGroup( *this, group ) && bOk;
        }
        for ( const Owner& owner : _listOwner )
        {
            for ( const UserSettingsUpgradeStep& step : owner._listUpgradeStep )
            {
                if ( step._fromVersion >= owner._version )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.UpgradeVersionNotOlder", "'%#': <Upgrade> from version %# is not older than the schema version %#", owner._owner.c_str(),
                                     step._fromVersion, owner._version );
                    bOk = false;
                }
            }
        }
        return bOk;
    }
} // namespace sw

#include "UserSettingsSchema.cpp.gen.inl"
