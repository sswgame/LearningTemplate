#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Data/Serialization/Format/AssetXMLFormat.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct XMLFieldsInternal
        {
            /** @brief 공용 머리 이름입니다(`XMLFields::isCommonHeaderName`). 판 · 부모 이름은 그 주인의 상수를 그대로 쓴다. */
            static constexpr string_view kArrCommonHeaderName[] = { AssetXMLFormat::kXMLAttributeName, DataInheritance::kBaseAttribute, "id", "kind" };

            /** @brief 속성 하나에 이은 낱말을 칸의 목록으로 읽습니다(적은 값으로 바뀐다). 읽지 못한 낱말이 있으면 false 입니다. */
            [[nodiscard]] static bool readTextList( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, void* pInstance, string_view text, const SerializeContext& context )
            {
                void* const pContainer = prop.getRawPointer( pInstance );
                sequence.clear( pContainer );
                bool bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    sequence.addElementDefault( pContainer );
                    void* const pElement = sequence.getElement( pContainer, sequence.getSize( pContainer ) - 1 );
                    bValid               = ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._container._elementTypeName, token, context, prop.findElementBinding() ) && bValid;
                } );
                // 읽지 못한 낱말의 자리에는 기본값이 남아 있다 — 범위 검사가 그 값을 또 오류로 알리지 않게 비운다.
                if ( bValid == false )
                    sequence.clear( pContainer );
                return bValid;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    string XMLFields::getAttributeName( const PropertyInfo& prop )
    {
        return prop._bExternalKey == SW_TRUE ? string( prop._name.view() ) : constant::reflection::makePropertyAttributeName( prop._name.view() );
    }

    bool XMLFields::isCommonHeaderName( string_view name )
    {
        return ContainerUtil::containsIf( XMLFieldsInternal::kArrCommonHeaderName, [name]( string_view header )
        { return hashed_string::matchesWrittenName( name, header ); } );
    }

    bool XMLFields::isFieldName( const TypeInfo& typeInfo, const utf8* pName )
    {
        const string_view name{ pName != nullptr ? pName : "" };
        return ContainerUtil::containsIf( typeInfo.getProperties(), [name]( const PropertyInfo& prop )
        { return hashed_string::matchesWrittenName( name, getAttributeName( prop ) ); } );
    }

    bool XMLFields::hasOnlyFieldChildren( const XMLNode& node, const TypeInfo& typeInfo, ValidationContext& context )
    {
        const auto isChildField = [&typeInfo]( const utf8* pName )
        { return ContainerUtil::containsIf( typeInfo.getProperties(), [pName]( const PropertyInfo& prop )
          { return prop._metadata->hasFlag( PropertyMetadataFlag::kHandRead ) && hashed_string::matchesWrittenName( pName, getAttributeName( prop ) ); } ); };
        bool bKnown = true;
        for ( const XMLNode child : node.children() )
        {
            // 이름 없는 `findChild` 는 글 · 주석 노드도 준다. 원소의 글 내용(`<Pack>a.pack</Pack>`)은 자식 원소가 아니다.
            if ( child.isElement() == false || isChildField( child.getName() ) )
                continue;
            context.addError( "Xml.UnknownElement", "<%#> has unknown element <%#>", node.getName(), child.getName() );
            bKnown = false;
        }
        return bKnown;
    }

    string XMLFields::getFieldAttributeName( const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            if ( prop.getRawPointer( pInstance ) == pField )
                return XMLFields::getAttributeName( prop );
        }
        SW_ASSERT( false && "XMLFields::getFieldAttributeName: the field is not a PROPERTY of the type" );
        return string();
    }

    const utf8* XMLFields::findFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.findAttribute( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    void XMLFields::writeFieldText( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField, string_view text )
    {
        node.setAttribute( getFieldAttributeName( pInstance, typeInfo, pField ).c_str(), text );
    }

    XMLNode XMLFields::findFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.findChild( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    XMLNode XMLFields::appendFieldChild( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return node.appendChild( getFieldAttributeName( pInstance, typeInfo, pField ).c_str() );
    }

    bool XMLFields::isField( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        return hashed_string::matchesWrittenName( node.getName(), getFieldAttributeName( pInstance, typeInfo, pField ) );
    }

    bool XMLFields::readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    AcceptAttributeFunction pfnHandRead )
    {
        SW_ASSERT( pDefaults != nullptr && "XMLFields::readProperties: the defaults instance is missing - use overlayProperties to keep unwritten fields" );
        return readAttributes( node, pInstance, pDefaults, typeInfo, context, pfnHandRead );
    }

    bool XMLFields::overlayProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, AcceptAttributeFunction pfnHandRead )
    {
        return readAttributes( node, pInstance, nullptr, typeInfo, context, pfnHandRead );
    }

    bool XMLFields::readAttributes( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    AcceptAttributeFunction pfnHandRead )
    {
        using Internal = XMLFieldsInternal;
        // 오류 줄에 원소 이름과 id 를 함께 적는다(같은 원소가 여럿이면 어느 것인지 알아야 고친다).
        const utf8* const                        pID = node.findAttribute( "id" );
        StringBuilder<constant::buffer::kMax256> element;
        element.append( node.getName() != nullptr ? node.getName() : "?" );
        if ( pID != nullptr )
            element.appendFormat( " id=\"%#\"", pID );
        const utf8* const       pElement         = element.c_str();
        const SerializeContext& serializeContext = SerializeContext::getDefault( SerializePurpose::Authoring );
        const PropertyListView  listProperty     = typeInfo.getProperties();
        bool                    bOk              = true;
        // 칸마다의 속성 이름은 한 번만 만든다 — 속성마다 칸 수만큼 글을 새로 만들지 않는다.
        vector<string> listAttributeName;
        vector<uint8>  listWritten( listProperty.size(), uint8{ 0 } ); // 범위는 적힌 칸만 본다 — 적지 않은 칸은 코드의 초기값이다
        listAttributeName.reserve( listProperty.size() );
        for ( const PropertyInfo& prop : listProperty )
        {
            listAttributeName.push_back( XMLFields::getAttributeName( prop ) );
        }

        // 1) 적힌 속성마다 칸을 찾아 읽는다. 모르는 이름은 오타다 — 조용히 넘기면 그 칸은 기본값으로 남는다.
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const utf8* const   pAttributeName = attribute.getName() != nullptr ? attribute.getName() : "";
            const string_view   attributeName{ pAttributeName };
            const PropertyInfo* pFound = nullptr;
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                if ( hashed_string::matchesWrittenName( attributeName, listAttributeName[propIndex] ) == false )
                    continue;
                pFound = &listProperty[propIndex];
                // `PROPERTY( HandRead )` 칸은 이름만 이 형식의 칸으로 받는다. 값 · 기본값 되돌리기 · 범위는 주인의 손 코드가 맡는다.
                listWritten[propIndex] = pFound->_metadata->hasFlag( PropertyMetadataFlag::kHandRead ) ? uint8{ 0 } : uint8{ 1 };
            }
            // 형식의 칸이 먼저다. 다른 읽기가 맡는 이름(@p pfnHandRead) · 공용 머리는 칸이 아닌 이름에만 쓴다(술어가 칸 이름을 덮으면 그 칸이 조용히 기본값으로 남는다).
            const bool bOtherReader = pfnHandRead != nullptr && pfnHandRead( pAttributeName );
            const bool bNotAField   = bOtherReader || isCommonHeaderName( attributeName );
            if ( pFound == nullptr && bNotAField )
                continue;
            if ( pFound == nullptr )
            {
                context.addError( "XMLFields.UnknownField", "<%# %#=...> is not a field of %#", pElement, attributeName, typeInfo._name.c_str() );
                bOk = false;
                continue;
            }
            if ( pFound->_metadata->hasFlag( PropertyMetadataFlag::kHandRead ) )
                continue;
            const utf8* const pValue = attribute.getValue() != nullptr ? attribute.getValue() : "";
            // 목록 칸은 속성 하나에 낱말을 잇는다(`days="Mon, Tue"`, `times="60, 120"`) — 데이터가 쓰는 구분자를 모두 받는다.
            const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( *pFound, serializeContext );
            if ( pList != nullptr )
            {
                if ( Internal::readTextList( *pFound, *pList, pInstance, pValue, serializeContext ) == false )
                {
                    context.addError( "XMLFields.ValueUnreadable", "<%# %#=\"%#\"> cannot be read as %#", pElement, attributeName, pValue, pFound->_typeName.c_str() );
                    bOk = false;
                }
                continue;
            }
            if ( PropertySerializer::applyPropertyText( *pFound, MutableObjectAddress{ pInstance }, pValue, serializeContext ) == false )
            {
                context.addError( "XMLFields.ValueUnreadable", "<%# %#=\"%#\"> cannot be read as %#", pElement, attributeName, pValue, pFound->_typeName.c_str() );
                bOk = false;
            }
        }

        // 2) 적지 않은 칸은 형식의 기본값으로 되돌린다. 값이 이미 같으면(새 인스턴스) 베끼지 않는다.
        //    손 읽기 속성은 부르는 쪽 몫이고, 컨테이너는 자식 원소로 채우는 칸이라 두 직렬화기의 `applyPropertyDefault` 처럼 건드리지 않는다.
        if ( pDefaults != nullptr )
        {
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                const PropertyInfo& prop          = listProperty[propIndex];
                const string&       attributeName = listAttributeName[propIndex];
                const bool          bOptional     = PropertySerializer::findOptional( prop ) != nullptr;
                const bool          bAlreadyRead  = listWritten[propIndex] != 0 || prop._metadata->hasFlag( PropertyMetadataFlag::kHandRead );
                const bool          bList         = prop._bIsContainer == SW_TRUE && bOptional == false;
                if ( bAlreadyRead || bList )
                    continue;
                if ( PropertySerializer::restorePropertyValue( prop, ObjectAddress{ pDefaults }, MutableObjectAddress{ pInstance }, serializeContext ) == false )
                {
                    context.addError( "XMLFields.DefaultUnrestored", "<%#> %# could not return to its default (%#)", pElement, attributeName.c_str(), typeInfo._name.c_str() );
                    bOk = false;
                }
            }
        }

        // 3) 필수 칸이 빠졌는지 본다. 초기값은 형식일 뿐이라 대신 쓰지 않는다. 판정은 JSON 키 읽기와 한 함수다.
        PropertyConstraints::forEachMissingRequired( listProperty, [&node, &listAttributeName]( const size_t propIndex, string& outText, bool& outbText )
        {
            const utf8* const pAttribute = node.findAttribute( listAttributeName[propIndex].c_str() );
            if ( pAttribute == nullptr )
                return false;
            outText  = pAttribute;
            outbText = true;
            return true;
        }, [&]( const size_t propIndex )
        {
            context.addError( "XMLFields.RequiredFieldMissing", "<%#> needs %#=\"...\" (%#)", pElement, listAttributeName[propIndex].c_str(), typeInfo._name.c_str() );
            bOk = false;
        } );

        // 4) 범위는 자르지 않고 알린다 — 잘라 쓰면 데이터의 실수가 다른 값으로 조용히 돈다. 범위의 원본은 `PROPERTY( Min · Max )` 하나다.
        //    적힌 칸만 본다: 적지 않은 칸은 코드의 초기값이라 파일의 실수가 아니다(필수 칸이 빠지면 그 초기값의 범위 오류가 덧붙어 원인을 가렸다).
        vector<string> listRangeError;
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            if ( listWritten[propIndex] != 0 )
                PropertyConstraints::collectPropertyRangeErrors( listProperty[propIndex], ObjectAddress{ pInstance }, string(), listRangeError );
        }
        for ( const string& rangeError : listRangeError )
        {
            // 바이너리 · JSON 의 읽기 공통 끝과 같은 id 로도 적는다(범위 밖 값은 형식마다 같은 id 로 찾는다).
            context.addError( "Serialization.ValueOutOfRange", "%#: %# - the read fails", typeInfo._fullyQualifiedName.c_str(), rangeError.c_str() );
            context.addError( "XMLFields.ValueOutOfRange", "<%#> %#", pElement, rangeError.c_str() );
            bOk = false;
        }

        // 5) 읽기 검사(`REFLECT( ReadValidate )`)는 세 직렬화기의 읽기 끝처럼 여기서도 돈다. 행동 트리 동작 칸(`task="flag.set" flag="…"`)의 이름 대조가 이 길이다.
        const ValidationContext readCheck = ReflectionValidation::validateRead( typeInfo, pInstance );
        for ( const ValidationIssue& issue : readCheck.getIssues() )
        {
            context.addError( "XMLFields.ReadCheckFailed", "<%#> %#", pElement, issue._message.c_str() );
            bOk = false;
        }
        return bOk;
    }

    bool XMLFields::readPropertiesAndReport( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                             AcceptAttributeFunction pfnHandRead )
    {
        ValidationContext context( sourceName );
        const bool        bRead = readProperties( node, pInstance, pDefaults, typeInfo, context, pfnHandRead );
        (void)context.report();
        return bRead;
    }

    bool XMLFields::readSourceProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, const XMLSourceText& source, ValidationContext& context )
    {
        ValidationContext issues;
        const bool        bRead = readAttributes( node, pInstance, nullptr, typeInfo, issues, nullptr );
        source.addIssues( context, node, issues );
        return bRead;
    }

    void XMLFields::writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : typeInfo.getProperties() )
        {
            // optional 칸은 원소 하나를 속성으로 쓰고, 비었으면 쓰지 않는다(읽기는 없는 속성을 빈 값으로 둔다).
            const bool bOptional = PropertySerializer::findOptional( prop ) != nullptr;
            // 손 읽기 칸은 글 꼴도 주인 것이라 손 쓰기가 맡는다. 반사 글로 쓰면 손 읽기가 그 글을 못 읽는다.
            const bool bNotAttribute = ( prop._bIsContainer == SW_TRUE && bOptional == false ) || prop._metadata->hasFlag( PropertyMetadataFlag::kHandRead );
            if ( bNotAttribute || ValueSerializer::canCarryValueType( bOptional ? prop._container._elementTypeName : prop._typeName, context ) == false )
                continue;
            if ( PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pInstance } ) )
                continue;
            const string text         = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, context );
            const bool   bOmitDefault = pDefaults != nullptr && prop._metadata->hasFlag( PropertyMetadataFlag::kRequired ) == false && PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pDefaults } ) == false;
            if ( bOmitDefault && text == PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefaults }, context ) )
                continue;
            node.setAttribute( XMLFields::getAttributeName( prop ).c_str(), string_view{ text } );
        }
    }
} // namespace sw
