#include "pch.h"

#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct JSONFieldsInternal
        {
            /** @brief 열린 이름 목록 @p extra 의 값 칸이 원문(`PROPERTY( RawJSON )`)이면 true 입니다. */
            [[nodiscard]] static bool hasRawValue( const PropertyInfo& extra, const SerializeContext& context )
            {
                const TypeInfo* const pElementType = ValueSerializer::findNestedObjectType( extra._container._elementTypeName, extra.findElementBinding(), context );
                return pElementType != nullptr && pElementType->getProperties().size() >= 2 && pElementType->getProperties()[1]._metadata->hasFlag( PropertyMetadataFlag::kRawJSON );
            }

            /** @brief 원소(맵은 값)가 리플렉션 구조체인 칸(vector · deque · optional · map)이면 그 형식입니다. 고정 배열 · set · 겹친 컨테이너 · 구조체가 아닌 원소는 nullptr 이고 직렬화기가 읽는다. */
            [[nodiscard]] static const TypeInfo* findStructElementType( const PropertyInfo& prop, const SerializeContext& context )
            {
                if ( prop.hasContainerWrapper() == false || prop._container._pElementNested != nullptr )
                    return nullptr;
                const ISequenceContainerWrapper* const pSequence     = prop.findFlatSequence();
                const bool                             bVariableSize = pSequence != nullptr && pSequence->allowsInPlaceElementWrite() && pSequence->isFixedSize() == false;
                if ( bVariableSize == false && prop._container._pWrapper->asMap() == nullptr )
                    return nullptr;
                return ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context );
            }

            /** @brief 벡터 객체 꼴(VRM 0.x `{"x":0,"y":1,"z":0}`)의 축 이름입니다. 글 처리기가 받는 칸 차례와 같다. */
            static constexpr string_view kArrAxisName[] = { "x", "y", "z", "w" };

            /**
             * @brief 숫자 배열 `[1,2,3]` 이나 축 객체 `{"x":1,"y":2,"z":3}` 를 글 처리기가 있는 칸(`float3` · `float4` · `quaternion`)에 `1,2,3` 글로 읽습니다.
             * @details 직렬화기는 이 칸을 글로 쓰지만 바깥 형식(glTF · VRM 1.0 은 배열, VRM 0.x 는 축 객체)과 손으로 쓴 문서는 숫자로 적는다. 칸 수는 글 처리기가 본다.
             *          축 객체는 `x` 부터 빠짐없이 적어야 한다. 모르는 키가 있거나 축이 비면 그 자리의 축을 찾지 못해 실패한다.
             * @return 글 처리기가 없거나, 숫자가 아닌 원소가 있거나, 칸 수가 맞지 않으면 false 입니다.
             */
            [[nodiscard]] static bool readNumbers( const JSONValue& field, const PropertyInfo& prop, void* pInstance, const SerializeContext& context )
            {
                const SerializeContext::TextReadFunction* pTextReader  = ValueSerializer::findValueCodecs( prop._typeName, prop.findValueBinding(), context ).findTextReader( context );
                const size_t                              count        = field.size();
                const bool                                bTooManyAxes = field.isObject() && count > std::size( kArrAxisName );
                if ( pTextReader == nullptr || bTooManyAxes )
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

            /**
             * @brief 바깥 문서 값 @p field 의 JSON 형식이 칸 @p prop 의 형식(글 · 불리언 · 정수 · 실수)과 맞는지 봅니다. 내장 스칼라가 아닌 칸(열거 · 구조체 · 벡터 · 시간 · 컨테이너)은 늘 true 이고 그 읽기가 본다.
             * @details 글 처리기는 숫자 · 객체를 덤프한 글도, 수 처리기는 숫자 글도 받는다. 그대로 두면 서명한 클레임의 `iss` 자리에 숫자가 와도 읽힌다.
             *          `PROPERTY( LooseNumber )` 칸만 글 칸이 정수를, 수 칸이 글을 받는다(그 글은 수 처리기가 읽는다). 설정 파일 읽기는 이 검사를 거치지 않는다.
             */
            [[nodiscard]] static bool matchesExternalShape( const JSONValue& field, const PropertyInfo& prop, const SerializeContext& context )
            {
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::kRawJSON ) )
                    return true; // 원문 칸은 어떤 값이든 받는다
                const ISequenceContainerWrapper* const pOptional = PropertySerializer::findOptional( prop );
                if ( pOptional != nullptr && field.isNull() )
                    return true; // null 은 빈 optional 이다
                if ( prop._bIsBitField == SW_TRUE )
                    return field.isBool();
                if ( prop._bIsContainer == SW_TRUE && pOptional == nullptr )
                    return true;
                const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findBuiltinIndex( pOptional != nullptr ? prop._container._elementTypeName : prop._typeName, context.getTypeRegistry() );
                const bool                bLoose       = prop._metadata->hasFlag( PropertyMetadataFlag::kLooseNumber );
                switch ( ReflectBuiltinInfo::getBuiltinKind( builtinIndex ) )
                {
                    case ReflectBuiltinKind::Bool:
                    {
                        return field.isBool();
                    }
                    case ReflectBuiltinKind::Text:
                    {
                        return field.isString() || ( bLoose && field.isInteger() );
                    }
                    case ReflectBuiltinKind::Number:
                    {
                        const bool bNumber = ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) ? field.isInteger() : field.isNumber();
                        return bNumber || ( bLoose && field.isString() );
                    }
                    default: // 그 밖의 갈래는 모양을 묻지 않는다(읽기가 판정한다)
                    {
                        return true;
                    }
                }
                return true;
            }

            /** @brief 열린 이름 목록 칸 @p prop 의 원소마다 제 이름의 키를 씁니다(`readKeys` 가 선언하지 않은 키를 받는 자리의 짝). 값 칸이 원문(`RawJSON`)이면 원문, 아니면 글입니다. */
            static void writeExtraKeys( const JSONValue& object, const PropertyInfo& prop, const void* pInstance, const SerializeContext& context )
            {
                const ISequenceContainerWrapper* const pSequence    = prop.findFlatSequence();
                const TypeInfo* const                  pElementType = pSequence != nullptr ? ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context ) : nullptr;
                if ( pElementType == nullptr || pElementType->getProperties().size() < 2 )
                    return;
                const PropertyListView listField    = pElementType->getProperties();
                const bool             bRaw         = listField[1]._metadata->hasFlag( PropertyMetadataFlag::kRawJSON );
                const void* const      pContainer   = prop.getRawPointer( pInstance );
                const size_t           elementCount = pSequence->getSize( pContainer );
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    const ObjectAddress element{ pSequence->getElementConst( pContainer, elementIndex ) };
                    const string        name = PropertySerializer::formatPropertyText( listField[0], element, context );
                    if ( bRaw == false )
                    {
                        object.set( name ).setString( PropertySerializer::formatPropertyText( listField[1], element, context ) );
                        continue;
                    }
                    // 원문 칸은 글 처리기를 거치지 않는다(읽기 `XMLFields::appendExtraAttribute` 와 같다).
                    const string& rawText = *static_cast<const string*>( listField[1].getRawPointer( element.get() ) );
                    if ( object.set( name ).assignRawText( rawText ) == false )
                        SW_LOG_ERROR_ID( "JSONFields.RawTextInvalid", "'%#' 의 원문이 JSON 이 아니라 null 로 썼다", name );
                }
            }

            /** @brief 구조체 @p elementType 의 vector · deque · optional 칸을 원소마다 `JSONFields::writeProperties` 로 씁니다(`readStructSequence` 의 짝). 빈 optional 은 키를 쓰지 않습니다. */
            static void writeStructSequence( const JSONValue& object, string_view keyName, const TypeInfo& elementType, const ISequenceContainerWrapper& sequence, const void* pContainer )
            {
                const size_t elementCount = sequence.getSize( pContainer );
                if ( sequence.isOptional() )
                {
                    if ( elementCount != 0 )
                        JSONFields::writeProperties( object.set( keyName ), sequence.getElementConst( pContainer, 0 ), nullptr, elementType );
                    return;
                }
                const JSONValue array = object.set( keyName );
                array.setArray();
                for ( size_t elementIndex = 0; elementIndex < elementCount; ++elementIndex )
                {
                    JSONFields::writeProperties( array.pushBack(), sequence.getElementConst( pContainer, elementIndex ), nullptr, elementType );
                }
            }

            /** @brief 구조체 @p valueType 을 값으로 가진 map 칸 @p prop 을 멤버마다 씁니다(`readStructMap` 의 짝). 멤버 이름은 키의 글입니다. */
            static void writeStructMap( const JSONValue& object, string_view keyName, const TypeInfo& valueType, const PropertyInfo& prop, const void* pContainer, const SerializeContext& context )
            {
                const hashed_string& keyTypeName = prop._container._keyTypeName;
                const JSONValue      members     = object.set( keyName );
                members.setObject();
                // 한 부모에 멤버를 더하면 앞서 받은 형제 핸들이 죽는다(`JSONValue` 머리말) — 멤버 하나를 다 채운 뒤 다음 것을 받는다.
                prop._container._pWrapper->asMap()->forEach( pContainer, [&]( const void* pKey, const void* pValue )
                {
                    const string memberName = ValueSerializer::formatValueText( ValueAddress{ pKey }, keyTypeName, context, prop._container.findBinding( keyTypeName ) );
                    JSONFields::writeProperties( members.set( memberName ), pValue, nullptr, valueType );
                } );
            }
        };
    } // namespace

    void JSONFields::writeProperties( const JSONValue& object, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        if ( object.isObject() == false )
            object.setObject();
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::kExtraAttributes ) )
            {
                JSONFieldsInternal::writeExtraKeys( object, prop, pInstance, context );
                continue;
            }
            const string keyName = XMLFields::getAttributeName( prop );
            // 비밀은 글로 남기지 않는다. 읽기는 `SecretText` 칸을 받지만 그 값은 바깥(키 파일 · 환경)에서 오고 우리가 쓰는 문서에 싣지 않는다.
            if ( SecretTypeUtil::isSecretType( prop._typeName ) || SecretTypeUtil::hasSecret( prop, context ) )
            {
                SW_LOG_ERROR_ID( "JSONFields.SecretNotWritten", "'%#' (%#) 는 비밀을 품은 칸이라 쓰지 않았다", keyName, typeInfo._name.c_str() );
                continue;
            }
            const bool bOmitDefault = pDefaults != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::kRequired ) == false &&
                                      PropertySerializer::isPropertyValueEqual( prop, ObjectAddress{ pInstance }, ObjectAddress{ pDefaults }, context );
            if ( bOmitDefault )
                continue;
            // 구조체 칸과 구조체를 담은 칸은 이 함수로 들어가 키 이름 규칙을 지킨다(`readKeys` 와 같은 갈래). 그 밖의 칸은 직렬화기가 값을 쓴다.
            const TypeInfo* const pNested = prop._bIsContainer == SW_TRUE ? nullptr : ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
            if ( pNested != nullptr )
            {
                const void* const pNestedDefaults = pDefaults != nullptr ? prop.getRawPointer( pDefaults ) : nullptr;
                writeProperties( object.set( keyName ), prop.getRawPointer( pInstance ), pNestedDefaults, *pNested );
                continue;
            }
            const TypeInfo* const pElementType = JSONFieldsInternal::findStructElementType( prop, context );
            if ( pElementType == nullptr )
            {
                JSONSerializer::writeField( object, keyName, prop, pInstance, context );
                continue;
            }
            const void* const                      pContainer = prop.getRawPointer( pInstance );
            const ISequenceContainerWrapper* const pSequence  = prop._container._pWrapper->asSequence();
            if ( pSequence != nullptr )
                JSONFieldsInternal::writeStructSequence( object, keyName, *pElementType, *pSequence, pContainer );
            else
                JSONFieldsInternal::writeStructMap( object, keyName, *pElementType, prop, pContainer, context );
        }
    }

    bool JSONFields::readProperties( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName )
    {
        SW_ASSERT( pDefaults != nullptr && "JSONFields::readProperties: the defaults instance is missing - use overlayProperties to keep unwritten fields" );
        return readKeys( object, pInstance, pDefaults, typeInfo, sourceName, {} );
    }

    bool JSONFields::overlayProperties( const JSONValue& object, void* pInstance, const TypeInfo& typeInfo, string_view sourceName, XMLFields::AcceptAttributeFunction pfnOtherSchema )
    {
        return readKeys( object, pInstance, nullptr, typeInfo, sourceName, {}, nullptr, pfnOtherSchema );
    }

    bool JSONFields::readTextKeys( string_view jsonText, string_view sourceName, void* pInstance, const TypeInfo& typeInfo, vector<string>* pOutListIgnoredKey )
    {
        JSONDocument document;
        return document.parse( jsonText, sourceName ) && readKeys( document.getRoot(), pInstance, nullptr, typeInfo, sourceName, {}, pOutListIgnoredKey );
    }

    bool JSONFields::readAssetKeys( const AssetID& assetID, void* pInstance, const TypeInfo& typeInfo )
    {
        JSONDocument document;
        return document.loadAsset( assetID ) && readKeys( document.getRoot(), pInstance, nullptr, typeInfo, assetID.view(), {} );
    }

    bool JSONFields::readListTextRows( string_view jsonText, string_view sourceName, const TypeInfo& rowType, void* pList, AppendRowFunction pfnAppendRow, vector<string>* pOutListIgnoredKey )
    {
        JSONDocument document;
        if ( document.parse( jsonText, sourceName ) == false )
            return false;
        const JSONValue root = document.getRoot();
        if ( root.isArray() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ExpectedArray", "%#: must be a JSON array of %# objects", sourceName, rowType._name.c_str() );
            return false;
        }
        bool bOk = true;
        for ( size_t index = 0; index < root.size(); ++index )
        {
            StringBuilder<constant::buffer::kMax256> rowName;
            rowName.appendFormat( "%#[%#]", sourceName, index );
            bOk = readKeys( root.at( index ), pfnAppendRow( pList ), nullptr, rowType, rowName.view(), {}, pOutListIgnoredKey ) && bOk;
        }
        return bOk;
    }

    bool JSONFields::readNamedTexts( const vector<NamedText>& listText, string_view sourceName, void* pInstance, const TypeInfo& typeInfo )
    {
        JSONDocument    document;
        const JSONValue object = document.makeObject();
        for ( const NamedText& entry : listText )
        {
            if ( object.set( entry._name ).assignRawText( entry._value ) )
                continue;
            SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' 의 값이 JSON 원문이 아니다", sourceName, entry._name );
            return false;
        }
        return readKeys( object, pInstance, nullptr, typeInfo, sourceName, {} );
    }

    bool JSONFields::readKeys( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                               std::initializer_list<string_view> listOwnerReadKey, vector<string>* pOutListIgnoredKey, XMLFields::AcceptAttributeFunction pfnOtherSchema )
    {
        if ( object.isObject() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ExpectedObject", "%#: must be a JSON object (%#)", sourceName, typeInfo._name.c_str() );
            return false;
        }
        const SerializeContext& context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const PropertyListView  listProperty = typeInfo.getProperties();
        // 칸마다의 키 이름은 한 번만 만든다.
        vector<string> listKeyName;
        listKeyName.reserve( listProperty.size() );
        for ( const PropertyInfo& prop : listProperty )
        {
            listKeyName.push_back( XMLFields::getAttributeName( prop ) );
        }

        // 선언하지 않은 키를 받는 목록 칸(`PROPERTY( ExtraAttributes )`)이다 — XML 속성 읽기와 같은 규칙으로 제 칸 이름으로는 읽지 않는다.
        optional<size_t> extraProperty;
        size_t           extraCount = 0;
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            if ( listProperty[propIndex]._metadata->hasFlag( PropertyMetadataFlag::kExtraAttributes ) )
                extraProperty = propIndex;
        }
        const bool bExtraRaw = extraProperty.has_value() && JSONFieldsInternal::hasRawValue( listProperty[*extraProperty], context );

        // 1) 적힌 키마다 칸을 찾아 읽는다. 모르는 이름은 오타다 — 조용히 넘기면 그 칸은 기본값으로 남는다.
        bool          bOk = true;
        vector<uint8> listWritten( listProperty.size(), uint8{ 0 } );
        for ( const string& key : object.getMemberNames() )
        {
            if ( ContainerUtil::containsIf( listOwnerReadKey, [&object, &key]( string_view ownerKey )
            { return object.matchesKey( key, ownerKey ); } ) )
                continue;
            // 열린 이름 목록은 제 칸 이름으로는 읽지 않는다 — 그 이름도 데이터가 정한 이름 하나다.
            const auto isKeyOfProperty = [&]( size_t index )
            { return ( extraProperty == index ) == false && object.matchesKey( key, listKeyName[index] ); };
            size_t propIndex = 0;
            while ( propIndex < listKeyName.size() && isKeyOfProperty( propIndex ) == false )
            {
                ++propIndex;
            }
            // 형식의 칸이 먼저다. 다른 읽기가 맡는 키(@p pfnOtherSchema)는 칸이 아닌 이름에만 쓴다(`XMLFields::readProperties` 와 같은 규칙).
            const bool bOtherReader = propIndex >= listProperty.size() && pfnOtherSchema != nullptr && pfnOtherSchema( key.c_str() );
            if ( bOtherReader )
                continue;
            if ( propIndex >= listProperty.size() && extraProperty.has_value() )
            {
                // 글 · 수 · 불리언은 그 글, 배열 · 객체는 한 줄 JSON 글로 받는다. null 은 적지 않은 것이다. 값 칸이 원문(RawJSON)이면 모두 원문이고 null 도 받는다. 못 읽은 값은 오류 글에 싣지 않는다(바깥 문서의 값일 수 있다).
                const JSONValue extraField = object.get( key );
                if ( extraField.isNull() && bExtraRaw == false )
                    continue;
                const bool   bAsJSON   = bExtraRaw || extraField.isArray() || extraField.isObject();
                const string extraText = bAsJSON ? extraField.describe() : extraField.asString();
                if ( XMLFields::appendExtraAttribute( listProperty[*extraProperty], pInstance, extraCount, key, extraText ) )
                {
                    ++extraCount;
                    listWritten[*extraProperty] = 1;
                    continue;
                }
                SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' cannot be read as an entry of %#", sourceName, key, listProperty[*extraProperty]._typeName.c_str() );
                bOk = false;
                continue;
            }
            if ( propIndex >= listProperty.size() && pOutListIgnoredKey != nullptr )
            {
                StringBuilder<constant::buffer::kMax256> ignoredBuilder;
                ignoredBuilder.appendFormat( "%#.%#", sourceName, key );
                pOutListIgnoredKey->push_back( ignoredBuilder.toString() );
                continue;
            }
            if ( propIndex >= listProperty.size() && XMLFields::isCommonHeaderName( key ) )
                continue;
            if ( propIndex >= listProperty.size() )
            {
                SW_LOG_ERROR_ID( "JSONFields.UnknownField", "%#: '%#' is not a field of %#", sourceName, key, typeInfo._name.c_str() );
                bOk = false;
                continue;
            }
            const PropertyInfo& prop  = listProperty[propIndex];
            const JSONValue     field = object.get( key );
            listWritten[propIndex]    = 1;
            // 비밀 칸은 DOM 의 글을 지우는 형식으로 바로 옮긴다. 오류 글에 값을 실으면 로그에 비밀이 남는다.
            const optional<bool> secretRead = field.readSecretField( prop._typeName, prop.getRawPointer( pInstance ) );
            if ( secretRead.has_value() )
            {
                if ( *secretRead == false )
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
            if ( SecretTypeUtil::hasSecret( prop, context ) )
            {
                SW_LOG_ERROR_ID( "JSONFields.SecretShapeUnsupported", "%#: '%#' holds a secret inside %# - only a direct SecretText field is read from JSON", sourceName, key,
                                 prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            // 바깥 문서(스토어 응답 · 키 파일)의 값은 오류 글에 싣지 않는다. 칸이 틀린 꼴로 와도 그 안에 영수증 · 토큰이 들 수 있다. 키와 형식만으로 고칠 곳은 안다.
            const bool bExternal = pOutListIgnoredKey != nullptr;
            if ( bExternal && JSONFieldsInternal::matchesExternalShape( field, prop, context ) == false )
            {
                SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' cannot be read as %#", sourceName, key, prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            // 고정 배열의 길이가 다르면 남는 칸이 조용히 옛 값으로 남는다. 저작 파일에서는 오류다(일반 읽기는 판이 달라진 데이터를 위해 받는다).
            const ISequenceContainerWrapper* const pSequence    = prop._bIsContainer == SW_TRUE && prop._container._pWrapper != nullptr ? prop._container._pWrapper->asSequence() : nullptr;
            const bool                             bWrongLength = pSequence != nullptr && pSequence->isFixedSize() && field.size() != pSequence->getSize( prop.getRawPointer( pInstance ) );
            // 구조체를 담은 칸(vector · deque · optional · map)은 원소마다 이 함수로 들어간다. 직렬화기의 객체 읽기에 넘기면 키 이름 규칙이 달라지고, 바깥 문서의 새 키가 오류가 되며, 빠진 필수 키 오류 글에 원소 이름이 없다.
            const TypeInfo* const pElementType = JSONFieldsInternal::findStructElementType( prop, context );
            if ( pElementType != nullptr )
            {
                // 원소의 오류는 안에서 원소 이름과 함께 남는다.
                StringBuilder<constant::buffer::kMax256> fieldName;
                fieldName.appendFormat( "%#.%#", sourceName, key );
                void* const pContainer = prop.getRawPointer( pInstance );
                if ( pDefaults != nullptr )
                    prop._container._pWrapper->clear( pContainer ); // 새로 읽는 칸이다. 옛 optional 값 위에 겹치지 않는다
                const bool bElementsRead = pSequence != nullptr ? readStructSequence( field, *pElementType, *pSequence, pContainer, fieldName.view(), pOutListIgnoredKey )
                                                                : readStructMap( field, *pElementType, prop, pContainer, fieldName.view(), pOutListIgnoredKey );
                if ( bElementsRead == false )
                {
                    bOk = false;
                    continue;
                }
            }
            // 숫자 꼴(배열 · 축 객체)로 못 읽으면 직렬화기에 넘긴다. 객체 값을 따로 읽는 처리기 형식이 있을 수 있다.
            const bool bNumberShape = prop._bIsContainer == SW_FALSE && prop._metadata->hasFlag( PropertyMetadataFlag::kRawJSON ) == false && ( field.isArray() || field.isObject() );
            const bool bNumbers     = pElementType == nullptr && bNumberShape && JSONFieldsInternal::readNumbers( field, prop, pInstance, context );
            const bool bRead        = pElementType != nullptr || bNumbers || JSONSerializer::readField( field, prop, pInstance, context ) == FieldReadResult::Read;
            if ( bWrongLength || bRead == false )
            {
                if ( bExternal )
                    SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' cannot be read as %#", sourceName, key, prop._typeName.c_str() );
                else
                    SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: '%#' = %# cannot be read as %#", sourceName, key, field.describe(), prop._typeName.c_str() );
                bOk = false;
                continue;
            }
            if ( PropertyConstraints::isDeclaredNonEmptyButEmpty( prop, ObjectAddress{ pInstance } ) )
            {
                SW_LOG_ERROR_ID( "JSONFields.EmptyList", "%#: '%#' must not be empty", sourceName, key );
                bOk = false;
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

        // 2) 적지 않은 칸은 형식의 기본값으로 되돌린다(`XMLFields::readProperties` 와 같은 규칙). 부르는 쪽이 읽는 키(@p listOwnerReadKey)는 부르는 쪽 몫이다.
        for ( size_t propIndex = 0; pDefaults != nullptr && propIndex < listProperty.size(); ++propIndex )
        {
            const string& keyName   = listKeyName[propIndex];
            const bool    bOwnerKey = ContainerUtil::containsIf( listOwnerReadKey, [&keyName]( string_view ownerKey )
            { return hashed_string::matchesWrittenName( keyName, ownerKey ); } );
            if ( listWritten[propIndex] != 0 || bOwnerKey )
                continue;
            if ( PropertySerializer::restorePropertyValue( listProperty[propIndex], ObjectAddress{ pDefaults }, MutableObjectAddress{ pInstance }, context ) == false )
            {
                SW_LOG_ERROR_ID( "JSONFields.DefaultUnrestored", "%#: '%#' could not return to its default (%#)", sourceName, keyName, typeInfo._name.c_str() );
                bOk = false;
            }
        }

        // 3) 필수 칸이 빠졌는지 본다. 초기값은 형식일 뿐이라 대신 쓰지 않는다. 판정은 XML 속성 읽기와 한 함수다.
        PropertyConstraints::forEachMissingRequired( listProperty, [&object, &listKeyName, &listProperty]( const size_t propIndex, string& outText, bool& outbText )
        {
            const JSONValue field = object.get( listKeyName[propIndex].c_str() );
            // 비밀 칸의 글은 판정에 쓰이지 않는다(빈 비밀은 위에서 거절했다). 지우지 않는 `string` 사본을 만들지 않는다.
            outbText = field.isValid() && field.isString() && SecretTypeUtil::isSecretType( listProperty[propIndex]._typeName ) == false &&
                       listProperty[propIndex]._metadata->hasFlag( PropertyMetadataFlag::kRawJSON ) == false;
            if ( outbText )
                outText = field.asString();
            return field.isValid();
        }, [&]( const size_t propIndex )
        {
            SW_LOG_ERROR_ID( "JSONFields.RequiredFieldMissing", "%#: needs '%#' (%#)", sourceName, listKeyName[propIndex], typeInfo._name.c_str() );
            bOk = false;
        } );

        // 4) 읽기 검사(`REFLECT( ReadValidate )`)는 XML 속성 읽기와 같이 여기서도 돈다. 빠뜨리면 JSON 으로 읽는 형식에 검사를 달았을 때 조용히 건너뛴다.
        const ValidationContext readCheck = ReflectionValidation::validateRead( typeInfo, pInstance, context.getTypeRegistry() );
        for ( const ValidationIssue& issue : readCheck.getIssues() )
        {
            SW_LOG_ERROR_ID( "JSONFields.ReadCheckFailed", "%#: %#", sourceName, issue._message.c_str() );
            bOk = false;
        }
        return bOk;
    }

    bool JSONFields::readStructSequence( const JSONValue& field, const TypeInfo& elementType, const ISequenceContainerWrapper& sequence, void* pContainer, string_view fieldName,
                                         vector<string>* pOutListIgnoredKey )
    {
        if ( sequence.isOptional() )
        {
            if ( field.isNull() )
            {
                sequence.clear( pContainer ); // null 은 값 없음이다
                return true;
            }
            // 덮어쓰기 읽기는 이미 있는 값 위에 얹는다(값이 있으면 `addDefaultElement` 가 그대로 둔다).
            sequence.addDefaultElement( pContainer );
            return readKeys( field, sequence.getElement( pContainer, 0 ), nullptr, elementType, fieldName, {}, pOutListIgnoredKey );
        }
        sequence.clear( pContainer );
        if ( field.isArray() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: must be an array of %# objects", fieldName, elementType._name.c_str() );
            return false;
        }
        bool bOk = true;
        for ( size_t index = 0; index < field.size(); ++index )
        {
            sequence.addDefaultElement( pContainer );
            StringBuilder<constant::buffer::kMax256> elementName;
            elementName.appendFormat( "%#[%#]", fieldName, index );
            bOk = readKeys( field.at( index ), sequence.getElement( pContainer, index ), nullptr, elementType, elementName.view(), {}, pOutListIgnoredKey ) && bOk;
        }
        return bOk;
    }

    bool JSONFields::readStructMap( const JSONValue& field, const TypeInfo& valueType, const PropertyInfo& prop, void* pContainer, string_view fieldName, vector<string>* pOutListIgnoredKey )
    {
        const IMapContainerWrapper& map = *prop._container._pWrapper->asMap();
        map.clear( pContainer );
        if ( field.isObject() == false )
        {
            SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: must be an object of %# objects", fieldName, valueType._name.c_str() );
            return false;
        }
        const SerializeContext& context     = SerializeContext::getDefault( SerializePurpose::Authoring );
        const hashed_string&    keyTypeName = prop._container._keyTypeName;
        vector<uint8>           keyBytes( map.getKeySize(), uint8{ 0 } );
        vector<uint8>           valueBytes( map.getValueSize(), uint8{ 0 } );
        bool                    bOk = true;
        for ( const string& key : field.getMemberNames() )
        {
            map.defaultConstructKey( keyBytes.data() );
            map.defaultConstructValue( valueBytes.data() );
            StringBuilder<constant::buffer::kMax256> valueName;
            valueName.appendFormat( "%#.%#", fieldName, key );
            const bool bKeyRead = SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ keyBytes.data() }, keyTypeName, prop._container.findBinding( keyTypeName ), key, context );
            if ( bKeyRead == false )
                SW_LOG_ERROR_ID( "JSONFields.ValueUnreadable", "%#: the key cannot be read as %#", valueName.view(), keyTypeName.c_str() );
            // 키가 틀려도 값의 오류를 함께 알린다.
            const bool bValueRead = readKeys( field.get( key ), valueBytes.data(), nullptr, valueType, valueName.view(), {}, pOutListIgnoredKey );
            if ( bKeyRead && bValueRead )
                map.insertKeyValue( pContainer, keyBytes.data(), valueBytes.data() );
            else
                bOk = false;
            map.destroyKey( keyBytes.data() );
            map.destroyValue( valueBytes.data() );
        }
        return bOk;
    }
} // namespace sw
