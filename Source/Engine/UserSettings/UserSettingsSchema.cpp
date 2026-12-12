#include "pch.h"

#include "Engine/UserSettings/UserSettingsSchema.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/NamedValue.h"
#include "Core/String/StringUtil.h"

#include "Engine/Input/IInputDevice.h"
#include "Engine/Reflection/InstancedStruct.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/UserSettings/HardwareDetectionResult.h"
#include "Engine/UserSettings/UserSettingsHandlerRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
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

            /** @brief 키 바인딩 설정이 대상을 적지 않았을 때 쓰는 핸들러입니다(입력 맵 리바인딩). */
            static constexpr utf8 kKeyBindingHandler[] = "input.keyBinding";

            static constexpr uint32 kBooleanVariable = BitUtil::bit( static_cast<uint32>( GlobalVariableType::Boolean ) );
            static constexpr uint32 kInt32Variable   = BitUtil::bit( static_cast<uint32>( GlobalVariableType::Int32 ) );
            static constexpr uint32 kFloatVariable   = BitUtil::bit( static_cast<uint32>( GlobalVariableType::Float ) );
            static constexpr uint32 kStringVariable  = BitUtil::bit( static_cast<uint32>( GlobalVariableType::String ) );
            static constexpr uint32 kEnumVariable    = BitUtil::bit( static_cast<uint32>( GlobalVariableType::Enum ) );

            /** @brief 설정 종류의 성질 표입니다. 열거자 순서대로 한 줄씩 둡니다 — 아래 static_assert 가 순서와 줄 수를 지킵니다. */
            static constexpr UserSettingKindTraits kArrTypeTraits[] = {
                {                                                 kBooleanVariable,       UserSettingKind::Bool,   UserSettingStorageKind::Bool, false},
                {                                   kInt32Variable | kEnumVariable,        UserSettingKind::Int, UserSettingStorageKind::Number,  true},
                {                                                   kFloatVariable,      UserSettingKind::Float, UserSettingStorageKind::Number,  true},
                {kInt32Variable | kEnumVariable | kStringVariable | kFloatVariable,       UserSettingKind::Enum,   UserSettingStorageKind::Text, false},
                {                                                                0, UserSettingKind::KeyBinding,   UserSettingStorageKind::Text, false},
                {                                                  kStringVariable,     UserSettingKind::String,   UserSettingStorageKind::Text, false},
            };
            static constexpr NamedValue<uint8> kArrPlatformName[] = {
                {"windows", UserSettingsPlatform::kWindows},
                {  "linux",   UserSettingsPlatform::kLinux},
                {"android", UserSettingsPlatform::kAndroid},
                {    "web",     UserSettingsPlatform::kWeb},
            };

            /** @brief `gv:name` 과 `handler:name` 을 읽습니다. 비어 있으면 대상 없음입니다. */
            [[nodiscard]] static bool parseTarget( string_view text, UserSettingDef& inoutDef, ValidationContext& context )
            {
                if ( text.empty() )
                {
                    inoutDef._targetKind = UserSettingTargetKind::None;
                    return true;
                }
                const size_t colonPosition = text.find( ':' );
                if ( colonPosition != string_view::npos && colonPosition + 1 < text.size() )
                {
                    const string_view kind = text.substr( 0, colonPosition );
                    const string_view name = text.substr( colonPosition + 1 );
                    if ( StringUtil::equals( kind, "gv" ) )
                    {
                        inoutDef._targetKind = UserSettingTargetKind::GlobalVariable;
                        inoutDef._targetName = hashed_string( name );
                        return true;
                    }
                    if ( StringUtil::equals( kind, "handler" ) )
                    {
                        inoutDef._targetKind = UserSettingTargetKind::Handler;
                        inoutDef._targetName = hashed_string( name );
                        return true;
                    }
                }
                context.addError( "UserSettingsSchema.SettingTargetNeitherGv", "setting '%#' has a target '%#' that is neither 'gv:<name>' nor 'handler:<name>'", inoutDef._id.c_str(), text );
                return false;
            }

            /** @brief `a=b;c!=d` 를 읽습니다. */
            [[nodiscard]] static bool parseConditions( string_view text, UserSettingDef& inoutDef, ValidationContext& context )
            {
                bool bOk = true;
                for ( const string_view part : InstancedStructText::splitList( text, ';' ) )
                {
                    UserSettingCondition condition;
                    const string_view    head             = part.substr( 0, part.find( InstancedStructText::kQuote ) ); // 연산자는 따옴표 값 앞에서만 찾는다
                    size_t               operatorPosition = head.find( "!=" );
                    size_t               valuePosition    = operatorPosition + 2;
                    condition._bNotEqual                  = SW_TRUE;
                    if ( operatorPosition == string_view::npos )
                    {
                        operatorPosition     = head.find( '=' );
                        valuePosition        = operatorPosition + 1;
                        condition._bNotEqual = SW_FALSE;
                    }
                    const bool bHasOperator = operatorPosition != string_view::npos && operatorPosition != 0;
                    if ( bHasOperator == false || InstancedStructText::unquote( StringUtil::trim( part.substr( valuePosition ) ), condition._value ) == false )
                    {
                        context.addError( "UserSettingsSchema.SettingEnabledWhenPartNot", "setting '%#' has an enabledWhen part '%#' that is not 'id=value' or 'id!=value'", inoutDef._id.c_str(), part );
                        bOk = false;
                        continue;
                    }
                    condition._settingID = hashed_string( StringUtil::trim( part.substr( 0, operatorPosition ) ) );
                    inoutDef._listEnabledCondition.push_back( condition );
                }
                return bOk;
            }

            /** @brief `windows linux` 를 비트로 읽습니다. */
            [[nodiscard]] static bool parsePlatforms( string_view text, uint8& outMask, ValidationContext& context, const hashed_string& settingID )
            {
                if ( text.empty() )
                {
                    outMask = UserSettingsPlatform::kAll;
                    return true;
                }
                outMask  = 0;
                bool bOk = true;
                StringUtil::forEachToken( text, " ,", [&]( string_view name )
                {
                    uint8 bit = 0;
                    if ( NamedValue<uint8>::find( kArrPlatformName, name, bit ) == false )
                    {
                        context.addError( "UserSettingsSchema.SettingNamesUnknownPlatform", "setting '%#' names an unknown platform '%#'", settingID.c_str(), name );
                        bOk = false;
                        return;
                    }
                    outMask = static_cast<uint8>( outMask | bit );
                } );
                return bOk;
            }

            /** @brief 숫자를 범위와 눈금에 맞춥니다. 바뀌었으면 true 입니다. */
            static bool fitNumber( const UserSettingDef& def, float64& inoutValue )
            {
                const float64 original = inoutValue;
                if ( def._step > 0.0 )
                    inoutValue = def._minValue + MathUtil::round( ( inoutValue - def._minValue ) / def._step ) * def._step;
                inoutValue = MathUtil::clamp( inoutValue, def._minValue, def._maxValue );
                return MathUtil::abs( inoutValue - original ) > 1.0e-6;
            }

            /** @brief 표 순서가 열거자 순서와 같은지 봅니다(`getTypeTraits` 가 열거자 값으로 줄을 고른다). */
            static constexpr bool isTypeTraitsInEnumOrder()
            {
                for ( size_t index = 0; index < SW_COUNT_OF( kArrTypeTraits ); ++index )
                {
                    if ( static_cast<size_t>( kArrTypeTraits[index]._type ) != index )
                        return false;
                }
                return true;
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
             * @brief 원소 하나를 스키마 @p T(정의 구조체 자체)로 읽고, 자식이 @p pChild(없으면 자식 없음)뿐인지 봅니다.
             * @details 값으로 돌려준다 — 출력 인자로 받으면 부르는 쪽이 먼저 넣은 칸(표시 순서)을 읽은 값이 덮어썼다.
             */
            template <typename T>
            [[nodiscard]] static ElementRead<T> readElement( const XMLNode& node, ValidationContext& context, const utf8* pChild, std::initializer_list<string_view> listHandRead = {} )
            {
                auto [def, bOk] = XMLFields::readProperties<T>( node, context, listHandRead );
                for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
                {
                    if ( pChild != nullptr && child.isNamed( pChild ) )
                        continue;
                    context.addError( "UserSettingsSchema.UnknownChild", "<%#> has an unknown child <%#>", node.getName(), child.getName() );
                    bOk = false;
                }
                return ElementRead<T>{ std::move( def ), bOk };
            }

            /** @brief `<Category>` 하나를 읽습니다. id 가 비면 @p outCategory 의 id 가 비어 있어 호출한 쪽이 목록에 넣지 않습니다. */
            [[nodiscard]] static bool readCategory( const XMLNode& node, uint32 order, ValidationContext& context, UserSettingCategoryDef& outCategory )
            {
                auto [category, bOk] = readElement<UserSettingCategoryDef>( node, context, nullptr );
                outCategory          = std::move( category );
                outCategory._order   = order;
                return bOk;
            }

            /**
             * @brief `<Setting>` 하나(`<Option>` 자식 포함)를 읽습니다. id 가 비면 @p outDef 는 목록에 넣지 않습니다. 기본값은 정규화해 둡니다.
             * @details 칸은 `UserSettingDef` 의 PROPERTY 가 정한다. 작은 문법이 있는 셋(`target` · `enabledWhen` · `platforms`)만 글을 받아 푼다.
             */
            [[nodiscard]] static bool readSetting( const XMLNode& node, uint32 order, ValidationContext& context, UserSettingDef& outDef )
            {
                auto [def, bOk] = readElement<UserSettingDef>( node, context, "Option", { "target", "enabledWhen", "platforms" } );
                outDef          = std::move( def );
                outDef._order   = order;
                for ( XMLNode optionNode = node.findChild( "Option" ); optionNode.isValid(); optionNode = optionNode.findNextSibling( "Option" ) )
                {
                    auto [option, bOptionOk] = readElement<UserSettingOption>( optionNode, context, nullptr );
                    bOk                      = bOptionOk && bOk;
                    outDef._listOption.push_back( std::move( option ) );
                }
                bOk = parseTarget( node.getAttributeText( "target" ), outDef, context ) && bOk;
                if ( outDef._type == UserSettingKind::KeyBinding && outDef._targetKind == UserSettingTargetKind::None )
                {
                    outDef._targetKind = UserSettingTargetKind::Handler;
                    outDef._targetName = hashed_string( kKeyBindingHandler );
                }
                bOk = parseConditions( node.getAttributeText( "enabledWhen" ), outDef, context ) && bOk;
                bOk = parsePlatforms( node.getAttributeText( "platforms" ), outDef._platformMask, context, outDef._id ) && bOk;
                // 숫자 설정의 범위는 필수다. 빠지면 칸 기본값 [0, 0] 이 되어 어떤 값이든 0 으로 접히고, `min <= max` 검사는 그것을 걸러 내지 못한다.
                const bool bMissingRange = UserSettingsSchema::getTypeTraits( outDef._type )._bNumeric && ( node.hasAttribute( "min" ) == false || node.hasAttribute( "max" ) == false );
                if ( bMissingRange )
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

            /** @brief `<Scalability>` 하나(`<Preset>` · `<AutoDetect>` 자식 포함)를 읽습니다. */
            [[nodiscard]] static bool readScalability( const XMLNode& node, ValidationContext& context, ScalabilityGroupDef& outGroup )
            {
                auto [group, bOk] = XMLFields::readProperties<ScalabilityGroupDef>( node, context );
                outGroup          = std::move( group );
                for ( XMLNode groupChild = node.findChild(); groupChild.isValid(); groupChild = groupChild.findNextSibling() )
                {
                    if ( groupChild.isNamed( "Preset" ) )
                    {
                        auto [preset, bPresetOk] = readElement<ScalabilityPresetDef>( groupChild, context, "Value" );
                        bOk                      = bPresetOk && bOk;
                        for ( XMLNode valueNode = groupChild.findChild( "Value" ); valueNode.isValid(); valueNode = valueNode.findNextSibling( "Value" ) )
                        {
                            auto [value, bValueOk] = readElement<ScalabilityPresetValue>( valueNode, context, nullptr );
                            bOk                    = bValueOk && bOk;
                            preset._listValue.push_back( std::move( value ) );
                        }
                        outGroup._listPreset.push_back( std::move( preset ) );
                    }
                    else if ( groupChild.isNamed( "AutoDetect" ) )
                    {
                        auto [rule, bRuleOk] = readElement<ScalabilityAutoDetectRule>( groupChild, context, nullptr );
                        bOk                  = bRuleOk && bOk;
                        outGroup._listAutoDetectRule.push_back( std::move( rule ) );
                    }
                    else
                    {
                        context.addError( "UserSettingsSchema.ScalabilityUnknownChild", "<Scalability> has an unknown child <%#>", groupChild.getName() );
                        bOk = false;
                    }
                }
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
                if ( bHasProvider == false && def._listOption.empty() )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.EnumSettingNeitherOption", "enum setting '%#' has neither <Option> children nor optionsFrom", pID );
                    bOk = false;
                }
                if ( bHasProvider && registry.hasOptionProvider( def._optionProvider ) == false )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingNamesUnknownOption", "setting '%#' names an unknown option provider '%#'", pID, def._optionProvider.c_str() );
                    bOk = false;
                }
                for ( size_t optionIndex = 0; optionIndex < def._listOption.size(); ++optionIndex )
                {
                    for ( size_t otherIndex = optionIndex + 1; otherIndex < def._listOption.size(); ++otherIndex )
                    {
                        if ( StringUtil::equals( def._listOption[optionIndex]._value, def._listOption[otherIndex]._value ) )
                        {
                            SW_LOG_ERROR_ID( "UserSettingsSchema.SettingListsOptionTwice", "setting '%#' lists option '%#' twice", pID, def._listOption[optionIndex]._value );
                            bOk = false;
                        }
                    }
                }
                return bOk;
            }

            /** @brief 전역 변수 대상(이름, 종류 일치, 실수 변수를 모는 열거형의 targetValue)을 검사합니다. @p pGlobalVariableManager 가 없으면 건너뜁니다. */
            [[nodiscard]] static bool validateGlobalVariableTarget( const UserSettingDef& def, GlobalVariableManager* pGlobalVariableManager )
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
                if ( ( UserSettingsSchema::getTypeTraits( def._type )._globalVariableTypeMask & BitUtil::bit( static_cast<uint32>( pVariable->_type ) ) ) == 0 )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingCannotDriveGlobal", "setting '%#' cannot drive global variable '%#' (type mismatch)", pID, def._targetName.c_str() );
                    return false;
                }
                bool bOk = true;
                if ( def._type == UserSettingKind::Enum && pVariable->_type == GlobalVariableType::Float )
                {
                    // 실수 변수는 선택지 순번으로 채울 수 없다 — 모든 선택지가 수인 targetValue 를 가져야 한다(순번으로 떨어지는 길이 없다).
                    for ( const UserSettingOption& option : def._listOption )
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
            [[nodiscard]] static bool validateHandlerTarget( const UserSettingDef& def, const UserSettingsHandlerRegistry& registry )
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
                for ( const UserSettingOption& option : def._listOption )
                {
                    if ( registry.canAcceptValue( def._targetName, option._value ) == false )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingHandlerDoesNot2", "setting '%#': handler '%#' does not accept option '%#'", pID, def._targetName.c_str(), option._value );
                        bOk = false;
                    }
                }
                return bOk;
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
                if ( UserSettingsSchema::getTypeTraits( def._type )._bNumeric )
                {
                    const bool bRangeValid = def._minValue <= def._maxValue && def._step >= 0.0;
                    if ( bRangeValid == false )
                    {
                        SW_LOG_ERROR_ID( "UserSettingsSchema.SettingInvalidRangeStep", "setting '%#' has an invalid range [%#, %#] step %#", pID, def._minValue, def._maxValue, def._step );
                        bOk = false;
                    }
                }
                if ( def._type == UserSettingKind::Enum )
                    bOk = validateEnumSetting( def, registry ) && bOk;
                if ( def._type == UserSettingKind::KeyBinding && def._action.empty() )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.KeyBindingSettingNo", "key binding setting '%#' has no action", pID );
                    bOk = false;
                }

                string normalized;
                if ( UserSettingsSchema::normalizeValue( def, def._defaultValue, normalized ) != UserSettingSetResult::Accepted )
                {
                    SW_LOG_ERROR_ID( "UserSettingsSchema.SettingDefaultNotValid", "setting '%#' has a default '%#' that is not a valid value", pID, def._defaultValue );
                    bOk = false;
                }

                switch ( def._targetKind )
                {
                    case UserSettingTargetKind::None:
                    {
                        break;
                    }
                    case UserSettingTargetKind::GlobalVariable:
                    {
                        bOk = validateGlobalVariableTarget( def, pGlobalVariableManager ) && bOk;
                        break;
                    }
                    case UserSettingTargetKind::Handler:
                    {
                        bOk = validateHandlerTarget( def, registry ) && bOk;
                        break;
                    }
                }
                return validateConditions( schema, def ) && bOk;
            }

            /** @brief 품질 번들 하나(묶인 설정이 열거형인지, custom 값, 선택지마다 프리셋, 프리셋 값, 자동 감지 규칙)를 검사합니다. */
            [[nodiscard]] static bool validateScalabilityGroup( const UserSettingsSchema& schema, const ScalabilityGroupDef& group )
            {
                const UserSettingDef* pGroupSetting = schema.findSetting( group._settingID );
                if ( pGroupSetting == nullptr || pGroupSetting->_type != UserSettingKind::Enum )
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
                for ( const UserSettingOption& option : pGroupSetting->_listOption )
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
        };

        static_assert( UserSettingsSchemaInternal::isTypeTraitsInEnumOrder(), "kArrTypeTraits rows must follow UserSettingKind order" );
        static_assert( SW_COUNT_OF( UserSettingsSchemaInternal::kArrTypeTraits ) == kEnumCount<UserSettingKind>,
                       "kArrTypeTraits needs one row per UserSettingKind" );
    } // namespace
} // namespace sw

namespace sw
{
    uint8 UserSettingsPlatform::getCurrent()
    {
#if defined( SW_PLATFORM_WINDOWS )
        return kWindows;
#elif defined( SW_PLATFORM_LINUX )
        return kLinux;
#elif defined( SW_PLATFORM_ANDROID )
        return kAndroid;
#elif defined( SW_PLATFORM_WEB )
        return kWeb;
#else
    #error "Unsupported platform"
#endif
    }
} // namespace sw

namespace sw
{
    UserSettingsSchema::UserSettingsSchema()
        : _listCategory{}
        , _listSetting{}
        , _listScalabilityGroup{}
        , _listOwner{}
        , _mapSettingIndex{}
    {
    }

    void UserSettingsSchema::clear()
    {
        _listCategory.clear();
        _listSetting.clear();
        _listScalabilityGroup.clear();
        _listOwner.clear();
        _mapSettingIndex.clear();
    }

    bool UserSettingsSchema::loadFromAsset( const AssetID& assetID )
    {
        const string_view assetPath = assetID.view();
        XMLDocument       doc;
        if ( doc.loadAsset( assetID ) == false )
        {
            SW_LOG_ERROR_ID( "UserSettingsSchema.FailedReadUserSettings", "Failed to read the user settings schema '%#'", assetPath );
            return false;
        }
        ValidationContext context( assetPath );
        const bool        bLoaded = loadRoot( doc.getRoot( "UserSettingsSchema" ), context );
        (void)context.report();
        return bLoaded;
    }

    bool UserSettingsSchema::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        if ( doc.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "UserSettingsSchema.FailedParseUserSettings", "Failed to parse the user settings schema '%#'", sourceName );
            return false;
        }
        ValidationContext context( sourceName );
        const bool        bLoaded = loadRoot( doc.getRoot( "UserSettingsSchema" ), context );
        (void)context.report();
        return bLoaded;
    }

    bool UserSettingsSchema::loadRoot( const XMLNode& root, ValidationContext& context )
    {
        using Internal = UserSettingsSchemaInternal;
        if ( root.isValid() == false )
        {
            context.addError( "UserSettingsSchema.RootElementNotUserSettingsSchema", "the root element is not <UserSettingsSchema>" );
            return false;
        }

        // 다 읽은 뒤에만 합친다. 반쯤 읽은 덧붙이기가 남으면 다음 검사가 엉뚱한 줄을 탓하기 때문이다.
        UserSettingsSchema overlay;
        auto [rootParams, bOk] = XMLFields::readProperties<UserSettingsSchemaRootParams>( root, context );
        UserSettingsSchemaOwner owner{ rootParams._owner, rootParams._version, {} };

        const uint32 orderBase = static_cast<uint32>( _listSetting.size() );
        for ( XMLNode child = root.findChild(); child.isValid(); child = child.findNextSibling() )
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
                ScalabilityGroupDef group;
                bOk = Internal::readScalability( child, context, group ) && bOk;
                overlay._listScalabilityGroup.push_back( group );
            }
            else if ( XMLNode::isSameName( pName, "Upgrade" ) )
            {
                auto [step, bStepOk] = Internal::readElement<UserSettingsUpgradeStep>( child, context, nullptr );
                bOk                  = bStepOk && bOk;
                owner._listUpgradeStep.push_back( std::move( step ) );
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
            if ( findCategory( category._id ) != nullptr )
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

    const UserSettingsSchemaOwner* UserSettingsSchema::findOwner( const hashed_string& owner ) const
    {
        for ( const UserSettingsSchemaOwner& candidate : _listOwner )
        {
            if ( candidate._owner == owner )
                return &candidate;
        }
        return nullptr;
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
                for ( const ScalabilityPresetValue& value : preset._listValue )
                {
                    if ( value._settingID == settingID )
                        return &group;
                }
            }
        }
        return nullptr;
    }

    const UserSettingKindTraits& UserSettingsSchema::getTypeTraits( UserSettingKind type )
    {
        return UserSettingsSchemaInternal::kArrTypeTraits[static_cast<size_t>( type )];
    }

    UserSettingSetResult UserSettingsSchema::normalizeValue( const UserSettingDef& def, string_view text, string& outValue )
    {
        using Internal          = UserSettingsSchemaInternal;
        const string_view value = StringUtil::trim( text );
        switch ( def._type )
        {
            case UserSettingKind::Bool:
            {
                bool bValue{ false };
                if ( StringUtil::tryParseBool( value, bValue ) == false )
                    return UserSettingSetResult::Rejected;
                outValue = bValue ? "true" : "false";
                return UserSettingSetResult::Accepted;
            }
            case UserSettingKind::Int:
            {
                float64 number{ 0.0 };
                if ( StringUtil::parseDouble( value, number ) == false )
                    return UserSettingSetResult::Rejected;
                const float64 rounded  = MathUtil::round( number );
                float64       fitted   = rounded;
                const bool    bClamped = Internal::fitNumber( def, fitted ) || MathUtil::abs( rounded - number ) > 1.0e-9;
                outValue               = to_string( MathUtil::roundToInt<int64>( fitted ) );
                return bClamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;
            }
            case UserSettingKind::Float:
            {
                float64 number{ 0.0 };
                if ( StringUtil::parseDouble( value, number ) == false )
                    return UserSettingSetResult::Rejected;
                const bool bClamped = Internal::fitNumber( def, number );
                outValue            = to_string( static_cast<float32>( number ) ); // float32 를 거쳐 `0.15000000000000002` 같은 꼬리를 없앤다(최단 왕복 표기)
                return bClamped ? UserSettingSetResult::Clamped : UserSettingSetResult::Accepted;
            }
            case UserSettingKind::Enum:
            {
                if ( def._listOption.empty() || def._optionProvider.empty() == false )
                {
                    // 선택지를 공급자에서 받는 열거형은 여기서 형식만 본다(빈 텍스트는 "자동"). 공급자와 고정 선택지를 함께 적은 설정의 고정 선택지는
                    // 공급자가 비었을 때의 대체 목록이라, 공급자가 주는 값(모니터 해상도)을 막지 않는다.
                    outValue = string( value );
                    return UserSettingSetResult::Accepted;
                }
                for ( const UserSettingOption& option : def._listOption )
                {
                    if ( StringUtil::equals( value, option._value ) )
                    {
                        outValue = option._value;
                        return UserSettingSetResult::Accepted;
                    }
                }
                return UserSettingSetResult::Rejected;
            }
            case UserSettingKind::KeyBinding:
            {
                if ( value.empty() )
                {
                    outValue.clear();
                    return UserSettingSetResult::Accepted;
                }
                InputSlot slot;
                if ( InputSlot::tryParse( value, slot ) == false )
                    return UserSettingSetResult::Rejected;
                outValue = InputSlot::toText( slot );
                return UserSettingSetResult::Accepted;
            }
            case UserSettingKind::String:
            {
                outValue = string( value );
                return UserSettingSetResult::Accepted;
            }
            case UserSettingKind::Count:
            {
                break;
            }
        }
        return UserSettingSetResult::Rejected;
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
        for ( const UserSettingsSchemaOwner& owner : _listOwner )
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
