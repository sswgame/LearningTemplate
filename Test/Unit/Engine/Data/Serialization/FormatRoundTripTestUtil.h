/**
 * @file FormatRoundTripTestUtil.h
 * @brief 데이터 형식(칸 구조체) 하나의 견본 글을 읽고 쓰고 다시 읽는 왕복 테스트입니다. 엔진 · 개발 도구 · 에디터 · 키트의 테스트가 함께 씁니다.
 * @details 형식은 이름으로 찾는다 — 공개 헤더에 없는 칸 구조체(로더 .cpp 안의 줄)도 본다. 형식이 든 모듈의 테스트가 부른다(다른 이미지에서는 타입 표에 없을 수 있다).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectedInstance.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/JSON/JSONFieldsTestAccess.h"

namespace sw
{
    /** @brief XML 형식 하나의 견본입니다. 필수가 아닌 칸은 모두 기본값과 다른 값으로 적습니다(기본값은 쓰기가 생략해 꼴이 달라진다). */
    struct FormatSample
    {
        const utf8* _pTypeName;
        const utf8* _pXML;
    };

    /**
     * @struct FormatRoundTripTestUtil
     * @brief 견본에는 필수가 아닌 칸도 모두, 기본값과 다른 값으로 적습니다. 그래야 읽지 않은 칸 · 잃은 값이 견본과의 차이로 드러난다.
     */
    struct FormatRoundTripTestUtil
    {
        /** @brief XML 견본 @p pXML 을 읽어 쓴 원소는 견본과 꼴이 같고(적은 칸이 빠지지도 늘지도 않는다), 그 글을 다시 읽어 쓰면 글까지 같은지 봅니다. */
        static void expectXMLSurvivesRewrite( const utf8* pTypeName, const utf8* pXML )
        {
            const TypeInfo* const pType = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( hashed_string( pTypeName ) );
            SW_REQUIRE_TRUE_MSG( pType != nullptr, pTypeName );
            XMLDocument sample;
            SW_REQUIRE_TRUE_MSG( sample.parse( pXML ), pTypeName );

            string       writtenShape;
            const string written = rewriteXML( sample.getRoot(), *pType, writtenShape );
            SW_EXPECT_EQUAL( describeShape( sample.getRoot() ), writtenShape );

            XMLDocument reread;
            SW_REQUIRE_TRUE_MSG( reread.parse( written ), written.c_str() );
            string rewrittenShape;
            SW_EXPECT_EQUAL( written, rewriteXML( reread.getRoot(), *pType, rewrittenShape ) );
            SW_EXPECT_EQUAL( writtenShape, rewrittenShape );
        }

        /**
         * @brief JSON 견본 @p pJSON 을 읽어 쓴 글은 견본과 키 · 값이 같고, 그 글을 다시 읽어 써도 같은지 봅니다(키의 차례만 견주지 않는다).
         * @details 쓰기(`JSONSerializer`)의 키는 칸 이름(`_loopMode`)이고 저작 파일의 키는 `XMLFields::getAttributeName` 이름(`loopMode`)이라, 쓴 글을 저작 파일의 꼴로 옮긴 뒤 견준다.
         */
        static void expectJSONSurvivesRewrite( const utf8* pTypeName, const utf8* pJSON )
        {
            const TypeInfo* const pType = engine::EngineScopeUtil::getSubsystem<TypeRegistry>().findType( hashed_string( pTypeName ) );
            SW_REQUIRE_TRUE_MSG( pType != nullptr, pTypeName );
            JSONDocument sample;
            SW_REQUIRE_TRUE_MSG( sample.parse( pJSON, pTypeName ), pTypeName );

            JSONDocument written;
            rewriteJSON( sample.getRoot(), *pType, written );
            SW_EXPECT_EQUAL( describeValue( sample.getRoot() ), describeValue( written.getRoot() ) );

            JSONDocument rewritten;
            rewriteJSON( written.getRoot(), *pType, rewritten );
            SW_EXPECT_EQUAL( describeValue( written.getRoot() ), describeValue( rewritten.getRoot() ) );
        }

    private:
        /** @brief 원소의 꼴(이름 · 속성 이름 · 본문이 있는지 · 자식)을 글 하나로 만듭니다. 칸 차례와 값의 표기는 견주지 않게 이름순으로 잇습니다. */
        [[nodiscard]] static string describeShape( const XMLNode& node )
        {
            vector<string> parts;
            for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
            {
                parts.push_back( string( "@" ).append( attribute.getName() ) );
            }
            if ( StringUtil::trim( node.getText() ).empty() == false )
                parts.push_back( "#text" );
            for ( const XMLNode child : node.children() )
            {
                if ( child.isElement() )
                    parts.push_back( describeShape( child ) );
            }
            VectorUtil::sort( parts );
            return string( "<" ).append( node.getName() ).append( " " ).append( StringUtil::join( parts, " " ) ).append( ">" );
        }

        /** @brief @p node 를 형식 @p typeInfo 로 읽어 새 원소에 다시 쓴 문서의 글입니다. 쓴 원소의 꼴은 @p outShape 입니다. */
        [[nodiscard]] static string rewriteXML( const XMLNode& node, const TypeInfo& typeInfo, string& outShape )
        {
            const ReflectedInstance instance = ReflectedInstance::create( typeInfo );
            const ReflectedInstance defaults = ReflectedInstance::create( typeInfo );
            const bool              bCreated = instance.isValid() && defaults.isValid();
            SW_EXPECT_TRUE_MSG( bCreated, typeInfo._name.c_str() );
            if ( bCreated == false )
                return {};
            ValidationContext context( typeInfo._name.view() );
            const bool        bRead = XMLFields::readProperties( node, instance.get(), defaults.get(), typeInfo, context );
            SW_EXPECT_TRUE_MSG( bRead, context.joinMessages().c_str() );
            XMLDocument   written;
            const XMLNode root = written.appendRoot( node.getName() );
            XMLFields::writeProperties( root, instance.get(), defaults.get(), typeInfo );
            outShape = describeShape( root );
            return written.saveToString();
        }

        /** @brief 값의 글입니다. 객체는 키 이름순으로 잇고, 글과 수는 가르지 않는다(열린 이름 목록은 수도 글로 든다). */
        [[nodiscard]] static string describeValue( const JSONValue& value )
        {
            vector<string> parts;
            if ( value.isObject() )
            {
                for ( const string& key : value.getMemberNames() )
                {
                    parts.push_back( string( key ).append( ":" ).append( describeValue( value.get( key ) ) ) );
                }
                VectorUtil::sort( parts );
                return string( "{" ).append( StringUtil::join( parts, " " ) ).append( "}" );
            }
            if ( value.isArray() == false )
                return value.asString();
            for ( size_t index = 0; index < value.size(); ++index )
            {
                parts.push_back( describeValue( value.at( index ) ) );
            }
            return string( "[" ).append( StringUtil::join( parts, " " ) ).append( "]" );
        }

        /** @brief @p object 를 형식 @p typeInfo 로 읽어 다시 쓴 글을 저작 파일의 꼴로 @p outDocument 에 넣습니다. 실패하면 단언으로 알리고 빈 객체입니다. */
        static void rewriteJSON( const JSONValue& object, const TypeInfo& typeInfo, JSONDocument& outDocument )
        {
            const JSONValue         outRoot  = outDocument.makeObject();
            const ReflectedInstance instance = ReflectedInstance::create( typeInfo );
            const ReflectedInstance defaults = ReflectedInstance::create( typeInfo );
            SW_REQUIRE_TRUE_MSG( instance.isValid() && defaults.isValid(), typeInfo._name.c_str() );
            SW_EXPECT_TRUE_MSG( sw::JSONFieldsTestAccess::readProperties( object, instance.get(), defaults.get(), typeInfo, typeInfo._name.view() ), typeInfo._name.c_str() );
            const expected<string> text = JSONSerializer::serialize( instance.get(), typeInfo );
            SW_REQUIRE_TRUE_MSG( text.has_value(), typeInfo._name.c_str() );
            JSONDocument serialized;
            SW_REQUIRE_TRUE_MSG( serialized.parse( *text ), text->c_str() );
            copyAsAuthored( serialized.getRoot(), typeInfo, outRoot );
        }

        /** @brief 쓰기의 객체 @p source 를 저작 파일의 키로 @p destination 에 옮깁니다. 열린 이름 목록(`PROPERTY( ExtraAttributes )`)의 원소는 제 이름의 키로 폅니다. */
        static void copyAsAuthored( const JSONValue& source, const TypeInfo& typeInfo, const JSONValue& destination )
        {
            const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
            for ( const PropertyInfo& prop : typeInfo.getProperties() )
            {
                const JSONValue field = source.get( prop._name.view() );
                if ( field.isValid() == false )
                    continue; // 빈 optional 은 쓰지 않는다
                const bool            bContainer = prop._bIsContainer == SW_TRUE;
                const TypeInfo* const pStruct    = bContainer ? ValueSerializer::findNestedObjectType( prop._container._elementTypeName, prop.findElementBinding(), context )
                                                              : ValueSerializer::findNestedObjectType( prop._typeName, prop.findValueBinding(), context );
                if ( pStruct == nullptr )
                {
                    destination.set( XMLFields::getAttributeName( prop ) ).assignFrom( field );
                    continue;
                }
                if ( prop._metadata->hasFlag( PropertyMetadataFlag::ExtraAttributes ) )
                {
                    const PropertyListView entryProperties = pStruct->getProperties();
                    for ( size_t index = 0; index < field.size(); ++index )
                    {
                        const JSONValue entry = field.at( index );
                        destination.set( entry.get( entryProperties[0]._name.view() ).asString() ).assignFrom( entry.get( entryProperties[1]._name.view() ) );
                    }
                    continue;
                }
                const bool      bMap    = bContainer && prop._container._pWrapper->asMap() != nullptr;
                const JSONValue outSlot = destination.set( XMLFields::getAttributeName( prop ) );
                if ( field.isArray() )
                    outSlot.setArray();
                else
                    outSlot.setObject();
                for ( size_t index = 0; field.isArray() && index < field.size(); ++index )
                {
                    const JSONValue element = outSlot.appendElement();
                    element.setObject();
                    copyAsAuthored( field.at( index ), *pStruct, element );
                }
                for ( const string& key : bMap ? field.getMemberNames() : vector<string>{} )
                {
                    const JSONValue element = outSlot.set( key );
                    element.setObject();
                    copyAsAuthored( field.get( key ), *pStruct, element );
                }
                if ( field.isObject() && bMap == false )
                    copyAsAuthored( field, *pStruct, outSlot );
            }
        }
    };
} // namespace sw
