#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Zone/ZoneCompiledModule.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Behavior/AttributeName.h"
#include "Engine/Behavior/ConditionRegistry.h"
#include "Engine/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityActions.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Zone/IZoneModuleProcessor.h"

#include <cmath>

namespace sw
{
    /** @brief 식이 속성을 읽을 오브젝트입니다. 건 쪽 · 출처를 읽게 되면 열거자를 더한다. */
    ENUM()
    enum class ZoneValueScope : uint8
    {
        Target = 0, ///< 값을 묻는 대상(`ZoneSample::_pTarget`)
    };

    /**
     * @brief 조건 `zoneAttribute( 범위, 속성 )` 의 칸입니다(`20 * (1 - zoneAttribute(Target, FireResist))`).
     * @details 범위는 열거자라 철자가 틀리면 읽기 오류고, 속성은 어트리뷰트 선언 표에 없는 이름이면 읽기 오류다(언리얼 `FGameplayAttribute` 처럼 읽을 때 정해진 선택).
     */
    REFLECT()
    struct ZoneAttributeArgument
    {
        REFLECT_BODY();

        PROPERTY( Required )
        ZoneValueScope _scope{ ZoneValueScope::Target };
        PROPERTY( Required )
        AttributeName _attribute{};
    };

    namespace
    {
        struct ZoneModuleInternal
        {
            static const ZoneSample* findSample( const GameplayContext& context )
            {
                return context.find<ZoneSampleSlot>();
            }

            static float64 readDepth01( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_zoneDepth01 ) : std::nan( "" );
            }

            static float64 readDistanceToCenter( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_distanceToCenter ) : std::nan( "" );
            }

            static float64 readImmersion( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_immersion ) : std::nan( "" );
            }

            static float64 readTimeInside( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_timeInside ) : std::nan( "" );
            }

            static float64 readImpactSpeed( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_impactSpeed ) : std::nan( "" );
            }

            static float64 readContactNormal( const GameplayContext& context, const EmptyParams& /*args*/ )
            {
                const ZoneSample* pSample = findSample( context );
                return pSample != nullptr ? static_cast<float64>( pSample->_contactNormalUp ) : std::nan( "" );
            }

            static const GameObject* findScopeObject( const ZoneSample& sample, ZoneValueScope scope )
            {
                switch ( scope )
                {
                    case ZoneValueScope::Target:
                        return sample._pTarget;
                }
                return nullptr;
            }

            /** @brief 범위 오브젝트의 어빌리티 속성(current)입니다. 그 오브젝트에 속성이 없으면 값이 없음(NaN, 어떤 비교에도 거짓)입니다. */
            static float64 readAttribute( const GameplayContext& context, const ZoneAttributeArgument& args )
            {
                const ZoneSample* const pSample = findSample( context );
                const GameObject* const pObject = pSample != nullptr ? findScopeObject( *pSample, args._scope ) : nullptr;
                if ( pObject == nullptr )
                    return std::nan( "" );
                const AbilitySystemComponent* pAbility = pObject->getComponent<AbilitySystemComponent>();
                if ( pAbility == nullptr )
                    return std::nan( "" );
                const optional<float32> value = pAbility->getAttributeValue( args._attribute.getName() );
                return value.has_value() ? static_cast<float64>( *value ) : std::nan( "" );
            }

            /**
             * @brief 식을 컴파일합니다. 틀리면 오류를 남기고 false 이며 @p outExpr 는 빈 식입니다.
             * @details 지역 식의 이름은 인자 없는 등록 조건(`timeInside` · `zoneDepth01`)뿐이라 이름 표는 `none` 이다. 속성은 범위를 함께 적는다(`zoneAttribute(Target, FireResist)`,
             *          언리얼 `FAttributeBasedFloat` 가 속성과 출처 · 대상을 함께 고르는 것과 같다). 속성 이름은 인자 칸(`AttributeName`)이 어트리뷰트 선언 표와 대조한다.
             */
            static bool compileExpr( string_view text, const string& sourceName, ConditionExpr& outExpr )
            {
                return ConditionExpr::compile( text, sourceName, outExpr, ConditionNameResolver::none() );
            }

            /** @brief `x,y,z` 를 읽습니다. 셋이 아니거나 수가 아니면 false 입니다. */
            static bool parseVector( string_view text, float3& outVector )
            {
                const vector<string_view> listToken = StringUtil::split( text, ",", StringSplitParams{ true, false } );
                float32                   arrValue[3]{};
                if ( listToken.size() != 3 )
                    return false;
                for ( size_t index = 0; index < 3; ++index )
                {
                    if ( StringUtil::parseFloat( listToken[index], arrValue[index] ) == false )
                        return false;
                }
                outVector = float3{ arrValue[0], arrValue[1], arrValue[2] };
                return true;
            }

            /** @brief `;` 로 나눈 동작 목록을 읽고 카탈로그 참조를 봅니다. 하나라도 틀리면 false 입니다. */
            static bool compileActions( string_view text, const string& sourceName, const AbilityCatalog* pCatalog, vector<GameActionCall>& outListCall )
            {
                outListCall.clear();
                bool bOk = true;
                for ( const string_view token : GameActionCall::splitCallList( text ) )
                {
                    GameActionCall call;
                    if ( GameActionCall::compileText( token, sourceName, call ) == false || AbilityActions::validateReferences( call, pCatalog, sourceName ) == false )
                    {
                        bOk = false;
                        continue;
                    }
                    outListCall.push_back( call );
                }
                return bOk;
            }

            /** @brief 열거자 이름 @p text 를 값으로 읽습니다. 모르는 이름이면 고를 수 있는 이름(대소문자만 다르면 그 철자)을 적고 false 입니다. */
            static bool compileEnum( const ZoneParamInfo& info, string_view text, const string& sourceName, ZoneCompiledParam& outParam )
            {
                outParam._pEnum = info._pFindEnum();
                if ( outParam._pEnum != nullptr && outParam._pEnum->tryParse( text, outParam._enumValue ) )
                    return true;
                if ( outParam._pEnum == nullptr )
                {
                    SW_LOG_ERROR_ID( "Zone.ChoiceInvalid", "%#: %# '%#' cannot be read - its enum is not registered", sourceName, info._pName, text );
                    return false;
                }
                const string_view caseVariant = outParam._pEnum->findCaseVariantName( text );
                if ( caseVariant.empty() == false )
                {
                    SW_LOG_ERROR_ID( "Zone.ChoiceInvalid", "%#: %# '%#' is not a value of %# - names are case-sensitive, did you mean '%#'?", sourceName, info._pName, text,
                                     outParam._pEnum->_name.c_str(), caseVariant );
                    return false;
                }
                StringBuilder<constant::buffer::kMax256> names;
                for ( const EnumeratorInfo& enumerator : outParam._pEnum->_listEnumerator )
                {
                    if ( outParam._pEnum->isValidValue( enumerator._value ) )
                        names.appendFormat( names.view().empty() ? "%#" : ", %#", enumerator._name.toString() );
                }
                SW_LOG_ERROR_ID( "Zone.ChoiceInvalid", "%#: %# '%#' is not one of %#", sourceName, info._pName, text, names.view() );
                return false;
            }

            /** @brief 칸 @p info 의 형식대로 @p text 를 @p outParam 에 해석합니다. */
            static bool compileParam( const ZoneParamInfo& info, string_view text, const string& sourceName, const AbilityCatalog* pCatalog, ZoneCompiledParam& outParam )
            {
                outParam._kind = info._kind;
                outParam._text = string( text );
                switch ( info._kind )
                {
                    case ZoneParamKind::Number:
                    {
                        return compileExpr( text, sourceName, outParam._expr );
                    }
                    case ZoneParamKind::Text:
                    {
                        outParam._textName = hashed_string( outParam._text.c_str() );
                        return true;
                    }
                    case ZoneParamKind::Enum:
                    {
                        return compileEnum( info, text, sourceName, outParam );
                    }
                    case ZoneParamKind::Vector:
                    {
                        if ( parseVector( text, outParam._vector ) )
                            return true;
                        SW_LOG_ERROR_ID( "Zone.VectorInvalid", "%#: '%#' is not x,y,z", sourceName, text );
                        return false;
                    }
                    case ZoneParamKind::Actions:
                    {
                        return compileActions( text, sourceName, pCatalog, outParam._listCall );
                    }
                }
                return false;
            }

            /** @brief 모듈 하나를 처리기 표로 해석합니다. */
            static bool compileModule( const ZoneModuleDef& def, const string& profileName, const AbilityCatalog* pCatalog, ZoneCompiledModule& outModule )
            {
                StringBuilder<constant::buffer::kMax256> sourceNameBuilder;
                sourceNameBuilder.appendFormat( "%# module '%#'", profileName, def._name.c_str() );
                const string sourceName{ sourceNameBuilder.view() };
                outModule._name       = def._name;
                outModule._kind       = def._kind;
                outModule._pProcessor = ZoneModuleRegistry::find( def._kind.view() );
                outModule._target     = def._target == ZoneTargetRole::Inherit ? ZoneTargetRole::Occupant : def._target;
                if ( outModule._pProcessor == nullptr )
                {
                    SW_LOG_ERROR_ID( "Zone.ModuleKindUnknown", "%#: kind '%#' has no processor (known: %#)", sourceName, def._kind.c_str(), ZoneModuleRegistry::joinNames() );
                    return false;
                }
                bool bOk = compileExpr( def._condition, sourceName, outModule._condition );

                vector<ZoneParamInfo> listInfo;
                outModule._pProcessor->collectParamInfo( listInfo );
                // 처리기는 칸을 표 번호로 읽는다(`getParam`) — 빠진 필수 칸도 자리를 채워 뒤 칸의 번호가 밀리지 않게 한다.
                for ( const ZoneParamInfo& info : listInfo )
                {
                    SW_ASSERT( info._pName != nullptr ); // 처리기가 표 번호 하나를 비웠다
                    ZoneCompiledParam   param;
                    const ZoneParamDef* pDef = def.findParam( hashed_string( info._pName ) );
                    param._name              = hashed_string( info._pName );
                    param._kind              = info._kind;
                    if ( pDef == nullptr && info._pDefault == nullptr )
                    {
                        SW_LOG_ERROR_ID( "Zone.ParamMissing", "%#: kind '%#' needs parameter '%#'", sourceName, def._kind.c_str(), info._pName );
                        bOk = false;
                    }
                    else
                    {
                        bOk = compileParam( info, pDef != nullptr ? string_view( pDef->_value ) : string_view( info._pDefault ), sourceName, pCatalog, param ) && bOk;
                    }
                    // 식이 값을 내지 못하면 칸을 적지 않은 것과 같게 기본값을 쓴다(중력 배율 · 마찰의 기본값 1 은 0 과 뜻이 반대다).
                    const bool bNumberDefault = info._kind == ZoneParamKind::Number && info._pDefault != nullptr;
                    if ( bNumberDefault && StringUtil::parseFloat( info._pDefault, param._missingValue ) == false )
                        reportFatalError( "지역 모듈 종류 '%#' 가 수치 칸 '%#' 의 기본값을 수가 아닌 '%#' 로 선언했다", def._kind.c_str(), info._pName, info._pDefault );
                    outModule._listParam.push_back( std::move( param ) );
                }
                // 표 밖의 이름 — 할 일 모듈이면 동작이 읽는 값(식), 아니면 오타다.
                for ( const ZoneParamDef& paramDef : def._listParam )
                {
                    const bool bDeclared = std::any_of( listInfo.begin(), listInfo.end(), [&paramDef]( const ZoneParamInfo& info )
                    { return paramDef._name == hashed_string( info._pName ); } );
                    if ( bDeclared )
                        continue;
                    if ( outModule._pProcessor->supportsActionParams() == false )
                    {
                        SW_LOG_ERROR_ID( "Zone.ParamUnknown", "%#: kind '%#' has no parameter '%#'", sourceName, def._kind.c_str(), paramDef._name.c_str() );
                        bOk = false;
                        continue;
                    }
                    ZoneCompiledParam param;
                    param._name        = paramDef._name;
                    param._bExtraValue = SW_TRUE;
                    bOk                = compileParam( ZoneParamInfo{ paramDef._name.c_str(), ZoneParamKind::Number }, paramDef._value, sourceName, pCatalog, param ) && bOk;
                    outModule._listParam.push_back( std::move( param ) );
                }
                const hashed_string radiusName( "radius" );
                for ( size_t index = 0; index < outModule._listParam.size(); ++index )
                {
                    if ( outModule._listParam[index]._name != radiusName )
                        continue;
                    outModule._nearbyRadiusParam = static_cast<uint32>( index );
                    break;
                }
                // 근처 반경은 대상을 고르기 전에 대상 없는 문맥으로 평가한다(`ZoneTracker::resolveRoleTargets`) — 문맥을 읽는 식은 값이 없어 늘 기본값이 된다.
                const bool bNearbyRadius = outModule._target == ZoneTargetRole::Nearby && outModule._nearbyRadiusParam.has_value();
                if ( bNearbyRadius && outModule._listParam[*outModule._nearbyRadiusParam].usesContext() )
                {
                    SW_LOG_ERROR_ID( "Zone.NearbyRadiusReadsTarget", "%#: 근처 대상의 radius 는 대상을 고르기 전에 정해진다 - 위치 값 · 속성 · 태그를 읽지 않는 수나 식으로 적는다", sourceName );
                    bOk = false;
                }
                if ( def._listCase.empty() == false && outModule._pProcessor->supportsCaseList() == false )
                {
                    SW_LOG_ERROR_ID( "Zone.CasesNotAccepted", "%#: kind '%#' does not take cases", sourceName, def._kind.c_str() );
                    bOk = false;
                }
                for ( const ZoneCaseDef& caseDef : def._listCase )
                {
                    ZoneCompiledCase compiled;
                    compiled._name = caseDef._name;
                    bOk            = compileExpr( caseDef._condition, sourceName, compiled._condition ) && bOk;
                    bOk            = compileActions( caseDef._do, sourceName, pCatalog, compiled._listCall ) && bOk;
                    outModule._listCase.push_back( std::move( compiled ) );
                }
                return bOk && outModule._pProcessor->validateModule( outModule, sourceName );
            }
        };
    } // namespace

    SW_CONDITION( zoneDepth01, EmptyParams, &ZoneModuleInternal::readDepth01 );
    SW_CONDITION( distanceToCenter, EmptyParams, &ZoneModuleInternal::readDistanceToCenter );
    SW_CONDITION( immersion, EmptyParams, &ZoneModuleInternal::readImmersion );
    SW_CONDITION( timeInside, EmptyParams, &ZoneModuleInternal::readTimeInside );
    SW_CONDITION( impactSpeed, EmptyParams, &ZoneModuleInternal::readImpactSpeed );
    SW_CONDITION( contactNormal, EmptyParams, &ZoneModuleInternal::readContactNormal );
    SW_CONDITION( zoneAttribute, ZoneAttributeArgument, &ZoneModuleInternal::readAttribute );
} // namespace sw

namespace sw
{
    SW_DEFINE_LOCKED_REGISTRATION_LIST( IZoneModuleProcessor::getEntries, const IZoneModuleProcessor, "ZoneModuleRegistry", RegistrationOrder::Insertion, true )
} // namespace sw

namespace sw
{
    const ZoneCompiledParam* ZoneCompiledModule::findParam( const hashed_string& name ) const
    {
        for ( const ZoneCompiledParam& param : _listParam )
        {
            if ( param._name == name )
                return &param;
        }
        return nullptr;
    }

    bool ZoneCompiledParam::usesContext() const
    {
        bool bReads = false;
        _expr.forEachCall( [&bReads]( ConditionFunction, const void* )
        { bReads = true; } );
        return bReads;
    }

    float32 ZoneCompiledModule::evaluateNumber( const ZoneCompiledParam& param, const GameplayContext& context )
    {
        if ( param._kind != ZoneParamKind::Number )
            return 0.0f;
        // 값이 없음(대상에 없는 속성 — NaN, 0 나누기 · float32 를 넘는 값 — 무한)은 칸을 적지 않은 것과 같다.
        const float64 value    = param._expr.evaluateNumber( context );
        const bool    bInRange = -MathUtil::kMaxFloat <= value && value <= MathUtil::kMaxFloat; // NaN 은 어느 비교도 거짓이다
        return bInRange ? static_cast<float32>( value ) : param._missingValue;
    }

    void ZoneCompiledModule::evaluateActionParams( const GameplayContext& context, ActionValues& outValues ) const
    {
        for ( const ZoneCompiledParam& param : _listParam )
        {
            if ( param._bExtraValue == SW_FALSE )
                continue;
            if ( outValues.set( param._name, evaluateNumber( param, context ) ) == false )
                SW_LOG_ERROR_ONCE_ID( "Zone.TooManyValues", "Zone module '%#' has more than %# values for its actions", _name.c_str(), ActionValues::kCapacity );
        }
    }

    bool ZoneCompiledProfile::compile( const ZoneProfile& profile, string_view sourceName, const AbilityCatalog* pCatalog )
    {
        _listModule.clear();
        _sourceName = string( sourceName );
        bool bOk    = true;
        for ( const ZoneModuleDef& def : profile._listModule )
        {
            ZoneCompiledModule module;
            bOk = ZoneModuleInternal::compileModule( def, _sourceName, pCatalog, module ) && bOk;
            _listModule.push_back( std::move( module ) );
        }
        if ( bOk == false )
            _listModule.clear(); // 반쯤 맞은 프로필로 돌지 않는다
        return bOk;
    }

    void ZoneEventContext::invoke( const vector<GameActionCall>& listCall ) const
    {
        for ( const GameActionCall& call : listCall )
        {
            ActionContext actionContext;
            actionContext._world  = _world;
            actionContext._pOwner = _pTarget;
            (void)call.invoke( actionContext ); // 실패(대상에 컴포넌트가 없다 · 무적)는 동작 추적(`action.trace`)이 남긴다 — 다음 할 일은 그대로 한다
        }
    }

    void ZoneEventContext::runFirstMatchingCase( const vector<GameActionCall>& listDefault ) const
    {
        if ( _pModule == nullptr || _pModule->_listCase.empty() )
        {
            invoke( listDefault );
            return;
        }
        for ( const ZoneCompiledCase& caseDef : _pModule->_listCase )
        {
            if ( caseDef._condition.evaluate( _world ) )
            {
                invoke( caseDef._listCall );
                return;
            }
        }
    }
} // namespace sw

#include "ZoneCompiledModule.cpp.gen.inl"
