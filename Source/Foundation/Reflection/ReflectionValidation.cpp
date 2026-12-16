#include "pch.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Reflection/DataValidator.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/IPropertyNameCheck.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct ReflectionValidationInternal
        {
            /** @brief 이름 칸 검사 창구의 자리입니다(이미지에 하나, EngineDev 의 정적 등록자가 건다). */
            static SW_DEFINE_REGISTRATION_SLOT( getNameCheckSlot, const IPropertyNameCheck, "PropertyNameCheck" )

                /** @brief 이름 칸 검사를 돌릴 프로퍼티면 true 입니다. 판정은 창구가 걸렸는지 보지 않고 구성으로만 정한다(타입 등록이 EngineDev 보다 먼저 돌 수 있다). */
                static bool hasNameSourceCheck( const PropertyInfo& prop )
            {
                return build::kShipping == false && prop._metadata->_nameSource.empty() == false;
            }

            /** @brief 사슬의 한 단계 @p levelType 에 올라온 데이터 검증 함수(`DataValidator`)가 있으면 true 입니다. */
            static bool isValidatorTarget( const TypeInfo& levelType )
            {
                for ( const DataValidator* pValidator : DataValidator::getEntries().getItems() )
                {
                    if ( pValidator->_pFindType() == &levelType )
                        return true;
                }
                return false;
            }

            /**
             * @brief @p type 의 사슬, 또는 값으로 든 구조체 · 시퀀스 원소 타입(검증이 내려가는 곳)에 올라온 데이터 검증 함수가 하나라도 있으면 true 입니다.
             * @details 등록은 형식 등록 뒤(개발 모듈 적재)에 붙어 판정 비트(`computeHasValidator`)에 넣지 못하고 부를 때 구한다. 목록이 빈 구성(배포)은 바로 false 다.
             *          닿는 타입마다 한 번만 본다(@p inoutVisited). 깊이 한도로만 끊으면 서로를 담는 타입 쌍에서 칸 수의 깊이 제곱만큼 돈다.
             */
            static bool hasRegisteredValidator( const TypeInfo& type, const TypeRegistry& registry, unordered_set<const TypeInfo*>& inoutVisited )
            {
                if ( DataValidator::getEntries().getItems().empty() || inoutVisited.insert( &type ).second == false )
                    return false;
                for ( const TypeInfo* pLevel : type.getTypeChain() )
                {
                    if ( isValidatorTarget( *pLevel ) )
                        return true;
                }
                for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
                {
                    if ( prop._bIsBitField == SW_TRUE )
                        continue;
                    const TypeInfo* pNested = findNestedValueType( registry, prop );
                    if ( pNested != nullptr && hasRegisteredValidator( *pNested, registry, inoutVisited ) )
                        return true;
                }
                return false;
            }

            /** @brief `validateObject` 가 돌 것이 있는지입니다 — 판정 비트(이름 칸 · 읽기 검사)나 올라온 데이터 검증 함수. */
            static bool hasAnyValidator( const TypeInfo& type, const TypeRegistry& registry )
            {
                unordered_set<const TypeInfo*> uniqueVisited;
                return type.hasValidator() || hasRegisteredValidator( type, registry, uniqueVisited );
            }

            /** @brief 검증 한 번 동안만 드는 답입니다 — 타입마다 `hasAnyValidator`, 출처마다 이름 표(`PropertyNameListCache`). */
            struct PassCache
            {
                unordered_map<const TypeInfo*, bool> _mapHasAny;
                PropertyNameListCache                _mapNameList;
            };

            /** @brief `hasAnyValidator` 를 검증 한 번 안에서 타입마다 한 번만 구합니다. 원소마다 내려갈 때 타입 그래프를 다시 걷지 않는다. */
            static bool hasAnyValidatorCached( const TypeInfo& type, const TypeRegistry& registry, unordered_map<const TypeInfo*, bool>& inoutMapHasAny )
            {
                const auto foundIt = inoutMapHasAny.find( &type );
                if ( foundIt != inoutMapHasAny.end() )
                    return foundIt->second;
                const bool bHasAny = hasAnyValidator( type, registry );
                inoutMapHasAny.emplace( &type, bHasAny );
                return bHasAny;
            }

            /** @brief 사슬의 한 단계 @p levelType 에 올라온 데이터 검증 함수를 부릅니다. 적은 프로퍼티가 그 형식에 없으면 등록 결함이라 오류로 적는다. */
            static void runRegisteredValidators( const TypeInfo& levelType, const void* pInstance, ValidationContext& context )
            {
                for ( const DataValidator* pValidator : DataValidator::getEntries().getItems() )
                {
                    if ( pValidator->_pFindType() != &levelType )
                        continue;
                    hashed_string propertyName;
                    if ( pValidator->_pPropertyName != nullptr )
                    {
                        propertyName = hashed_string{ pValidator->_pPropertyName };
                        if ( levelType.findPropertyInHierarchy( propertyName ) == nullptr )
                        {
                            context.setScope( levelType._fullyQualifiedName, hashed_string{} );
                            context.addError( "Reflection.DataValidatorUnknownProperty", "Data validator '%#' names property '%#', which %# does not have", pValidator->_pName,
                                              pValidator->_pPropertyName, levelType._fullyQualifiedName.c_str() );
                            continue;
                        }
                    }
                    context.setScope( levelType._fullyQualifiedName, propertyName );
                    pValidator->_pValidate( pInstance, context );
                }
            }

            /** @brief 값으로 든 반사 구조체의 타입입니다(내장 타입 · 열거형은 아니다). 없으면 nullptr 입니다. */
            static const TypeInfo* findNestedType( const hashed_string& typeName, const TypeResolver& resolver )
            {
                if ( typeName.empty() )
                    return nullptr;
                const TypeInfo* pType = resolver.find( typeName );
                if ( pType == nullptr || pType->isPrimitive() )
                    return nullptr;
                return pType;
            }

            /** @brief 원소로 내려갈 시퀀스면 true 입니다(맵 · 중첩 컨테이너는 내려가지 않는다). */
            static bool hasSequenceElement( const PropertyInfo& prop )
            {
                const bool bNestedContainer = prop._nestedContainer != nullptr && prop._nestedContainer->_elementNested != nullptr;
                return prop._bIsContainer == SW_TRUE && prop._containerWrapper != nullptr && prop._containerWrapper->asSequence() != nullptr && bNestedContainer == false;
            }

            /** @brief 시퀀스 원소가 반사 구조체면 그 타입입니다. 등록 판정(`computeHasValidator`)의 길이라 준 조회(@p resolver)로 찾는다. */
            static const TypeInfo* findSequenceElementType( const PropertyInfo& prop, const TypeResolver& resolver )
            {
                return hasSequenceElement( prop ) ? findNestedType( prop._elementTypeName, resolver ) : nullptr;
            }

            /**
             * @brief 형식에 묶인 검사가 있는지 — 자기 사슬의 읽기 검사 · 이름 칸 검사, 값으로 든 구조체 · 시퀀스 원소 타입의 것까지. 올라온 데이터 검증 함수는 `hasRegisteredValidator` 가 본다.
             * @param bReadOnly 참이면 읽기 검사(`REFLECT( ReadValidate )`)만 본다
             * @param inoutVisited 이 판정에서 이미 본 타입이다. 닿는 타입마다 한 번만 본다(서로를 담는 타입 쌍에서 깊이 한도까지 갈래마다 다시 걸으면 칸 수의 깊이 제곱이다).
             */
            static bool computeHasValidator( const TypeInfo& type, const TypeResolver& resolver, const bool bReadOnly, unordered_set<const TypeInfo*>& inoutVisited )
            {
                if ( inoutVisited.insert( &type ).second == false )
                    return false;
                for ( const TypeInfo* pLevel : type.getTypeChain() )
                {
                    if ( pLevel->_pReadValidate != nullptr )
                        return true;
                }
                for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
                {
                    if ( bReadOnly == false && hasNameSourceCheck( prop ) )
                        return true;
                    const TypeInfo* pNested          = prop._bIsContainer == SW_TRUE ? findSequenceElementType( prop, resolver ) : findNestedType( prop._typeName, resolver );
                    const bool      bNestedValidator = pNested != nullptr && computeHasValidator( *pNested, resolver, bReadOnly, inoutVisited );
                    if ( bNestedValidator )
                        return true;
                }
                return false;
            }

            /** @brief 검증이 내려갈 타입입니다 — 값 구조체 또는 시퀀스 원소 구조체. 프로퍼티의 묶음(`PropertyInfo::resolveValueFacts`)에서 읽어 원소마다 레지스트리를 찾지 않는다. */
            static const TypeInfo* findNestedValueType( const TypeRegistry& registry, const PropertyInfo& prop )
            {
                if ( prop._bIsContainer == SW_FALSE )
                    return prop.resolveValueFacts( registry ).findStructType();
                return hasSequenceElement( prop ) ? prop.resolveElementFacts( registry ).findStructType() : nullptr;
            }

            /**
             * @param bReadOnly 참이면 읽기 검사(`REFLECT( ReadValidate )`)만 돌린다 — 배포와 개발 구성이 같은 답을 내야 하는 읽기 거절 자리(`validateRead`)
             * @param inoutPass 이 검증 한 번의 답(`hasAnyValidatorCached` · 이름 칸 출처 표)이다
             */
            static uint32 validate( const TypeInfo& type, const void* pInstance, ValidationContext& context, const bool bReadOnly, const uint32 depth, const TypeRegistry& registry,
                                    PassCache& inoutPass )
            {
                const bool bHasAny = bReadOnly ? type.hasReadValidator() : hasAnyValidatorCached( type, registry, inoutPass._mapHasAny );
                if ( pInstance == nullptr || bHasAny == false )
                    return 0;
                if ( constant::reflection::kValueLimits.allowsDepth( depth ) == false )
                {
                    context.setScope( type._fullyQualifiedName, hashed_string{} );
                    context.addError( "Reflection.ValueNestingTooDeep", "Validation of '%#' went deeper than %# nested values - the rest of this value is not validated",
                                      type._fullyQualifiedName.c_str(), constant::reflection::kValueLimits._maxDepth );
                    return 1;
                }
                const size_t issueCountBefore = context.getIssues().size();

                for ( const PropertyInfo& prop : type.getPropertiesWithBase() )
                {
                    if ( bReadOnly == false && hasNameSourceCheck( prop ) )
                    {
                        context.setScope( type._fullyQualifiedName, prop._name );
                        IPropertyNameCheck::find()->validateProperty( prop, pInstance, context, inoutPass._mapNameList ); // 판정이 배포를 빼므로 창구가 없으면 `find` 가 멈춘다
                    }
                    if ( prop._bIsBitField == SW_TRUE )
                        continue;
                    const void*     pValue  = prop.getRawPointer( pInstance );
                    const TypeInfo* pNested = findNestedValueType( registry, prop );
                    if ( pNested == nullptr )
                        continue;
                    if ( prop._bIsContainer == SW_FALSE )
                    {
                        validate( *pNested, pValue, context, bReadOnly, depth + 1, registry, inoutPass );
                        continue;
                    }
                    const ISequenceContainerWrapper* pSequence    = prop._containerWrapper->asSequence();
                    const size_t                     elementCount = pSequence->getSize( pValue );
                    for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                    {
                        validate( *pNested, pSequence->getElementConst( pValue, elementIndex ), context, bReadOnly, depth + 1, registry, inoutPass );
                    }
                }

                // 타입 검증은 기반부터 — 파생의 검증이 기반이 이미 본 것을 다시 적지 않게 순서를 정해 둔다.
                const TypeChain chain = type.getTypeChain();
                for ( uint32 level = chain.size(); level > 0; --level )
                {
                    const TypeInfo& levelType = *chain[level - 1];
                    context.setScope( levelType._fullyQualifiedName, hashed_string{} );
                    if ( levelType._pReadValidate != nullptr )
                        levelType._pReadValidate( pInstance, context );
                    if ( bReadOnly == false )
                        runRegisteredValidators( levelType, pInstance, context );
                }
                context.setScope( hashed_string{}, hashed_string{} );
                return static_cast<uint32>( context.getIssues().size() - issueCountBefore );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ValidationContext::ValidationContext()
        : _listIssue{}
        , _sourceLabel{}
        , _typeName{}
        , _propertyName{}
        , _sourceID{ 0 }
        , _componentID{ 0 }
    {
    }

    ValidationContext::ValidationContext( const string_view sourceLabel )
        : ValidationContext()
    {
        _sourceLabel = string( sourceLabel );
    }

    void ValidationContext::addError( const string_view message )
    {
        add( LogLevel::Error, nullptr, message, ValidationPropertyEdit{} );
    }

    void ValidationContext::addWarning( const string_view message )
    {
        add( LogLevel::Warning, nullptr, message, ValidationPropertyEdit{} );
    }

    void ValidationContext::addElementError( const utf8* const pLogID, const string_view elementName, const string_view message )
    {
        StringBuilder<constant::buffer::kMax512> text; // 원소 이름에 글(최대 256)이 붙는다
        text.appendFormat( "<%#> %#", elementName.empty() ? string_view( "?" ) : elementName, message );
        add( LogLevel::Error, pLogID, text.view(), ValidationPropertyEdit{} );
    }

    bool ValidationContext::report() const
    {
        for ( const ValidationIssue& issue : _listIssue )
        {
            // id 는 적은 쪽이 글자 상수로 넘긴 것이다(`addError( pLogID, … )` 의 약속).
            const utf8* pLogID = issue._pLogID != nullptr ? issue._pLogID : "Validation.Issue";
            if ( issue._sourceLabel.empty() )
                SW_LOG_WRITE( issue._severity, pLogID, "%#", issue._message );
            else if ( issue._line > 0 )
                SW_LOG_WRITE( issue._severity, pLogID, "%#:%#: %#", issue._sourceLabel, issue._line, issue._message );
            else
                SW_LOG_WRITE( issue._severity, pLogID, "%#: %#", issue._sourceLabel, issue._message );
        }
        return hasError() == false;
    }

    expected<void> ValidationContext::toExpected() const
    {
        if ( hasError() == false )
            return {};
        Error error{ ErrorKind::InvalidArgument, "the data does not pass validation" };
        if ( _sourceLabel.empty() == false )
            error.appendDetail( _sourceLabel ).appendDetail( ": " );
        error.appendDetail( joinMessages() );
        return unexpected( error );
    }

    string ValidationContext::joinMessages() const
    {
        string result;
        for ( const ValidationIssue& issue : _listIssue )
        {
            if ( result.empty() == false )
                result.append( "\n" );
            result.append( issue._message );
        }
        return result;
    }

    bool ValidationContext::hasError() const noexcept
    {
        return VectorUtil::containsBy<&ValidationIssue::_severity>( _listIssue, LogLevel::Error );
    }

    uint32 ValidationContext::countWithLogID( const utf8* const pLogID ) const
    {
        uint32 count = 0;
        for ( const ValidationIssue& issue : _listIssue )
        {
            if ( issue._pLogID != nullptr && StringUtil::equals( issue._pLogID, pLogID ) )
                ++count;
        }
        return count;
    }

    void ValidationContext::setSource( const uint64 sourceID, const string_view sourceLabel )
    {
        _sourceID    = sourceID;
        _sourceLabel = string( sourceLabel );
        _componentID = 0;
    }

    void ValidationContext::setScope( const hashed_string& typeName, const hashed_string& propertyName )
    {
        _typeName     = typeName;
        _propertyName = propertyName;
    }

    void ValidationContext::add( const LogLevel severity, const utf8* const pLogID, const string_view message, const ValidationPropertyEdit& fix, const uint32 line )
    {
        ValidationIssue issue;
        issue._fix = fix;
        if ( fix._valueText.empty() == false || fix._description.empty() == false )
        {
            // 고칠 프로퍼티를 적지 않았으면 지금 검증하는 프로퍼티다(프로퍼티 검증 함수의 흔한 경우)
            if ( issue._fix._propertyName.empty() )
                issue._fix._propertyName = _propertyName;
            SW_ASSERT( issue._fix._propertyName.empty() == false ); // 타입 검증 함수의 고침은 프로퍼티를 적어야 한다
        }
        issue._message      = string( message );
        issue._sourceLabel  = _sourceLabel;
        issue._typeName     = _typeName;
        issue._propertyName = _propertyName;
        issue._sourceID     = _sourceID;
        issue._componentID  = _componentID;
        issue._line         = line;
        issue._pLogID       = pLogID;
        issue._severity     = severity;
        _listIssue.push_back( std::move( issue ) );
    }

    uint32 ReflectionValidation::validateObject( const TypeInfo& type, const void* pInstance, ValidationContext& context )
    {
        ReflectionValidationInternal::PassCache pass;
        return ReflectionValidationInternal::validate( type, pInstance, context, false, 0, TypeRegistry::getBound(), pass );
    }

    ValidationContext ReflectionValidation::validateRead( const TypeInfo& type, const void* pInstance )
    {
        ValidationContext                       context;
        ReflectionValidationInternal::PassCache pass;
        (void)ReflectionValidationInternal::validate( type, pInstance, context, true, 0, TypeRegistry::getBound(), pass );
        return context;
    }

    bool ReflectionValidation::hasValidator( const TypeInfo& type )
    {
        return ReflectionValidationInternal::hasAnyValidator( type, TypeRegistry::getBound() );
    }

    SW_DEFINE_REGISTRATION_LIST( DataValidator::getEntries, const DataValidator, "DataValidator", RegistrationOrder::Insertion, true )

    bool ReflectionValidation::computeHasValidator( const TypeInfo& type, const TypeResolver& resolver )
    {
        unordered_set<const TypeInfo*> uniqueVisited;
        return ReflectionValidationInternal::computeHasValidator( type, resolver, false, uniqueVisited );
    }

    bool ReflectionValidation::hasReadValidator( const TypeInfo& type )
    {
        return type.hasReadValidator();
    }

    bool ReflectionValidation::computeHasReadValidator( const TypeInfo& type, const TypeResolver& resolver )
    {
        unordered_set<const TypeInfo*> uniqueVisited;
        return ReflectionValidationInternal::computeHasValidator( type, resolver, true, uniqueVisited );
    }

    const IPropertyNameCheck* IPropertyNameCheck::find()
    {
        return ReflectionValidationInternal::getNameCheckSlot().getDevRequired();
    }

    Subscription IPropertyNameCheck::subscribe( const IPropertyNameCheck* pCheck )
    {
        return ReflectionValidationInternal::getNameCheckSlot().bind( pCheck, "Property name check" );
    }
} // namespace sw
