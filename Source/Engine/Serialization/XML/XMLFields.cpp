#include "pch.h"

#include "Engine/Serialization/XML/XMLFields.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Reflection/IContainerWrapper.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct XMLFieldsInternal
        {
            /** @brief 속성 하나에 이은 낱말을 칸의 목록으로 읽습니다(적은 값으로 바뀐다). 읽지 못한 낱말이 있으면 false 입니다. */
            [[nodiscard]] static bool readTextList( const PropertyInfo& prop, const ISequenceContainerWrapper& sequence, void* pInstance, string_view text, const SerializeContext& context )
            {
                void* const pContainer = prop.getRawPtr( pInstance );
                sequence.clear( pContainer );
                bool bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    sequence.addElementDefault( pContainer );
                    void* const pElement = sequence.getElement( pContainer, sequence.getSize( pContainer ) - 1 );
                    bValid               = ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._elementTypeName, token, context ) && bValid;
                } );
                // 읽지 못한 낱말의 자리에는 기본값이 남아 있다 — 범위 검사가 그 값을 또 오류로 알리지 않게 비운다.
                if ( bValid == false )
                    sequence.clear( pContainer );
                return bValid;
            }

            static bool isHandRead( string_view attribute, std::initializer_list<string_view> listHandRead )
            {
                return VectorUtil::containsIf( listHandRead, [attribute]( string_view handRead )
                { return hashed_string::matchesWrittenName( attribute, handRead ); } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    string XMLFields::getAttributeName( const PropertyInfo& prop )
    {
        return makePropertyAttributeName( prop._name.view() );
    }

    const utf8* XMLFields::findFieldAttribute( const XMLNode& node, const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        const string attributeName = getFieldAttributeName( pInstance, typeInfo, pField );
        return attributeName.empty() ? nullptr : node.findAttribute( attributeName.c_str() );
    }

    string XMLFields::getFieldAttributeName( const void* pInstance, const TypeInfo& typeInfo, const void* pField )
    {
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            if ( prop.getRawPtr( pInstance ) == pField )
                return XMLFields::getAttributeName( prop );
        }
        SW_ASSERT( false && "XMLFields::getFieldAttributeName: the field is not a PROPERTY of the type" );
        return string();
    }

    bool XMLFields::readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    std::initializer_list<string_view> listHandRead, AcceptAttributeFunction pfnHandRead )
    {
        SW_ASSERT( pDefaults != nullptr && "XMLFields::readProperties: the defaults instance is missing - use overlayProperties to keep unwritten fields" );
        return readAttributes( node, pInstance, pDefaults, typeInfo, context, listHandRead, pfnHandRead );
    }

    bool XMLFields::overlayProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, std::initializer_list<string_view> listHandRead,
                                       AcceptAttributeFunction pfnHandRead )
    {
        return readAttributes( node, pInstance, nullptr, typeInfo, context, listHandRead, pfnHandRead );
    }

    bool XMLFields::readAttributes( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, ValidationContext& context,
                                    std::initializer_list<string_view> listHandRead, AcceptAttributeFunction pfnHandRead )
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
        const auto&             listProperty     = typeInfo.getPropertiesWithBase();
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
            const string_view attributeName{ attribute.getName() != nullptr ? attribute.getName() : "" };
            const bool        bHandRead = Internal::isHandRead( attributeName, listHandRead ) || ( pfnHandRead != nullptr && pfnHandRead( attributeName.data() ) );
            if ( bHandRead )
                continue;
            const PropertyInfo* pFound = nullptr;
            for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
            {
                if ( hashed_string::matchesWrittenName( attributeName, listAttributeName[propIndex] ) == false )
                    continue;
                pFound                 = &listProperty[propIndex];
                listWritten[propIndex] = 1;
            }
            if ( pFound == nullptr )
            {
                context.addError( "XMLFields.UnknownField", "<%# %#=...> is not a field of %#", pElement, attributeName, typeInfo._name.c_str() );
                bOk = false;
                continue;
            }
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
                const bool          bHandRead     = Internal::isHandRead( attributeName, listHandRead ) || ( pfnHandRead != nullptr && pfnHandRead( attributeName.c_str() ) );
                const bool          bOptional     = PropertySerializer::findOptional( prop ) != nullptr;
                if ( listWritten[propIndex] != 0 || bHandRead || ( prop._bIsContainer == SW_TRUE && bOptional == false ) || PropertySerializer::canCarryProperty( prop, serializeContext ) == false )
                    continue;
                if ( PropertySerializer::arePropertyValuesEqual( prop, ObjectAddress{ pInstance }, ObjectAddress{ pDefaults }, serializeContext ) )
                    continue;
                if ( PropertySerializer::copyPropertyValue( prop, ObjectAddress{ pDefaults }, MutableObjectAddress{ pInstance }, serializeContext ) == false )
                {
                    context.addError( "XMLFields.DefaultUnrestored", "<%#> %# could not return to its default (%#)", pElement, attributeName.c_str(), typeInfo._name.c_str() );
                    bOk = false;
                }
            }
        }

        // 3) 필수 칸이 빠졌는지 본다. 초기값은 형식일 뿐이라 대신 쓰지 않는다. 부모를 가리키는 원소는 `RequiredAtRoot` 칸을 물려받는다.
        const RequiredScope scope = PropertyConstraints::findRequiredScope( listProperty, [&node, &listAttributeName]( const size_t propIndex )
        {
            const utf8* const pText = node.findAttribute( listAttributeName[propIndex].c_str() );
            return pText != nullptr ? string_view( pText ) : string_view{};
        } );
        for ( size_t propIndex = 0; propIndex < listProperty.size(); ++propIndex )
        {
            const string&     attributeName = listAttributeName[propIndex];
            const utf8* const pAttribute    = node.findAttribute( attributeName.c_str() );
            const string_view writtenText   = pAttribute != nullptr ? string_view( pAttribute ) : string_view{};
            // 판정은 XML · JSON 직렬화기와 한 함수다 — 빠졌거나, 이름 · 경로 형식인데 빈 글이다.
            if ( PropertyConstraints::isRequiredValueMissing( listProperty[propIndex], pAttribute != nullptr, pAttribute != nullptr ? &writtenText : nullptr, scope ) )
            {
                context.addError( "XMLFields.RequiredFieldMissing", "<%#> needs %#=\"...\" (%#)", pElement, attributeName.c_str(), typeInfo._name.c_str() );
                bOk = false;
            }
        }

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
        return bOk;
    }

    bool XMLFields::readPropertiesAndReport( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                             std::initializer_list<string_view> listHandRead, AcceptAttributeFunction pfnHandRead )
    {
        ValidationContext context( sourceName );
        const bool        bRead = readProperties( node, pInstance, pDefaults, typeInfo, context, listHandRead, pfnHandRead );
        (void)context.report();
        return bRead;
    }

    expected<void> XMLFields::tryReadProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName )
    {
        ValidationContext issues( sourceName );
        if ( readProperties( node, pInstance, pDefaults, typeInfo, issues ) )
            return {};
        // 첫 문제만 — 뒤 문제는 대개 첫 문제의 결과다. 글 머리는 출처 이름이다(로그의 report 와 같은 꼴).
        Error error{ ErrorKind::InvalidArgument, "a field is unknown, missing or unreadable" };
        if ( issues.getIssues().empty() == false )
            error.appendDetail( sourceName ).appendDetail( ": " ).appendDetail( issues.getIssues().front()._message );
        return unexpected( error );
    }

    void XMLFields::writeProperties( const XMLNode& node, const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            // optional 칸은 원소 하나를 속성으로 쓰고, 비었으면 쓰지 않는다(읽기는 없는 속성을 빈 값으로 둔다).
            const bool bOptional = PropertySerializer::findOptional( prop ) != nullptr;
            if ( ( prop._bIsContainer == SW_TRUE && bOptional == false ) || ValueSerializer::canCarryValueType( bOptional ? prop._elementTypeName : prop._typeName, context ) == false )
                continue;
            if ( PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pInstance } ) )
                continue;
            const string text         = PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, context );
            const bool   bOmitDefault = pDefaults != nullptr && prop._metadata->_bRequired == SW_FALSE && PropertySerializer::isOptionalEmpty( prop, ObjectAddress{ pDefaults } ) == false;
            if ( bOmitDefault && text == PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefaults }, context ) )
                continue;
            node.appendAttribute( XMLFields::getAttributeName( prop ).c_str(), string_view{ text } );
        }
    }

    bool XMLFields::readOptionalEnumText( const XMLNode& node, const utf8* pName, void* pValue, const hashed_string& enumTypeFqn, ValidationContext& context, bool& outbPresent )
    {
        const utf8* const pText = node.findAttribute( pName );
        outbPresent             = pText != nullptr;
        if ( pText == nullptr )
            return true;
        if ( ValueSerializer::parseTextValue( MutableValueAddress{ pValue }, enumTypeFqn, pText, SerializeContext::getDefault( SerializePurpose::Authoring ) ) )
            return true;
        context.addError( "XMLFields.UnknownEnumValue", "<%# %#=\"%#\"> is not a value of %#", node.getName(), pName, pText, enumTypeFqn.c_str() );
        return false;
    }
} // namespace sw
