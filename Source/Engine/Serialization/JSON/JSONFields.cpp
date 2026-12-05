#include "pch.h"

#include "Engine/Serialization/JSON/JSONFields.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/formatString.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SecretText.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    namespace
    {
        struct JSONFieldsInternal
        {
            /** @brief 벡터 객체 꼴(VRM 0.x `{"x":0,"y":1,"z":0}`)의 축 이름입니다. 글 처리기가 받는 칸 차례와 같다. */
            static constexpr string_view kArrAxisName[] = { "x", "y", "z", "w" };
            /** @brief 비밀을 품었는지 볼 때 들어가는 구조체 깊이의 상한입니다. 컨테이너로 자기를 품는 형식에서 끝없이 돌지 않게 한다. */
            static constexpr int32 kMaxSecretScanDepth = 16;

            /**
             * @brief 숫자 배열 `[1,2,3]` 이나 축 객체 `{"x":1,"y":2,"z":3}` 를 글 처리기가 있는 칸(`float3` · `float4` · `quaternion`)에 `1,2,3` 글로 읽습니다.
             * @details 직렬화기는 이 칸을 글로 쓰지만 바깥 형식(glTF · VRM 1.0 은 배열, VRM 0.x 는 축 객체)과 손으로 쓴 문서는 숫자로 적는다. 칸 수는 글 처리기가 본다.
             *          축 객체는 `x` 부터 빠짐없이 적어야 한다. 모르는 키가 있거나 축이 비면 그 자리의 축을 찾지 못해 실패한다.
             * @return 글 처리기가 없거나, 숫자가 아닌 원소가 있거나, 칸 수가 맞지 않으면 false 입니다.
             */
            [[nodiscard]] static bool readNumbers( const JSONValue& field, const PropertyInfo& prop, void* pInstance, const SerializeContext& context )
            {
                const SerializeContext::TextReadFn* pTextReader = ValueSerializer::findValueCodecs( prop._typeName, prop.findValueBinding(), context ).findTextReader( context );
                const size_t                        count       = field.size();
                if ( pTextReader == nullptr || ( field.isObject() && count > std::size( kArrAxisName ) ) )
                    return false;
                StringBuilder<constant::buffer::kMax512> textBuilder;
                for ( size_t index = 0; index < count; ++index )
                {
                    const JSONValue element = field.isArray() ? field.at( index ) : field.get( kArrAxisName[index] );
                    if ( element.isNumber() == false )
                        return false;
                    if ( index > 0 )
                        textBuilder.append( ',' );
                    textBuilder.append( element.describe() );
                }
                return ( *pTextReader )( prop.getRawPointer( pInstance ), textBuilder.view() );
            }

            /** @brief @p typeName 이 비밀 형식(`SecretText` · `SecretBytes` · `Secret32`)이거나 그것을 칸으로 품은 구조체면 true 입니다. */
            [[nodiscard]] static bool hasSecret( const hashed_string& typeName, const SerializeContext& context, const int32 depth )
            {
                if ( typeName == SecretText::StaticType()->_name || typeName == SecretBytes::StaticType()->_name || typeName == Secret32::StaticType()->_name )
                    return true;
                const TypeInfo* const pNested = depth < kMaxSecretScanDepth ? ValueSerializer::findNestedObjectType( typeName, nullptr, context ) : nullptr;
                return pNested != nullptr && VectorUtil::containsIf( pNested->getPropertiesWithBase(), [&context, depth]( const PropertyInfo& nestedProp )
                { return hasSecret( nestedProp, context, depth + 1 ); } );
            }

            /** @brief @p prop 의 값 · 원소 · 키 어느 깊이에든 비밀 형식이 있으면 true 입니다. */
            [[nodiscard]] static bool hasSecret( const PropertyInfo& prop, const SerializeContext& context, const int32 depth )
            {
                if ( prop._bIsContainer == SW_FALSE )
                    return hasSecret( prop._typeName, context, depth );
                if ( hasSecret( prop._elementTypeName, context, depth ) || hasSecret( prop._keyTypeName, context, depth ) )
                    return true;
                for ( const NestedContainerInfo* pLevel = prop._nestedContainer; pLevel != nullptr; pLevel = pLevel->_elementNested )
                {
                    if ( hasSecret( pLevel->_elementTypeName, context, depth ) || hasSecret( pLevel->_keyTypeName, context, depth ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 바깥 문서 값 @p field 의 JSON 형식이 칸 @p prop 의 형식(글 · 불리언 · 정수 · 실수)과 맞는지 봅니다. 내장 스칼라가 아닌 칸(열거 · 구조체 · 벡터 · 시간 · 컨테이너)은 늘 true 이고 그 읽기가 본다.
             * @details 글 처리기는 숫자 · 객체를 덤프한 글도, 수 처리기는 숫자 글도 받는다. 그대로 두면 서명한 클레임의 `iss` 자리에 숫자가 와도 읽힌다.
             *          `PROPERTY( LooseNumber )` 칸만 글 칸이 정수를, 수 칸이 글을 받는다(그 글은 수 처리기가 읽는다). 설정 파일 읽기는 이 검사를 거치지 않는다.
             */
            [[nodiscard]] static bool hasExternalShape( const JSONValue& field, const PropertyInfo& prop )
            {
                const ISequenceContainerWrapper* const pOptional = PropertySerializer::findOptional( prop );
                if ( pOptional != nullptr && field.isNull() )
                    return true; // null 은 빈 optional 이다
                if ( prop._bIsBitField == SW_TRUE )
                    return field.isBool();
                if ( prop._bIsContainer == SW_TRUE && pOptional == nullptr )
                    return true;
                const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findBuiltinIndex( pOptional != nullptr ? prop._elementTypeName : prop._typeName );
                const bool                bLoose       = prop._metadata->_bLooseNumber == SW_TRUE;
                switch ( ReflectBuiltinInfo::getBuiltinClass( builtinIndex ) )
                {
                    case ReflectBuiltinClass::Bool:
                    {
                        return field.isBool();
                    }
                    case ReflectBuiltinClass::Text:
                    {
                        return field.isString() || ( bLoose && field.isInteger() );
                    }
                    case ReflectBuiltinClass::Number:
                    {
                        const bool bNumber = ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) ? field.isInteger() : field.isNumber();
                        return bNumber || ( bLoose && field.isString() );
                    }
                    case ReflectBuiltinClass::None:
                    case ReflectBuiltinClass::Other:
                    {
                        return true;
                    }
                }
                return true;
            }
        };
    } // namespace

    bool JSONFields::readProperties( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                     std::initializer_list<string_view> listHandRead )
    {
        SW_ASSERT( pDefaults != nullptr && "JSONFields::readProperties: the defaults instance is missing - use overlayProperties to keep unwritten fields" );
        return readKeys( object, pInstance, pDefaults, typeInfo, sourceName, listHandRead );
    }

    bool JSONFields::overlayProperties( const JSONValue& object, void* pInstance, const TypeInfo& typeInfo, string_view sourceName, std::initializer_list<string_view> listHandRead )
    {
        return readKeys( object, pInstance, nullptr, typeInfo, sourceName, listHandRead );
    }

    bool JSONFields::readKeys( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                               std::initializer_list<string_view> listHandRead, vector<string>* pOutListIgnoredKey )
    {
        if ( object.isObject() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ExpectedObject", "%#: must be a JSON object (%#)", sourceName, typeInfo._name.c_str() );
            return false;
        }
        const SerializeContext& context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const auto&             listProperty = typeInfo.getPropertiesWithBase();
        // 칸마다의 키 이름은 한 번만 만든다.
        vector<string> listKeyName;
        listKeyName.reserve( listProperty.size() );
        for ( const PropertyInfo& prop : listProperty )
        {
            listKeyName.push_back( XMLFields::getAttributeName( prop ) );
        }

        // 1) 적힌 키마다 칸을 찾아 읽는다. 모르는 이름은 오타다 — 조용히 넘기면 그 칸은 기본값으로 남는다.
        bool          bOk = true;
        vector<uint8> listWritten( listProperty.size(), uint8{ 0 } );
        for ( const string& key : object.getMemberNames() )
        {
            if ( VectorUtil::containsIf( listHandRead, [&object, &key]( string_view handRead )
            { return object.matchesKey( key, handRead ); } ) )
                continue;
            size_t propIndex = 0;
            while ( propIndex < listKeyName.size() && object.matchesKey( key, listKeyName[propIndex] ) == false )
            {
                ++propIndex;
            }
            if ( propIndex >= listProperty.size() && pOutListIgnoredKey != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "%#.%#", sourceName, key );
                pOutListIgnoredKey->push_back( string( ignoredBuilder.view() ) );
                continue;
            }
            if ( propIndex >= listProperty.size() )
            {
                SW_LOG_ERROR_ID( "JSONFields.UnknownField", "%#: '%#' is not a field of %#", sourceName, key, typeInfo._name.c_str() );
                bOk = false;
                continue;
            }
            const PropertyInfo& prop  = listProperty[propIndex];
            const JSONValue     field = object.get( key );
            listWritten[propIndex]    = 1;
            // 비밀 칸은 DOM 의 글을 지우는 형식으로 바로 옮긴다. 글 처리기는 가린 글만 알아 읽기가 늘 실패하고, 오류 글에 값을 실으면 로그에 비밀이 남는다.
            if ( prop._typeName == SecretText::StaticType()->_name )
            {
                if ( object.readSecret( key, *static_cast<SecretText*>( prop.getRawPointer( pInstance ) ) ) == false )
                {
                    SW_LOG_ERROR_ID( "JSONFields.SecretUnreadable", "%#: '%#' must be non-empty text", sourceName, key );
                    bOk = false;
                }
                continue;
            }
            // 구조체 칸은 같은 규칙(키 이름 · 기본값 읽기와 덮어쓰기의 구별)으로 들어간다.
            const TypeInfo* const pNested = prop._bIsContainer == SW_TRUE ? nullptr : ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
            if ( pNested != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%#.%#", sourceName, key );
                const void* const pNestedDefaults = pDefaults != nullptr ? prop.getRawPointer( pDefaults ) : nullptr;
                bOk                               = readKeys( field, prop.getRawPointer( pInstance ), pNestedDefaults, *pNested, textBuilder.view(), {}, pOutListIgnoredKey ) && bOk;
                continue;
            }
            // 위 둘 밖의 비밀(컨테이너 원소 · 키, `SecretBytes` · `Secret32` 칸)은 글 처리기가 늘 읽기에 실패한다. 아래 오류 글이 값을 싣지 않게 꼴째 거절한다.
            if ( JSONFieldsInternal::hasSecret( prop, context, 0 ) )
            {
                SW_LOG_ERROR_ID( "JSONFields.SecretShapeUnsupported", "%#: '%#' holds a secret inside %# - only a direct SecretText field is read from JSON", sourceName, key,
                                 prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            // 바깥 문서(스토어 응답 · 키 파일)의 값은 오류 글에 싣지 않는다. 칸이 틀린 꼴로 와도 그 안에 영수증 · 토큰이 들 수 있다. 키와 형식만으로 고칠 곳은 안다.
            const bool bExternal = pOutListIgnoredKey != nullptr;
            if ( bExternal && JSONFieldsInternal::hasExternalShape( field, prop ) == false )
            {
                SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' cannot be read as %#", sourceName, key, prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            // 고정 배열의 길이가 다르면 남는 칸이 조용히 옛 값으로 남는다. 저작 파일에서는 오류다(일반 읽기는 판이 달라진 데이터를 위해 받는다).
            const ISequenceContainerWrapper* const pSequence    = prop._bIsContainer == SW_TRUE && prop._containerWrapper != nullptr ? prop._containerWrapper->asSequence() : nullptr;
            const bool                             bWrongLength = pSequence != nullptr && pSequence->isFixedSize() && field.size() != pSequence->getSize( prop.getRawPointer( pInstance ) );
            // 구조체 원소의 vector · deque 는 원소마다 이 함수로 들어간다. 직렬화기의 객체 읽기에 넘기면 바깥 문서의 새 키가 오류가 되고, 빠진 필수 키 오류 글에 원소 번호 · 키 이름이 없다.
            const bool            bVariableLength = pSequence != nullptr && pSequence->allowsInPlaceElementWrite() && pSequence->isFixedSize() == false && pSequence->isOptional() == false;
            const TypeInfo* const pElementType    = bVariableLength && ( prop._nestedContainer == nullptr || prop._nestedContainer->_elementNested == nullptr ) ? ValueSerializer::findNestedObjectType( prop._elementTypeName, prop.findElementBinding(), context ) : nullptr;
            if ( pElementType != nullptr )
            {
                // 원소의 오류는 안에서 원소 번호와 함께 남는다.
                bool bElementsRead = field.isArray();
                if ( bElementsRead == false )
                    SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' must be an array of %# objects", sourceName, key, pElementType->_name.c_str() );
                void* const pContainer = prop.getRawPointer( pInstance );
                pSequence->clear( pContainer );
                for ( size_t index = 0; field.isArray() && index < field.size(); ++index )
                {
                    pSequence->addElementDefault( pContainer );
                    StringBuilder<constant::buffer::kMax256> elementName;
                    elementName.appendFormat( "%#.%#[%#]", sourceName, key, index );
                    bElementsRead = readKeys( field.at( index ), pSequence->getElement( pContainer, index ), nullptr, *pElementType, elementName.view(), {}, pOutListIgnoredKey ) && bElementsRead;
                }
                if ( bElementsRead == false )
                {
                    bOk = false;
                    continue;
                }
            }
            // 숫자 꼴(배열 · 축 객체)로 못 읽으면 직렬화기에 넘긴다. 객체 값을 따로 읽는 처리기 형식이 있을 수 있다.
            const bool bNumbers = pElementType == nullptr && prop._bIsContainer == SW_FALSE && ( field.isArray() || field.isObject() ) && JSONFieldsInternal::readNumbers( field, prop, pInstance, context );
            const bool bRead    = pElementType != nullptr || bNumbers || JSONSerializer::readField( field, prop, pInstance, context ) == FieldReadResult::Read;
            if ( bWrongLength || bRead == false )
            {
                if ( bExternal )
                    SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' cannot be read as %#", sourceName, key, prop._typeName.c_str() );
                else
                    SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' = %# cannot be read as %#", sourceName, key, field.describe(), prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            // 범위는 자르지 않고 알린다. 적지 않은 칸은 코드의 초기값이라 파일의 실수가 아니어서 적힌 칸만 본다.
            vector<string> listRangeError;
            PropertyConstraints::collectPropertyRangeErrors( prop, ObjectAddress{ pInstance }, string(), listRangeError );
            for ( const string& rangeError : listRangeError )
            {
                if ( bExternal )
                    SW_LOG_ERROR_ID( "JSONFields.ValueOutOfRange", "%#: '%#' is outside its declared range", sourceName, key );
                else
                    SW_LOG_ERROR_ID( "JSONFields.ValueOutOfRange", "%#: %#", sourceName, rangeError.c_str() );
                bOk = false;
            }
        }

        // 2) 적지 않은 칸은 형식의 기본값으로 되돌린다(`XMLFields::readProperties` 와 같은 규칙). 손 읽기 키는 부르는 쪽 몫이다.
        for ( size_t propIndex = 0; pDefaults != nullptr && propIndex < listProperty.size(); ++propIndex )
        {
            const string& keyName   = listKeyName[propIndex];
            const bool    bHandRead = VectorUtil::containsIf( listHandRead, [&keyName]( string_view handRead )
               { return hashed_string::matchesWrittenName( keyName, handRead ); } );
            if ( listWritten[propIndex] != 0 || bHandRead )
                continue;
            if ( PropertySerializer::restorePropertyValue( listProperty[propIndex], ObjectAddress{ pDefaults }, MutableObjectAddress{ pInstance }, context ) == false )
            {
                SW_LOG_ERROR_ID( "JSONFields.DefaultUnrestored", "%#: '%#' could not return to its default (%#)", sourceName, keyName, typeInfo._name.c_str() );
                bOk = false;
            }
        }

        // 3) 필수 칸이 빠졌는지 본다. 초기값은 형식일 뿐이라 대신 쓰지 않는다.
        const RequiredScope scope = PropertyConstraints::findRequiredScope( listProperty, [&object, &listKeyName]( const size_t propIndex )
        {
            const JSONValue field = object.get( listKeyName[propIndex].c_str() );
            return field.isValid() && field.isString() ? field.asString() : string{};
        } );
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            // 판정은 XML · JSON 직렬화기와 한 함수다 — 빠졌거나, 이름 · 경로 형식인데 빈 글이다.
            // 비밀 칸의 글은 판정에 쓰이지 않는다(빈 비밀은 위에서 거절했다). 지우지 않는 `string` 사본을 만들지 않는다.
            const JSONValue   field     = object.get( listKeyName[propIndex].c_str() );
            const bool        bText     = field.isValid() && field.isString() && listProperty[propIndex]._typeName != SecretText::StaticType()->_name;
            const string      fieldText = bText ? field.asString() : string{};
            const string_view textView( fieldText );
            if ( PropertyConstraints::isRequiredValueMissing( listProperty[propIndex], field.isValid(), bText ? &textView : nullptr, scope ) == false )
                continue;
            SW_LOG_ERROR_ID( "JSONFields.RequiredFieldMissing", "%#: needs '%#' (%#)", sourceName, listKeyName[propIndex], typeInfo._name.c_str() );
            bOk = false;
        }
        return bOk;
    }

    bool JSONFields::hasOnlyKnownKeys( const JSONValue& object, std::initializer_list<string_view> listKnownKey, string_view sourceName )
    {
        if ( object.isObject() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ExpectedObject", "%#: must be a JSON object", sourceName );
            return false;
        }
        bool bKnown = true;
        for ( const string& key : object.getMemberNames() )
        {
            if ( VectorUtil::containsIf( listKnownKey, [&object, &key]( string_view known )
            { return object.matchesKey( key, known ); } ) )
                continue;
            SW_LOG_ERROR_ID( "JSONFields.UnknownKey", "%#: unknown key '%#'", sourceName, key );
            bKnown = false;
        }
        return bKnown;
    }
} // namespace sw
