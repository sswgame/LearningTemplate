#include "pch.h"

#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct PropertyConstraintsInternal
        {
            using RangeComponents = float64[PropertyInfo::kMaxRangeComponentCount];

            /**
             * @brief 성분마다 @p range 밖이면 "경로 = 값 is outside [아래, 위]" 한 줄을 더합니다. 성분이 여럿이면 경로에 `.x` · `.y` … 를 붙인다.
             * @details 성분은 칸의 범위 읽기(`PropertyInfo::readRangeComponents`) 하나가 정한다. 수 · 시각(틱 수) · 벡터 성분이고, 시간 길이는 칸 단위로 센 수다.
             *          읽지 못하는 형식에 Min · Max 를 적은 칸은 등록이 멈추므로(`PropertyInfo::isDeclaredRangeReadable`) 여기까지 오지 않는다.
             */
            static void appendRangeError( const string& path, const PropertyInfo& prop, const ReflectBuiltinIndex builtinIndex, const ValueAddress value,
                                          const PropertyAllowedRange& range, vector<string>& outListError )
            {
                static constexpr const utf8* kArrComponentName[PropertyInfo::kMaxRangeComponentCount] = { "x", "y", "z", "w" };
                RangeComponents              arrComponent{};
                const uint8                  count = prop.readRangeComponents( builtinIndex, value.get(), arrComponent );
                for ( uint8 index = 0; index < count; ++index )
                {
                    if ( range.contains( arrComponent[index] ) )
                        continue;
                    const string                             lower = range._bHasMin ? to_string( range._min ) : string( "-" );
                    const string                             upper = range._bHasMax ? to_string( range._max ) : string( "-" );
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    if ( count == 1 )
                        textBuilder.appendFormat( "%# = %# is outside [%#, %#]", path, arrComponent[index], lower, upper );
                    else
                        textBuilder.appendFormat( "%#.%# = %# is outside [%#, %#]", path, kArrComponentName[index], arrComponent[index], lower, upper );
                    outListError.push_back( textBuilder.toString() );
                }
            }

            /** @brief @p value 의 성분이 모두 @p range 안인지입니다. 범위로 읽지 않는 형식이면 true 입니다. */
            static bool isValueWithinRange( const PropertyInfo& prop, const ReflectBuiltinIndex builtinIndex, const ValueAddress value, const PropertyAllowedRange& range )
            {
                RangeComponents arrComponent{};
                const uint8     count = prop.readRangeComponents( builtinIndex, value.get(), arrComponent );
                for ( uint8 index = 0; index < count; ++index )
                {
                    if ( range.contains( arrComponent[index] ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief `MaxCount` 를 적은 칸의 길이가 그 상한 안인지입니다. 적지 않은 칸은 true 입니다.
             * @details 길이 읽기는 `PropertyInfo::readMaxCountLength` 하나다(레이아웃 스키마의 길이와 같은 수). 셀 수 없는 칸에 적은 상한은 등록이 멈추므로 여기까지 오지 않는다.
             *          넘는 값은 잘라 받지 않고 읽기를 거절한다.
             */
            static bool isLengthWithinMaxCount( const PropertyInfo& prop, const TypeRegistry& registry, const void* pValue, size_t& outLength )
            {
                outLength = 0;
                if ( prop._metadata->_maxCount == 0 )
                    return true;
                const ReflectBuiltinIndex builtinIndex = prop._bIsContainer == SW_TRUE ? ReflectBuiltinIndex::kNone : prop.resolveValueTypes( registry )._builtinIndex;
                if ( prop.readMaxCountLength( builtinIndex, pValue, outLength ) == false )
                    return true;
                return outLength <= prop._metadata->_maxCount;
            }

            /**
             * @brief 칸 @p prop 의 길이 상한과 선언한 범위를 봅니다. 범위 검사의 걷기는 이 함수와 `validateTypeRanges` 하나다.
             * @details @p kCollect 가 false 면 글을 만들지 않고 첫 위반에서 false 를 돌려준다(읽기마다 도는 빠른 길). true 면 경로가 붙은 글을 @p pOutListError 에 모으고 끝까지 본다.
             *          시퀀스 원소만 본다. 맵과 중첩 컨테이너는 원소 경로를 하나로 정할 수 없어 보지 않는다. 필드 경계는 원소가 아니라 이 프로퍼티를 가진 객체에서 읽는다(인스펙터와 같다).
             *          범위는 저장 목적과 관계없이 모든 칸을 본다 — 중첩 타입 판정(`findNestedObjectType`)에 내장 핸들러 표만 쓰므로 저작 목적의 기본 문맥을 쓴다.
             */
            template <bool kCollect>
            static bool validatePropertyRange( const PropertyInfo& prop, const void* pInstance, [[maybe_unused]] const string& prefix, vector<string>* pOutListError, const vector<RestoredPropertyValue>* pListRestored )
            {
                const bool bSkipProperty = prop._bIsBitField == SW_TRUE || prop.hasValueAccessor();
                if ( bSkipProperty )
                    return true;
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                const void* const       pValue  = prop.getRawPointer( pInstance );
                // 소프트 읽기가 읽기 전 값으로 되돌린 칸은 파일 값이 아니다 — orphan 이 이미 알렸다.
                if ( pListRestored != nullptr && VectorUtil::contains( *pListRestored, RestoredPropertyValue{ pValue, &prop } ) )
                    return true;
                string path;
                if constexpr ( kCollect )
                {
                    StringBuilder<constant::buffer::kMax256> pathBuilder;
                    if ( prefix.empty() == false )
                        pathBuilder.appendFormat( "%#.", prefix );
                    pathBuilder.append( prop._name.c_str() );
                    path = pathBuilder.toString();
                }
                size_t length = 0;
                if ( isLengthWithinMaxCount( prop, context.getTypeRegistry(), pValue, length ) == false )
                {
                    if constexpr ( kCollect )
                    {
                        StringBuilder<constant::buffer::kMax256> textBuilder;
                        textBuilder.appendFormat( "%# has %# entries, more than MaxCount %#", path, length, prop._metadata->_maxCount );
                        pOutListError->push_back( textBuilder.toString() );
                    }
                    else
                    {
                        return false;
                    }
                }
                if ( prop._bIsContainer == SW_TRUE )
                {
                    const ISequenceContainerWrapper* pSequence = prop.findFlatSequence();
                    if ( pSequence == nullptr )
                        return true;
                    const TypeInfo* pElement     = ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context );
                    const bool      bNumberRange = pElement == nullptr && prop._metadata->hasAllowedRange();
                    if ( pElement == nullptr && bNumberRange == false )
                        return true;
                    const PropertyAllowedRange range          = bNumberRange ? prop.computeAllowedRange( pInstance ) : PropertyAllowedRange{};
                    const ReflectBuiltinIndex  elementBuiltin = prop.resolveElementTypes( context.getTypeRegistry() )._builtinIndex; // 칸마다 한 번
                    const size_t               elementCount   = pSequence->getSize( pValue );
                    for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                    {
                        string elementPath;
                        if constexpr ( kCollect )
                        {
                            StringBuilder<constant::buffer::kMax256> elementPathBuilder;
                            elementPathBuilder.appendFormat( "%#[%#]", path, elementIndex );
                            elementPath = elementPathBuilder.toString();
                        }
                        // 구조체 원소의 값 주소는 그 원소 타입의 객체 주소다.
                        const void* const pElementValue = pSequence->getElementConst( pValue, elementIndex );
                        const bool        bWithin       = pElement != nullptr ? validateTypeRanges<kCollect>( *pElement, pElementValue, elementPath, pOutListError, pListRestored )
                                                                              : validateValueRange<kCollect>( elementPath, prop, elementBuiltin, ValueAddress{ pElementValue }, range, pOutListError );
                        if ( bWithin == false )
                            return false;
                    }
                    return true;
                }
                // 범위로 읽는 칸은 범위를 선언했을 때만 본다. 그 밖의 칸만 중첩 구조체인지 찾는다(숫자 칸마다 타입 조회를 하지 않는다).
                const ReflectBuiltinIndex builtinIndex = prop.resolveValueTypes( context.getTypeRegistry() )._builtinIndex;
                if ( prop.getRangeComponentCount( builtinIndex ) != 0 )
                {
                    if ( prop._metadata->hasAllowedRange() == false )
                        return true;
                    return validateValueRange<kCollect>( path, prop, builtinIndex, ValueAddress{ pValue }, prop.computeAllowedRange( pInstance ), pOutListError );
                }
                const TypeInfo* pNested = ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                return pNested == nullptr || validateTypeRanges<kCollect>( *pNested, pValue, path, pOutListError, pListRestored );
            }

            /** @brief 형식 @p typeInfo 의 칸마다 `validatePropertyRange` 합니다. */
            template <bool kCollect>
            static bool validateTypeRanges( const TypeInfo& typeInfo, const void* pInstance, const string& prefix, vector<string>* pOutListError, const vector<RestoredPropertyValue>* pListRestored )
            {
                for ( const PropertyInfo& prop : typeInfo.getProperties() )
                {
                    if ( validatePropertyRange<kCollect>( prop, pInstance, prefix, pOutListError, pListRestored ) == false )
                        return false;
                }
                return true;
            }

            /** @brief 값 하나를 범위와 견줍니다. 모으는 길은 위반 글을 더하고 true, 빠른 길은 위반이면 false 입니다. */
            template <bool kCollect>
            static bool validateValueRange( [[maybe_unused]] const string& path, const PropertyInfo& prop, const ReflectBuiltinIndex builtinIndex, const ValueAddress value, const PropertyAllowedRange& range,
                                            [[maybe_unused]] vector<string>* pOutListError )
            {
                if constexpr ( kCollect )
                {
                    appendRangeError( path, prop, builtinIndex, value, range, *pOutListError );
                    return true;
                }
                else
                {
                    return isValueWithinRange( prop, builtinIndex, value, range );
                }
            }

            /** @brief 읽기 검사(`REFLECT( ReadValidate )`)의 결과입니다. 로그로 낼지(`report`) 말지(`hasError`)는 부르는 쪽이 정한다. */
            static ValidationContext validateRead( const TypeInfo& typeInfo, const ObjectAddress instance )
            {
                return ReflectionValidation::validateRead( typeInfo, instance.get(), engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
            }

            /**
             * @brief 위와 같되 소프트 읽기가 읽기 전 값으로 되돌린 칸(@p listRestored — 어느 깊이든)은 보지 않습니다. 세 형식(JSON · XML · 바이너리)의 소프트 읽기 끝이 모두 이것을 지난다.
             * @details 되돌린 칸은 파일 값이 아니라 읽기 전 값이고(바탕 층 형식의 새 객체면 0 — 범위 밖), 그 칸의 잘못은 orphan 이 이미 알렸다.
             *          보면 모르는 키 · 읽지 못한 값 하나가 범위 밖 오류 묶음으로 덧나 알려진다. 목록은 `ObjectReadSession::getRestoredValues` 가 준다.
             */
            static bool isWithinDeclaredRanges( const TypeInfo& typeInfo, ObjectAddress instance, const vector<RestoredPropertyValue>& listRestored )
            {
                // 글을 만들지 않는 빠른 길. 되돌린 칸이 있으면 그 칸을 빼야 해 처음부터 모은다.
                if ( listRestored.empty() && PropertyConstraints::isEveryValueWithinDeclaredRange( typeInfo, instance ) )
                    return true;
                vector<string> listRangeError;
                PropertyConstraints::collectRangeErrors( typeInfo, instance, string(), listRangeError, &listRestored );
                for ( const string& rangeError : listRangeError )
                {
                    SW_LOG_ERROR_ID( "Serialization.ValueOutOfRange", "%#: %# - the read fails", typeInfo._fullyQualifiedName.c_str(), rangeError.c_str() );
                }
                return listRangeError.empty();
            }
        };
    } // namespace

    bool PropertyConstraints::isNameValueType( const hashed_string& typeName )
    {
        // 이름 · 경로 형식은 빈 글이 "없음" 이다. `string` 은 넣지 않는다 — 글 칸은 빈 값이 뜻 있는 값일 수 있다(명령 표의 "단축키 없음" 같은 고정 열).
        // 다른 데이터를 가리키는 이름은 hashed_string 으로 둔다(리플렉션 파서가 기본값을(`PROPERTY( Required )` · `DefaultName`), 이 판정이 빈 값을 막는다).
        // 형식 이름은 파서가 정규화해 싣는다(`AssetRef<T>` 는 "AssetRef", `sw::` 없음) — 철자를 다듬지 않고 정규 이름(인턴된 이름)끼리 견준다.
        static const hashed_string kArrNameType[] = { hashed_string( hashed_string::PredefinedNameType::NameType_hashed_string ), hashed_string( hashed_string::PredefinedNameType::NameType_TagID ),
                                                      hashed_string( "FlagName" ),
                                                      hashed_string( "AttributeName" ),
                                                      hashed_string( AssetTagName::kTypeName ),
                                                      hashed_string( DataPath::kTypeName ),
                                                      hashed_string( "AssetID" ),
                                                      hashed_string( CatalogKeyBase::kTypeName ),
                                                      hashed_string( AssetRefBase::kTypeName ) };
        return VectorUtil::contains( kArrNameType, typeName );
    }

    string PropertyConstraints::makeKeyText( const hashed_string& typeName, const string_view text )
    {
        if ( isNameValueType( typeName ) == false )
            return string( text );
        return hashed_string( text ).empty() ? string{} : StringUtil::toLower( text );
    }

    void PropertyConstraints::collectRepeatedKey( const hashed_string& typeName, const string_view text, const string_view path, unordered_set<string>& inoutUniqueKey,
                                                  vector<string>& outListRepeated )
    {
        const string key = makeKeyText( typeName, text );
        if ( key.empty() || inoutUniqueKey.insert( key ).second )
            return;
        StringBuilder<constant::buffer::kMax256> repeated;
        repeated.appendFormat( "%#=\"%#\"", path, text );
        outListRepeated.push_back( repeated.toString() );
    }

    bool PropertyConstraints::isRequiredValueMissing( const PropertyInfo& prop, const bool bWritten, const string_view* pWrittenText )
    {
        if ( prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false )
            return false;
        if ( bWritten == false )
            return true;
        const bool bNotSingleText = pWrittenText == nullptr || prop._bIsContainer != SW_FALSE;
        if ( bNotSingleText || isNameValueType( prop._typeName ) == false )
            return false;
        // 이름 형식은 "None" 도 빈 이름이다(FName 의 None — 읽으면 빈 이름이 된다). 글만 보면 적힌 것으로 보여 데이터의 빈 필수 칸을 놓친다.
        return pWrittenText->empty() || hashed_string( *pWrittenText ).empty();
    }

    bool PropertyConstraints::isDeclaredNonEmptyButEmpty( const PropertyInfo& prop, const ObjectAddress instance )
    {
        if ( prop._metadata->hasFlag( PropertyMetadataFlag::NonEmpty ) == false )
            return false;
        const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
        return pSequence != nullptr && pSequence->getSize( prop.getRawPointer( instance.get() ) ) == 0;
    }

    bool PropertyConstraints::isRequiredEnumTable( const PropertyInfo& prop )
    {
        const bool bNoContainer = prop._bIsContainer == SW_FALSE || prop._container._pWrapper == nullptr;
        if ( prop._metadata->hasFlag( PropertyMetadataFlag::Required ) == false || bNoContainer )
            return false;
        const IMapContainerWrapper* const pMap = prop._container._pWrapper->asMap();
        return pMap != nullptr && pMap->isFixedSize(); // 고정 크기 맵은 `EnumArrayWrapper` 하나다
    }

    void PropertyConstraints::collectMissingEnumKeys( const PropertyInfo& prop, const vector<string_view>& listWrittenKey, const string& path, vector<string>& outListPath )
    {
        if ( isRequiredEnumTable( prop ) == false )
            return;
        const EnumInfo* const pEnum = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findEnum( prop._container._keyTypeName );
        if ( pEnum == nullptr )
            return; // 열거형을 모르면 키를 읽지도 못한다 — 읽기가 orphan 으로 알렸다
        for ( const EnumInfo::EnumeratorInfo& enumerator : pEnum->_listEnumerator )
        {
            if ( VectorUtil::contains( listWrittenKey, enumerator._name.view() ) )
                continue;
            StringBuilder<constant::buffer::kMax256> pathBuilder;
            pathBuilder.appendFormat( "%#[%#]", path, enumerator._name.c_str() );
            outListPath.push_back( pathBuilder.toString() );
        }
    }

    const TypeInfo* PropertyConstraints::findWrittenType( string_view typeName )
    {
        // 인턴되지 않은 이름은 등록된 형식이 아니다 — 원문 글로 새 이름을 만들지 않는다.
        const hashed_string type = typeName.empty() ? hashed_string{} : hashed_string::findInterned( typeName );
        return type.empty() ? nullptr : engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( type );
    }

    void PropertyConstraints::collectRangeErrors( const TypeInfo& typeInfo, const ObjectAddress instance, const string& prefix, vector<string>& outListError,
                                                  const vector<RestoredPropertyValue>* pListRestored )
    {
        (void)PropertyConstraintsInternal::validateTypeRanges<true>( typeInfo, instance.get(), prefix, &outListError, pListRestored );
    }

    void PropertyConstraints::collectPropertyRangeErrors( const PropertyInfo& prop, const ObjectAddress instance, const string& prefix, vector<string>& outListError,
                                                          const vector<RestoredPropertyValue>* pListRestored )
    {
        (void)PropertyConstraintsInternal::validatePropertyRange<true>( prop, instance.get(), prefix, &outListError, pListRestored );
    }

    bool PropertyConstraints::isEveryValueWithinDeclaredRange( const TypeInfo& typeInfo, const ObjectAddress instance )
    {
        return PropertyConstraintsInternal::validateTypeRanges<false>( typeInfo, instance.get(), string(), nullptr, nullptr );
    }

    bool PropertyConstraints::isReadAccepted( const TypeInfo& typeInfo, const ObjectAddress instance, const vector<RestoredPropertyValue>& listRestored )
    {
        return PropertyConstraintsInternal::isWithinDeclaredRanges( typeInfo, instance, listRestored ) && PropertyConstraintsInternal::validateRead( typeInfo, instance ).report();
    }

    bool PropertyConstraints::isEveryReadValueAccepted( const TypeInfo& typeInfo, const ObjectAddress instance )
    {
        return isEveryValueWithinDeclaredRange( typeInfo, instance ) && PropertyConstraintsInternal::validateRead( typeInfo, instance ).hasError() == false;
    }

    bool PropertyConstraints::isWithinDeclaredRanges( const TypeInfo& typeInfo, const ObjectAddress instance )
    {
        return PropertyConstraintsInternal::isWithinDeclaredRanges( typeInfo, instance, vector<RestoredPropertyValue>{} );
    }
} // namespace sw
